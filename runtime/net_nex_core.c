/* The in-game NEX server (net_nex.h): encoding, crypto, PRUDP Lite, the stream layer, RMC, logging in, Secure
 * Connection, the stub services and Pia's NAT check - tools/nex/{streams,crypto,prudp,rmc,server,services}.py and the
 * stream part of tools/ssbu_online_lobby.py, in C. */
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_RAND_S
#include <math.h>
#include <stdarg.h>
#include <time.h>

#include "net_nex_int.h"

#ifdef _WIN32
#include <stdlib.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

/* ==== encoding ===================================================================================== */
void no_put(NexOut *o, const void *d, size_t n) {
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 64;
        while (cap < o->n + n) cap *= 2;
        uint8_t *p = realloc(o->p, cap);
        if (!p) abort();
        o->p = p;
        o->cap = cap;
    }
    if (n) memcpy(o->p + o->n, d, n);
    o->n += n;
}
void no_u8(NexOut *o, uint32_t v) { uint8_t b = (uint8_t)v; no_put(o, &b, 1); }
void no_u16(NexOut *o, uint32_t v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; no_put(o, b, 2); }
void no_u32(NexOut *o, uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; no_put(o, b, 4); }
void no_u64(NexOut *o, uint64_t v) { no_u32(o, (uint32_t)v); no_u32(o, (uint32_t)(v >> 32)); }
void no_str(NexOut *o, const char *s) {
    size_t n = strlen(s) + 1;
    no_u16(o, (uint32_t)n);   /* (Python's u16 masks a longer one's length too) */
    no_put(o, s, n);
}
void no_buf(NexOut *o, const uint8_t *d, size_t n) { no_u32(o, (uint32_t)n); no_put(o, d, n); }
void no_qbuf(NexOut *o, const uint8_t *d, size_t n) { no_u16(o, (uint32_t)n); no_put(o, d, n); }
size_t no_struct_begin(NexOut *o, uint32_t version) { no_u8(o, version); no_u32(o, 0); return o->n; }
void no_struct_end(NexOut *o, size_t at) {
    uint32_t n = (uint32_t)(o->n - at);
    for (int i = 0; i < 4; i++) o->p[at - 4 + i] = (uint8_t)(n >> (8 * i));
}
void no_free(NexOut *o) { free(o->p); o->p = NULL; o->n = o->cap = 0; }

void *nex_tmp(NexArena *a, size_t n) {
    void *p = calloc(1, n ? n : 1);
    if (!p) abort();
    if (a->n == a->cap) {
        size_t cap = a->cap ? a->cap * 2 : 64;
        void **q = realloc(a->p, cap * sizeof *q);
        if (!q) abort();
        a->p = q;
        a->cap = cap;
    }
    a->p[a->n++] = p;
    return p;
}
char *nex_tmpstr(NexArena *a, const char *s) { size_t n = strlen(s); char *p = nex_tmp(a, n + 1); memcpy(p, s, n); return p; }
static void arena_clear(NexArena *a) {
    for (size_t i = 0; i < a->n; i++) free(a->p[i]);
    a->n = 0;
}
char *nex_strdup(const char *s) {
    size_t n = strlen(s ? s : "");
    char *p = malloc(n + 1);
    if (!p) abort();
    memcpy(p, s ? s : "", n + 1);
    return p;
}

NexIn ni_make(const uint8_t *d, size_t n, NexArena *a) { NexIn s = {d, 0, n, 0, a}; return s; }
const uint8_t *ni_read(NexIn *s, size_t n) {
    if (s->err || n > s->end - s->p) { s->err = 1; s->p = s->end; return NULL; }
    const uint8_t *p = s->d + s->p;
    s->p += n;
    return p;
}
uint32_t ni_u8(NexIn *s) { const uint8_t *p = ni_read(s, 1); return p ? p[0] : 0; }
uint32_t ni_u16(NexIn *s) { const uint8_t *p = ni_read(s, 2); return p ? (uint32_t)p[0] | (uint32_t)p[1] << 8 : 0; }
uint32_t ni_u32(NexIn *s) { const uint8_t *p = ni_read(s, 4); return p ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24 : 0; }
uint64_t ni_u64(NexIn *s) { uint64_t lo = ni_u32(s); return lo | (uint64_t)ni_u32(s) << 32; }
int ni_eof(const NexIn *s) { return s->p >= s->end; }

/* bytes -> UTF-8 as Python's bytes.decode("utf-8", "replace") makes it: each maximal invalid subpart is U+FFFD */
static size_t utf8_fix(const uint8_t *b, size_t n, char *out) {
    size_t o = 0, i = 0;
    while (i < n) {
        uint8_t c = b[i];
        if (c < 0x80) { out[o++] = (char)c; i++; continue; }
        int need = 0;
        uint8_t lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) need = 1;
        else if (c >= 0xE0 && c <= 0xEF) { need = 2; if (c == 0xE0) lo = 0xA0; if (c == 0xED) hi = 0x9F; }
        else if (c >= 0xF0 && c <= 0xF4) { need = 3; if (c == 0xF0) lo = 0x90; if (c == 0xF4) hi = 0x8F; }
        size_t k = 1;
        int ok = need > 0;
        for (int j = 0; ok && j < need; j++) {
            if (i + k >= n) { ok = 0; break; }
            uint8_t d = b[i + k];
            if (d < (j ? 0x80 : lo) || d > (j ? 0xBF : hi)) { ok = 0; break; }
            k++;
        }
        if (ok) { memcpy(out + o, b + i, k); o += k; i += k; }
        else { out[o++] = (char)0xEF; out[o++] = (char)0xBF; out[o++] = (char)0xBD; i += k; }
    }
    out[o] = 0;
    return o;
}
char *ni_str(NexIn *s) {
    uint32_t n = ni_u16(s);
    const uint8_t *p = n ? ni_read(s, n) : NULL;
    if (!p) return nex_tmpstr(s->a, "");
    const uint8_t *z = memchr(p, 0, n);
    size_t len = z ? (size_t)(z - p) : n;
    char *out = nex_tmp(s->a, len * 3 + 1);
    utf8_fix(p, len, out);
    return out;
}
const uint8_t *ni_buf(NexIn *s, size_t *n) { *n = ni_u32(s); const uint8_t *p = ni_read(s, *n); if (!p) *n = 0; return p ? p : (const uint8_t *)""; }
const uint8_t *ni_qbuf(NexIn *s, size_t *n) { *n = ni_u16(s); const uint8_t *p = ni_read(s, *n); if (!p) *n = 0; return p ? p : (const uint8_t *)""; }
uint32_t ni_list(NexIn *s) {
    uint32_t n = ni_u32(s);
    if (n > 100000) { s->err = 1; s->p = s->end; return 0; }
    return n;
}
NexIn ni_struct(NexIn *s, uint32_t *version) {
    uint32_t v = ni_u8(s), n = ni_u32(s);
    NexIn sub = {s->d, s->p, s->p, 0, s->a};
    if (version) *version = v;
    if (s->err || n > s->end - s->p) { s->err = 1; s->p = s->end; sub.err = 1; return sub; }
    sub.end = s->p + n;
    s->p += n;
    return sub;
}

size_t u8_chars(const char *s) {
    size_t n = 0;
    for (; *s; s++) n += ((uint8_t)*s & 0xC0) != 0x80;
    return n;
}
size_t u8_prefix(const char *s, size_t chars) {
    size_t i = 0, n = 0;
    for (; s[i]; i++) {
        if (((uint8_t)s[i] & 0xC0) != 0x80) {
            if (n == chars) break;
            n++;
        }
    }
    return i;
}

/* ==== crypto ======================================================================================= */
typedef struct { uint32_t h[4]; uint64_t len; uint8_t buf[64]; size_t bn; } Md5;
static uint32_t rol32(uint32_t x, int n) { return x << n | x >> (32 - n); }
static void md5_block(uint32_t h[4], const uint8_t *p) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t w[16];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        uint32_t t = d;
        d = c; c = b;
        b = b + rol32(a + f + K[i] + w[g], R[i]);
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}
static void md5_init(Md5 *m) { m->h[0] = 0x67452301; m->h[1] = 0xefcdab89; m->h[2] = 0x98badcfe; m->h[3] = 0x10325476; m->len = 0; m->bn = 0; }
static void md5_update(Md5 *m, const uint8_t *d, size_t n) {
    m->len += n;
    while (n) {
        size_t k = 64 - m->bn < n ? 64 - m->bn : n;
        memcpy(m->buf + m->bn, d, k);
        m->bn += k; d += k; n -= k;
        if (m->bn == 64) { md5_block(m->h, m->buf); m->bn = 0; }
    }
}
static void md5_final(Md5 *m, uint8_t out[16]) {
    uint64_t bits = m->len * 8;
    uint8_t pad = 0x80, zero = 0;
    md5_update(m, &pad, 1);
    while (m->bn != 56) md5_update(m, &zero, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (8 * i));
    md5_update(m, l, 8);
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(m->h[i] >> (8 * k));
}
void nex_md5(const uint8_t *d, size_t n, uint8_t out[16]) { Md5 m; md5_init(&m); md5_update(&m, d, n); md5_final(&m, out); }
void nex_hmac_md5(const uint8_t *key, size_t kn, const uint8_t *d, size_t n, uint8_t out[16]) {
    uint8_t k[64] = {0}, ip[64], op[64], inner[16];
    if (kn > 64) nex_md5(key, kn, k); else memcpy(k, key, kn);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    Md5 m;
    md5_init(&m); md5_update(&m, ip, 64); md5_update(&m, d, n); md5_final(&m, inner);
    md5_init(&m); md5_update(&m, op, 64); md5_update(&m, inner, 16); md5_final(&m, out);
}

static void rc4(const uint8_t *key, size_t kn, const uint8_t *in, uint8_t *out, size_t n) {
    uint8_t s[256];
    for (int i = 0; i < 256; i++) s[i] = (uint8_t)i;
    for (int i = 0, j = 0; i < 256; i++) {
        j = (j + s[i] + key[i % kn]) & 0xFF;
        uint8_t t = s[i]; s[i] = s[j]; s[j] = t;
    }
    int i = 0, j = 0;
    for (size_t k = 0; k < n; k++) {
        i = (i + 1) & 0xFF;
        j = (j + s[i]) & 0xFF;
        uint8_t t = s[i]; s[i] = s[j]; s[j] = t;
        out[k] = in[k] ^ s[(s[i] + s[j]) & 0xFF];
    }
}
/* kerberos_encrypt: RC4, then HMAC-MD5 of the ciphertext */
static void kerberos_encrypt(const uint8_t *key, size_t kn, const uint8_t *d, size_t n, NexOut *out) {
    size_t at = out->n;
    no_put(out, d, n);
    rc4(key, kn, d, out->p + at, n);
    uint8_t mac[16];
    nex_hmac_md5(key, kn, out->p + at, n, mac);
    no_put(out, mac, 16);
}
/* the plaintext (n - 16 bytes into out), or 0 if the MAC does not match */
static int kerberos_decrypt(const uint8_t *key, size_t kn, const uint8_t *d, size_t n, uint8_t *out) {
    if (n < 16) return 0;
    uint8_t mac[16];
    nex_hmac_md5(key, kn, d, n - 16, mac);
    if (memcmp(mac, d + n - 16, 16)) return 0;
    rc4(key, kn, d, out, n - 16);
    return 1;
}

static void sha1_block(uint32_t h[5], const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t t = rol32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol32(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}
void nex_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    size_t i = 0;
    for (; i + 64 <= len; i += 64) sha1_block(h, data + i);
    uint8_t tail[128] = {0};
    size_t rest = len - i;
    memcpy(tail, data + i, rest);
    tail[rest] = 0x80;
    size_t n = rest + 9 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (int k = 0; k < 8; k++) tail[n - 1 - k] = (uint8_t)(bits >> (8 * k));
    sha1_block(h, tail);
    if (n == 128) sha1_block(h, tail + 64);
    for (int k = 0; k < 5; k++) { out[4 * k] = (uint8_t)(h[k] >> 24); out[4 * k + 1] = (uint8_t)(h[k] >> 16); out[4 * k + 2] = (uint8_t)(h[k] >> 8); out[4 * k + 3] = (uint8_t)h[k]; }
}
static void base64(const uint8_t *d, size_t n, char *out) {
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)d[i] << 16 | (i + 1 < n ? (uint32_t)d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        out[o++] = A[v >> 18 & 63];
        out[o++] = A[v >> 12 & 63];
        out[o++] = i + 1 < n ? A[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? A[v & 63] : '=';
    }
    out[o] = 0;
}

/* ==== the server's plumbing ========================================================================= */
void nex_random(NexServer *s, uint8_t *out, size_t n) {
    if (s->io.random) { s->io.random(s->io.ctx, out, n); return; }
#ifdef _WIN32
    for (size_t i = 0; i < n; i += 4) {
        unsigned v = 0;
        rand_s(&v);
        for (size_t k = 0; k < 4 && i + k < n; k++) out[i + k] = (uint8_t)(v >> (8 * k));
    }
#else
    int fd = open("/dev/urandom", O_RDONLY);
    size_t got = 0;
    if (fd >= 0) { ssize_t r = read(fd, out, n); got = r > 0 ? (size_t)r : 0; close(fd); }
    for (; got < n; got++) out[got] = (uint8_t)rand();
#endif
}
uint64_t nex_datetime_now(NexServer *s) {
    if (s->io.datetime_now) return s->io.datetime_now(s->io.ctx);
    time_t t = time(NULL);
    struct tm g;
#ifdef _WIN32
    gmtime_s(&g, &t);
#else
    gmtime_r(&t, &g);
#endif
    return (uint64_t)(g.tm_year + 1900) << 26 | (uint64_t)(g.tm_mon + 1) << 22 | (uint64_t)g.tm_mday << 17 | (uint64_t)g.tm_hour << 12 | (uint64_t)g.tm_min << 6 | (uint64_t)g.tm_sec;
}
void nex_log(NexServer *s, int level, const char *fmt, ...) {
    if (!s->io.log || s->verbose < level) return;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    s->io.log(s->io.ctx, level, line);
}
static void ip_text(uint32_t ip, char out[16]) { snprintf(out, 16, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255); }

/* PIDs: stable, from the EOS product user id or the account's NSA id: 1000000 .. 2^31 - 1, FNV-1a 64 */
uint64_t nex_pid_of(const char *key) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const uint8_t *p = (const uint8_t *)key; *p; p++) { h ^= *p; h *= 0x100000001b3ull; }
    return 1000000 + h % (0x7FFFFFFFull - 1000000);
}

/* ==== RMC ======================================================================================== */
typedef struct Rmc { int request, success; uint32_t protocol, call_id, method, error; const uint8_t *body; size_t n; } Rmc;
static int rmc_decode(const uint8_t *data, size_t n, Rmc *m) {
    if (n < 5) return 0;
    uint32_t size = (uint32_t)data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
    const uint8_t *d = data + 4;
    size_t len = n - 4 < size ? n - 4 : size;
    if (len < 1) return 0;
    NexIn s = ni_make(d, len, NULL);
    uint32_t b = d[0];
    size_t i = 1;
    m->request = (b & 0x80) != 0;
    m->protocol = b & 0x7F;
    if (m->protocol == 0x7F) {
        if (len < 3) return 0;
        m->protocol = (uint32_t)d[1] | (uint32_t)d[2] << 8;
        i = 3;
    }
    m->success = 1; m->error = 0; m->method = 0;
    s.p = i;
    if (m->request) {
        m->call_id = ni_u32(&s); m->method = ni_u32(&s);
        if (s.err) return 0;
        m->body = d + i + 8; m->n = len - i - 8;
    } else {
        if (i >= len) return 0;
        m->success = d[i] == 1;
        s.p = i + 1;
        if (m->success) { m->call_id = ni_u32(&s); m->method = ni_u32(&s) & 0x7FFF; if (s.err) return 0; m->body = d + i + 9; m->n = len - i - 9; }
        else { m->error = ni_u32(&s); m->call_id = ni_u32(&s); if (s.err) return 0; m->body = d; m->n = 0; }
    }
    return 1;
}
static void rmc_head(NexOut *o, uint32_t protocol, int request) {
    uint32_t flag = request ? 0x80 : 0;
    if (protocol < 0x7F) no_u8(o, protocol | flag);
    else { no_u8(o, 0x7F | flag); no_u16(o, protocol); }
}
static void rmc_sized(NexOut *o, const NexOut *body) { no_u32(o, (uint32_t)body->n); no_put(o, body->p, body->n); }
static void rmc_request(NexOut *o, uint32_t protocol, uint32_t call_id, uint32_t method, const uint8_t *body, size_t n) {
    NexOut b = {0};
    rmc_head(&b, protocol, 1); no_u32(&b, call_id); no_u32(&b, method); no_put(&b, body, n);
    rmc_sized(o, &b); no_free(&b);
}
static void rmc_response(NexOut *o, uint32_t protocol, uint32_t call_id, uint32_t method, const uint8_t *body, size_t n) {
    NexOut b = {0};
    rmc_head(&b, protocol, 0); no_u8(&b, 1); no_u32(&b, call_id); no_u32(&b, method | 0x8000); no_put(&b, body, n);
    rmc_sized(o, &b); no_free(&b);
}
static void rmc_error(NexOut *o, uint32_t protocol, uint32_t call_id, uint32_t code) {
    NexOut b = {0};
    rmc_head(&b, protocol, 0); no_u8(&b, 0); no_u32(&b, code); no_u32(&b, call_id);
    rmc_sized(o, &b); no_free(&b);
}

/* ==== PRUDP Lite (tools/nex/prudp.py, lite=True) ==================================================== */
enum { SYN, CONNECT, DATA, DISCONNECT, PING, LITE_PING = 8 };
enum { F_ACK = 0x1, F_RELIABLE = 0x2, F_NEED_ACK = 0x4, F_HAS_SIZE = 0x8, F_MULTI_ACK = 0x200 };
enum { O_SUPPORT = 0, O_SIGNATURE = 1, O_FRAGMENT = 2 };
#define FRAGMENT 1300
#define LITE_HEADER 12
#define MAX_MESSAGE (64 * 1024)
#define MAX_HELD (64 * 1024)
#define MAX_CONNS_PER_HOST 4
#define MAX_CONNS 1024
#define IDLE_TIMEOUT 40.0
#define MAX_RESPONSE (255 * FRAGMENT - 64)
#define STREAM_BUFFER (256 * 1024)
#define STREAM_PACKET (16 * 1024)

_Static_assert(sizeof(((NexConn *)0)->support) >= 255 && sizeof(((NexConn *)0)->client_sig) >= 255, "option values are up to 255 bytes");
typedef struct Lite {
    uint32_t type, flags, src, dst, streams, frag, seq;
    const uint8_t *opt[256]; uint8_t optn[256]; uint8_t has[256];
    const uint8_t *payload; size_t n;
} Lite;

static long lite_size(const uint8_t *d, size_t n) {
    if (n < LITE_HEADER) return 0;
    if (d[0] != 0x80) return -1;
    return LITE_HEADER + d[1] + ((long)d[2] | (long)d[3] << 8);
}
static int lite_decode(const uint8_t *d, size_t n, Lite *p) {
    long size = lite_size(d, n);
    if (size <= 0 || (size_t)size > n) return 0;
    size_t optsize = d[1], plen = (size_t)d[2] | (size_t)d[3] << 8;
    uint32_t tf = (uint32_t)d[8] | (uint32_t)d[9] << 8;
    p->streams = d[4]; p->src = d[5]; p->dst = d[6]; p->frag = d[7];
    p->type = tf & 0xF; p->flags = tf >> 4;
    p->seq = (uint32_t)d[10] | (uint32_t)d[11] << 8;
    memset(p->has, 0, sizeof p->has);
    const uint8_t *o = d + LITE_HEADER;
    for (size_t i = 0; i + 2 <= optsize;) {
        uint8_t oid = o[i], m = o[i + 1];
        size_t avail = optsize - (i + 2);
        p->opt[oid] = o + i + 2;
        p->optn[oid] = (uint8_t)(m < avail ? m : avail);
        p->has[oid] = 1;
        i += 2 + (size_t)m;
    }
    p->payload = d + LITE_HEADER + optsize;
    p->n = plen;
    return 1;
}

/* ---- streams: the server's writers -------------------------------------------------------------- */
static NexStream *stream_find(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport) {
    for (int i = 0; i < s->nstreams; i++)
        if (s->streams[i].ip == ip && s->streams[i].port == port && s->streams[i].sport == sport) return &s->streams[i];
    return NULL;
}
static void ws_frame(NexOut *o, uint32_t opcode, const uint8_t *d, size_t n) {
    no_u8(o, 0x80 | opcode);
    if (n < 126) no_u8(o, (uint32_t)n);
    else if (n < 65536) { no_u8(o, 126); no_u8(o, (uint32_t)(n >> 8)); no_u8(o, (uint32_t)n); }
    else { no_u8(o, 127); for (int i = 7; i >= 0; i--) no_u8(o, (uint32_t)((uint64_t)n >> (8 * i))); }
    no_put(o, d, n);
}
static void stream_write(NexServer *s, NexStream *st, const uint8_t *d, size_t n) {
    if (!s->io.stream_out) return;
    if (st->mode == 3) {
        NexOut f = {0};
        ws_frame(&f, 2, d, n);
        s->io.stream_out(s->io.ctx, st->ip, st->port, st->sport, f.p, f.n);
        no_free(&f);
    } else s->io.stream_out(s->io.ctx, st->ip, st->port, st->sport, d, n);
}
static void stream_send(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport, const uint8_t *d, size_t n) {
    NexStream *st = stream_find(s, ip, port, sport);
    if (st) stream_write(s, st, d, n);
}

/* ---- connections ----------------------------------------------------------------------------------- */
static uint16_t server_port(int secure) { return secure ? NEX_SECURE_PORT : NEX_AUTH_PORT; }
static NexConn *conn_find(NexServer *s, int k, uint32_t ip, uint16_t port, uint32_t vport) {
    for (int i = 0; i < s->nconns[k]; i++) {
        NexConn *c = s->conns[k][i];
        if (c->ip == ip && c->port == port && c->vport == vport) return c;
    }
    return NULL;
}
NexConn *nex_by_pid(NexServer *s, uint64_t pid) {
    for (int i = 0; i < s->nconns[1]; i++)
        if (s->conns[1][i]->in_by_pid && s->conns[1][i]->pid == pid) return s->conns[1][i];
    return NULL;
}
static void conn_free(NexConn *c) {
    for (int i = 0; i < NEX_HOLD_WINDOW; i++) free(c->held[i].p);
    no_free(&c->frags);
    no_free(&c->connect_ack);
    for (int i = 0; i < c->nurls; i++) free(c->urls[i]);
    free(c->part);
    free(c);
}
static void server_closed(NexServer *s, NexConn *c, const char *why);
static void account_put(NexServer *s, uint64_t pid, uint64_t account);
static void conn_close(NexServer *s, NexConn *c, const char *why) {
    int k = c->secure;
    for (int i = 0; i < s->nconns[k]; i++) {
        if (s->conns[k][i] != c) continue;
        memmove(&s->conns[k][i], &s->conns[k][i + 1], (size_t)(s->nconns[k] - i - 1) * sizeof c);
        s->nconns[k]--;
        c->state = 2;
        nex_log(s, 2, "%s: %u.%u.%u.%u:%u gone (%s)", k ? "secure/tcp" : "auth/tcp", c->ip >> 24, c->ip >> 16 & 255, c->ip >> 8 & 255, c->ip & 255, c->port, why);
        if (s->ndead == s->capdead) {
            s->capdead = s->capdead ? s->capdead * 2 : 16;
            s->dead = realloc(s->dead, (size_t)s->capdead * sizeof *s->dead);
            if (!s->dead) abort();
        }
        s->dead[s->ndead++] = c;
        server_closed(s, c, why);
        return;
    }
}

static void lite_send(NexServer *s, NexConn *c, uint32_t type, uint32_t flags, uint32_t seq, uint32_t frag,
                      int nopt, const uint8_t *oid, const uint8_t *const *ov, const size_t *on, const uint8_t *payload, size_t n, NexOut *keep) {
    NexOut o = {0};
    size_t optsize = 0;
    for (int i = 0; i < nopt; i++) optsize += 2 + on[i];
    if (optsize > 255 || n > 0xFFFF) { nex_log(s, 1, "a PRUDP Lite packet of %zu B of options: not sent", optsize); return; }   /* (tools/nex fails there too) */
    no_u8(&o, 0x80); no_u8(&o, (uint32_t)optsize); no_u16(&o, (uint32_t)n);
    no_u8(&o, c->streams); no_u8(&o, c->local_vport); no_u8(&o, c->vport); no_u8(&o, frag);
    no_u16(&o, type | flags << 4); no_u16(&o, seq);
    for (int i = 0; i < nopt; i++) { no_u8(&o, oid[i]); no_u8(&o, (uint32_t)on[i]); no_put(&o, ov[i], on[i]); }
    no_put(&o, payload, n);
    stream_send(s, c->ip, c->port, server_port(c->secure), o.p, o.n);
    if (keep) { no_free(keep); *keep = o; } else no_free(&o);
}
static void lite_ack(NexServer *s, NexConn *c, const Lite *p) {
    lite_send(s, c, p->type, F_ACK | (p->flags & F_HAS_SIZE), p->seq, 0, 0, NULL, NULL, NULL, NULL, 0, NULL);
}
static void send_message(NexServer *s, NexConn *c, const uint8_t *m, size_t n) {
    if (c->state != 1) return;
    size_t parts = n ? (n + FRAGMENT - 1) / FRAGMENT : 1;
    for (size_t i = 0; i < parts; i++) {
        size_t at = i * FRAGMENT, len = n - at < FRAGMENT ? n - at : FRAGMENT;
        uint32_t frag = i == parts - 1 ? 0 : (uint32_t)(i % 255 + 1);
        lite_send(s, c, DATA, F_RELIABLE | F_NEED_ACK | F_HAS_SIZE, c->out_seq, frag, 0, NULL, NULL, NULL, n ? m + at : m, n ? len : 0, NULL);
        c->out_seq = (uint16_t)(c->out_seq + 1);
        if (!c->out_seq) c->out_seq = 1;
    }
}

void nex_call(NexServer *s, uint64_t pid, uint32_t protocol, uint32_t method, const uint8_t *body, size_t n) {
    NexConn *c = nex_by_pid(s, pid);
    if (!c) {
        if (s->store.call) s->store.call(s->store.ctx, pid, protocol, method, body, n);
        return;
    }
    uint32_t cid = s->call_id;
    s->call_id = s->call_id % 0x7FFFFFFF + 1;
    NexOut o = {0};
    rmc_request(&o, protocol, cid, method, body, n);
    send_message(s, c, o.p, o.n);
    no_free(&o);
}
void nex_server_remote_call(NexServer *s, uint64_t pid, uint32_t protocol, uint32_t method, const uint8_t *body, size_t n) {
    if (nex_by_pid(s, pid)) nex_call(s, pid, protocol, method, body, n);
    arena_clear(&s->arena);
}

/* ---- the RMC of one connection ---------------------------------------------------------------------- */
static NexHandler core_handler(uint32_t protocol, uint32_t method);
/* SSBU_NEX_LOG_FULL=1: the whole parameters (to 2 KB) of the calls a real-player Tourney turns on - 109/40 (its 6
 * attributes and criteria: does the game put the match key there?), 109/11, 109/1 and every 201 - where the usual
 * line stops at 64 bytes (2026-12-15: every 109/40 logged so far was cut after its first 64 of 776 bytes). In lines
 * of 384 bytes: a log line holds 1 KB. */
static int log_full(uint32_t protocol, uint32_t method) {
    const char *v = getenv("SSBU_NEX_LOG_FULL");
    if (!v || strcmp(v, "1")) return 0;
    return protocol == 201 || (protocol == 109 && (method == 40 || method == 11 || method == 1));
}
static void log_body(NexServer *s, uint32_t protocol, uint32_t method, uint64_t pid, const uint8_t *d, size_t n) {
    size_t total = n < 2048 ? n : 2048, parts = (total + 383) / 384;
    for (size_t k = 0; k < parts; k++) {
        char hex[2 * 384 + 1];
        size_t at = k * 384, len = total - at < 384 ? total - at : 384;
        for (size_t i = 0; i < len; i++) snprintf(hex + 2 * i, 3, "%02x", d[at + i]);
        hex[2 * len] = 0;
        nex_log(s, 1, "protocol %u method %u from pid %llu, whole (%zu B%s) %zu/%zu: %s", protocol, method, (unsigned long long)pid, n,
                n > total ? ", the first 2048 shown" : "", k + 1, parts, hex);
    }
}
static void server_message(NexServer *s, NexConn *c, const uint8_t *data, size_t n) {
    Rmc m;
    if (!rmc_decode(data, n, &m)) { nex_log(s, 1, "pid %llu: undecodable RMC message (%zu B)", (unsigned long long)c->pid, n); return; }
    if (!m.request) return;   /* (answers to our notifications: nothing waits for them) */
    NexHandler fn = core_handler(m.protocol, m.method);
    if (!fn) fn = nex_match_handler(m.protocol, m.method);
    if (!fn) fn = nex_ranked_handler(m.protocol, m.method);
    int served = c->secure ? m.protocol != 10 && c->pid && nex_by_pid(s, c->pid) == c : m.protocol == 10;
    NexOut reply = {0};
    char hex[2 * 64 + 4] = "";   /* (the start of its parameters, as tools/nex shows them; none of logging in's,
                                    which carry the account's token) */
    size_t hn = m.protocol == 10 ? 0 : m.n < 64 ? m.n : 64;
    for (size_t i = 0; i < hn; i++) snprintf(hex + 2 * i, 3, "%02x", m.body[i]);
    if (m.n > hn) strcat(hex, "..");
    if (fn && served && m.protocol == 115 && m.method != 8)   /* (DataStore: each call, as tools/nex logs them) */
        nex_log(s, 1, "DataStore method %u from pid %llu: %s", m.method, (unsigned long long)c->pid, m.n ? hex : "(nothing)");
    else if (fn && served && m.protocol != 115)   /* (SSBU_NET_LOG=2: every other call too) */
        nex_log(s, 2, "protocol %u method %u from pid %llu: %s", m.protocol, m.method, (unsigned long long)c->pid, m.n ? hex : "(nothing)");
    if (fn && served && m.n > 64 && log_full(m.protocol, m.method)) log_body(s, m.protocol, m.method, c->pid, m.body, m.n);
    if (!fn || !served) {
        nex_log(s, 1, "%s protocol %u method %u from pid %llu: %s", fn ? "not served there:" : "UNHANDLED", m.protocol, m.method, (unsigned long long)c->pid, hex);
        rmc_error(&reply, m.protocol, m.call_id, NEX_CORE_NOT_IMPLEMENTED);
    } else {
        NexIn in = ni_make(m.body, m.n, &s->arena);
        NexOut body = {0};
        uint32_t err = fn(s, c, &in, &body);
        if (!err && body.n > MAX_RESPONSE) err = NEX_CORE_BUFFER_OVERFLOW;
        if (err) {
            /* (109: with the gid most of its methods start with - who is refused what in a tourney's gathering, e.g.
             * PermissionDenied 0x800300d9 to the joiner's 109/11 or 109/1) */
            if (m.protocol == 109 && m.n >= 4)
                nex_log(s, 1, "protocol %u method %u from pid %llu: error %#x (gid %u, if the request starts with one)", m.protocol, m.method,
                        (unsigned long long)c->pid, err, (uint32_t)m.body[0] | (uint32_t)m.body[1] << 8 | (uint32_t)m.body[2] << 16 | (uint32_t)m.body[3] << 24);
            else nex_log(s, 1, "protocol %u method %u from pid %llu: error %#x", m.protocol, m.method, (unsigned long long)c->pid, err);
            rmc_error(&reply, m.protocol, m.call_id, err);
        } else rmc_response(&reply, m.protocol, m.call_id, m.method, body.p, body.n);
        no_free(&body);
    }
    send_message(s, c, reply.p, reply.n);
    no_free(&reply);
}

/* ---- Lite packets in ---------------------------------------------------------------------------------- */
static int connect_answer(NexServer *s, NexConn *c, const uint8_t *payload, size_t n, NexOut *answer);
static void on_data(NexServer *s, NexConn *c, const Lite *p) {
    if (p->flags & F_ACK) return;          /* (a stream already delivers: nothing waits for acknowledgements) */
    if (p->flags & F_MULTI_ACK) return;
    if (!(p->flags & F_RELIABLE)) return;
    int taken = c->state == 1;             /* (Lite has no substreams: always 0) */
    uint16_t ahead = (uint16_t)(p->seq - c->in_seq);
    if (taken && ahead > 0 && ahead < 0x8000 && (ahead >= NEX_HOLD_WINDOW || c->held_bytes + p->n > MAX_HELD)) return;
    if (p->flags & F_NEED_ACK) lite_ack(s, c, p);
    if (!taken || ahead >= 0x8000) return;
    NexHeld *h = &c->held[p->seq % NEX_HOLD_WINDOW];
    if (h->used && h->seq == p->seq) return;
    h->used = 1; h->seq = (uint16_t)p->seq; h->frag = (uint8_t)p->frag;
    free(h->p);
    h->p = malloc(p->n ? p->n : 1);
    if (!h->p) abort();
    memcpy(h->p, p->payload, p->n);
    h->n = p->n;
    c->held_bytes += p->n;
    for (;;) {
        NexHeld *q = &c->held[c->in_seq % NEX_HOLD_WINDOW];
        if (!q->used || q->seq != c->in_seq) break;
        q->used = 0;
        c->held_bytes -= q->n;
        c->in_seq = (uint16_t)(c->in_seq + 1);
        no_put(&c->frags, q->p, q->n);
        if (c->frags.n > MAX_MESSAGE) { conn_close(s, c, "a message of more than 65536 bytes"); return; }
        if (q->frag == 0) {
            NexOut msg = c->frags;
            c->frags = (NexOut){0};
            if (msg.n) {
                server_message(s, c, msg.p, msg.n);
                no_free(&msg);
                if (c->state == 2) return;
            } else no_free(&msg);
        }
    }
}

static void lite_in(NexServer *s, int k, uint32_t ip, uint16_t port, const uint8_t *d, size_t n) {
    Lite p;
    if (!lite_decode(d, n, &p)) { nex_log(s, 1, "not a PRUDP Lite packet (%zu B)", n); return; }
    NexConn *c = conn_find(s, k, ip, port, p.src);
    if (p.type == SYN) {
        if (c) conn_close(s, c, "new SYN");
        NexConn *oldest = NULL;
        int mine = 0;
        for (int i = 0; i < s->nconns[k]; i++)
            if (s->conns[k][i]->ip == ip) { mine++; if (!oldest || s->conns[k][i]->seen < oldest->seen) oldest = s->conns[k][i]; }
        if (mine >= MAX_CONNS_PER_HOST) conn_close(s, oldest, "too many connections from there");
        if (s->nconns[k] >= MAX_CONNS) return;
        c = calloc(1, sizeof *c);
        if (!c) abort();
        c->secure = k; c->ip = ip; c->port = port; c->vport = (uint8_t)p.src; c->seen = s->now;
        c->in_seq = 1; c->out_seq = 1;
        uint8_t session;
        nex_random(s, &session, 1);   /* (the V1 session id: unused over a stream, drawn as tools/nex draws it) */
        if (s->nconns[k] == s->capconns[k]) {
            s->capconns[k] = s->capconns[k] ? s->capconns[k] * 2 : 8;
            s->conns[k] = realloc(s->conns[k], (size_t)s->capconns[k] * sizeof *s->conns[k]);
            if (!s->conns[k]) abort();
        }
        s->conns[k][s->nconns[k]++] = c;
        c->local_vport = (uint8_t)p.dst;
        c->streams = (uint8_t)((p.streams & 0xF) << 4 | p.streams >> 4);
        /* on_syn */
        if (p.has[O_SUPPORT]) { memcpy(c->support, p.opt[O_SUPPORT], p.optn[O_SUPPORT]); c->support_n = p.optn[O_SUPPORT]; }
        else { memcpy(c->support, "\4\0\0\0", 4); c->support_n = 4; }
        char ipt[16], addr[48];
        ip_text(ip, ipt);
        snprintf(addr, sizeof addr, "('%s', %u)", ipt, port);   /* (Python's repr of the address) */
        nex_hmac_md5(s->sig_key[k], 16, (const uint8_t *)addr, strlen(addr), c->server_sig);
        const uint8_t ids[2] = {O_SUPPORT, O_SIGNATURE};
        const uint8_t *vals[2] = {c->support, c->server_sig};
        size_t lens[2] = {c->support_n, 16};
        lite_send(s, c, SYN, F_ACK | (p.flags & F_HAS_SIZE), p.seq, 0, 2, ids, vals, lens, NULL, 0, NULL);
        return;
    }
    if (!c) return;
    c->seen = s->now;
    if (p.type == CONNECT) {
        if (c->state == 1) {   /* (our CONNECT-ACK again) */
            if (c->has_connect_ack) stream_send(s, c->ip, c->port, server_port(c->secure), c->connect_ack.p, c->connect_ack.n);
            return;
        }
        c->client_sig_n = p.has[O_SIGNATURE] ? p.optn[O_SIGNATURE] : 0;
        if (c->client_sig_n) memcpy(c->client_sig, p.opt[O_SIGNATURE], c->client_sig_n);
        c->in_seq = (uint16_t)(p.seq + 1);
        NexOut answer = {0};
        if (!connect_answer(s, c, p.payload, p.n, &answer)) { no_free(&answer); conn_close(s, c, "refused"); return; }
        const uint8_t ids[1] = {O_SUPPORT};
        const uint8_t *vals[1] = {c->support};
        size_t lens[1] = {c->support_n};
        lite_send(s, c, CONNECT, F_ACK | (p.flags & F_HAS_SIZE), p.seq, 0, 1, ids, vals, lens, answer.p, answer.n, &c->connect_ack);
        c->has_connect_ack = 1;
        no_free(&answer);
        c->state = 1;
    } else if (p.type == DATA) on_data(s, c, &p);
    else if (p.type == PING || p.type == LITE_PING) {
        if (p.flags & F_NEED_ACK) lite_ack(s, c, &p);
    } else if (p.type == DISCONNECT) {
        for (int i = 0; i < 3; i++) lite_send(s, c, DISCONNECT, F_ACK | (p.flags & F_HAS_SIZE), p.seq, 0, 0, NULL, NULL, NULL, NULL, 0, NULL);
        conn_close(s, c, "client disconnected");
    }
}

static void end_call(NexServer *s) {
    for (int i = 0; i < s->ndead; i++) conn_free(s->dead[i]);
    s->ndead = 0;
    arena_clear(&s->arena);
}

/* ==== logging in ================================================================================ */
#define SECURE_URL "prudps:/address=10.13.0.1;port=60001;CID=1;PID=2;sid=1;stream=10;type=2"
#define BUILD_NAME "ssbu-port nex 1"

static void issue_ticket(NexServer *s, uint64_t source, uint64_t target, uint64_t issued, NexOut *ticket, char hex[33]) {
    uint8_t session_key[32], source_key[16], rnd[16], key[16], cat[32];
    nex_random(s, session_key, 32);
    nex_random(s, source_key, 16);
    nex_random(s, rnd, 16);
    NexOut info = {0}, inner_enc = {0}, inner = {0}, body = {0};
    no_u64(&info, issued); no_u64(&info, source); no_put(&info, session_key, 32);
    memcpy(cat, s->server_key, 16); memcpy(cat + 16, rnd, 16);
    nex_md5(cat, 32, key);
    kerberos_encrypt(key, 16, info.p, info.n, &inner_enc);
    no_u32(&inner, 16); no_put(&inner, rnd, 16); no_u32(&inner, (uint32_t)inner_enc.n); no_put(&inner, inner_enc.p, inner_enc.n);
    no_put(&body, session_key, 32); no_u64(&body, target); no_u32(&body, (uint32_t)inner.n); no_put(&body, inner.p, inner.n);
    kerberos_encrypt(source_key, 16, body.p, body.n, ticket);
    for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", source_key[i]);
    no_free(&info); no_free(&inner_enc); no_free(&inner); no_free(&body);
}

/* (source PID, session key) of an inner ticket this server issued */
static int open_inner(NexServer *s, const uint8_t *inner, size_t n, uint64_t *pid, uint8_t key_out[32]) {
    if (n < 4) return 0;
    uint32_t rn = (uint32_t)inner[0] | (uint32_t)inner[1] << 8 | (uint32_t)inner[2] << 16 | (uint32_t)inner[3] << 24;
    if ((uint64_t)4 + rn + 4 > n) return 0;
    const uint8_t *rnd = inner + 4;
    const uint8_t *q = inner + 4 + rn;
    uint32_t m = (uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24;
    size_t at = 8 + (size_t)rn, en = at + m <= n ? m : n - at;
    uint8_t *cat = malloc(16 + (size_t)rn), key[16];
    if (!cat) return 0;
    memcpy(cat, s->server_key, 16); memcpy(cat + 16, rnd, rn);
    nex_md5(cat, 16 + (size_t)rn, key);
    free(cat);
    uint8_t *info = malloc(en ? en : 1);
    if (!info) return 0;
    int ok = kerberos_decrypt(key, 16, inner + at, en, info) && en - 16 >= 48;
    if (ok) {
        *pid = 0;
        for (int i = 0; i < 8; i++) *pid |= (uint64_t)info[8 + i] << (8 * i);
        memcpy(key_out, info + 16, 32);
    }
    free(info);
    return ok;
}

static int connect_answer(NexServer *s, NexConn *c, const uint8_t *payload, size_t n, NexOut *answer) {
    if (!c->secure) return 1;   /* (the authentication server: an empty answer) */
    NexIn in = ni_make(payload, n, &s->arena);
    size_t tn, rn;
    const uint8_t *ticket = ni_buf(&in, &tn), *request = ni_buf(&in, &rn);
    if (in.err) { nex_log(s, 1, "secure CONNECT: bad payload"); return 0; }
    uint64_t pid;
    uint8_t key[32];
    if (!open_inner(s, ticket, tn, &pid, key)) { nex_log(s, 1, "secure CONNECT: not one of our tickets"); return 0; }
    uint8_t *req = malloc(rn ? rn : 1);
    if (!req) return 0;
    int ok = kerberos_decrypt(key, 32, request, rn, req) && rn - 16 >= 16;
    uint64_t req_pid = 0;
    uint32_t check = 0;
    if (ok) {
        for (int i = 0; i < 8; i++) req_pid |= (uint64_t)req[i] << (8 * i);
        check = (uint32_t)req[12] | (uint32_t)req[13] << 8 | (uint32_t)req[14] << 16 | (uint32_t)req[15] << 24;
    }
    free(req);
    if (!ok) { nex_log(s, 1, "secure CONNECT: request does not decrypt"); return 0; }
    if (req_pid != pid) { nex_log(s, 1, "secure CONNECT: ticket for %llu, request from %llu", (unsigned long long)pid, (unsigned long long)req_pid); return 0; }
    NexConn *old = nex_by_pid(s, pid);
    if (old && old != c) conn_close(s, old, "logged in again");
    memcpy(c->session_key, key, 32);
    c->pid = pid;
    const char *part = s->io.part_of ? s->io.part_of(s->io.ctx, c->ip) : NULL;
    free(c->part);
    c->part = part ? nex_strdup(part) : NULL;
    c->has_part = part != NULL;
    c->in_by_pid = 1;
    nex_log(s, 1, "pid %llu connected to the secure server", (unsigned long long)pid);
    nex_t201_back(s, pid);
    no_u32(answer, 4);
    no_u32(answer, check + 1);
    return 1;
}

static void server_closed(NexServer *s, NexConn *c, const char *why) {
    if (!c->secure || !c->in_by_pid) return;
    c->in_by_pid = 0;
    nex_log(s, 1, "pid %llu left (%s)", (unsigned long long)c->pid, why);
    nex_match_gone(s, c);
    nex_t201_gone(s, c);
}

static int is_lower_hex16(const char *t, size_t n) {
    if (n != 16) return 0;
    for (size_t i = 0; i < n; i++) if (!((t[i] >= '0' && t[i] <= '9') || (t[i] >= 'a' && t[i] <= 'f'))) return 0;
    return 1;
}

/* 10/6 ValidateAndRequestTicketWithParam */
static uint32_t tg_validate_with_param(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    NexIn p = ni_struct(in, NULL);
    if (in->err) return NEX_EINVAL;
    uint32_t platform = ni_u32(&p);
    (void)ni_str(&p);   /* (the user name: can be the NSA id itself, so never logged) */
    char *holder = ni_str(&p);
    uint32_t total = ni_u32(&p), n = ni_u32(&p);
    if (p.err || total != n + 4u) return NEX_EINVAL;
    const uint8_t *data = ni_read(&p, n);
    if (p.err) return NEX_EINVAL;
    const char *token = "";
    if (!strcmp(holder, "AuthenticationInfo")) {
        NexIn d = ni_make(data, n, &s->arena), last = ni_make((const uint8_t *)"", 0, &s->arena);
        while (!ni_eof(&d)) {
            last = ni_struct(&d, NULL);
            if (d.err) return NEX_EINVAL;
        }
        token = ni_str(&last);
        if (last.err) return NEX_EINVAL;
    }
    /* "ssbu-port.1.<NSA id, 16 hex digits>.<name>" (token.split(".", 3)) */
    const char *f[4] = {token, NULL, NULL, NULL};
    size_t fl[4] = {0};
    int parts = 1;
    for (const char *q = token; *q && parts < 4; q++)
        if (*q == '.') f[parts++] = q + 1;
    for (int i = 0; i < parts; i++) fl[i] = i + 1 < parts ? (size_t)(f[i + 1] - 1 - f[i]) : strlen(f[i]);
    if (parts != 4 || fl[0] != 9 || strncmp(f[0], "ssbu-port", 9) || !is_lower_hex16(f[2], fl[2])) {
        nex_log(s, 1, "login refused: not a port token (%zu characters)", strlen(token));
        return NEX_RV_INVALID_USERNAME;
    }
    char nsa[17];
    memcpy(nsa, f[2], 16);
    nsa[16] = 0;
    uint64_t pid = nex_pid_of(s->identity ? s->identity : nsa);
    c->pid = pid;
    /* (the account key a tourney status gives each player: the NSA id, also when an EOS identity makes the pid -
     * run b46baac4's key 0x161c7ac940c5d6eb is the token's, nex_pid_of of it its pid 1906908658. Never logged.) */
    account_put(s, pid, strtoull(nsa, NULL, 16));
    NexOut ticket = {0};
    char hex[33];
    issue_ticket(s, pid, NEX_SERVER_PID, nex_datetime_now(s), &ticket, hex);
    nex_log(s, 1, "login: platform %u -> pid %llu", platform, (unsigned long long)pid);
    size_t at = no_struct_begin(out, 0);
    no_u64(out, pid);
    no_buf(out, ticket.p, ticket.n);
    no_str(out, SECURE_URL);
    no_u64(out, nex_datetime_now(s));
    no_str(out, BUILD_NAME);
    no_str(out, hex);
    no_struct_end(out, at);
    no_free(&ticket);
    return 0;
}

/* 10/3 RequestTicket: for the PID this connection logged in as, and no other */
static uint32_t tg_request_ticket(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    uint64_t source = ni_u64(in), target = ni_u64(in);
    if (in->err) return NEX_EINVAL;
    if (!c->pid || source != c->pid) return NEX_CORE_ACCESS_DENIED;
    NexOut ticket = {0};
    char hex[33];
    issue_ticket(s, source, target, nex_datetime_now(s), &ticket, hex);
    no_u32(out, NEX_SUCCESS);
    no_buf(out, ticket.p, ticket.n);
    no_str(out, hex);
    no_free(&ticket);
    return 0;
}

/* ==== Secure Connection (11) ============================================================================ */
typedef struct Fields { int n; char *k[320]; char *v[320]; } Fields;
static void fields_set(Fields *f, NexArena *a, const char *k, size_t kn, const char *v, size_t vn) {
    char *key = nex_tmp(a, kn + 1), *val = nex_tmp(a, vn + 1);
    memcpy(key, k, kn); memcpy(val, v, vn);
    for (int i = 0; i < f->n; i++) if (!strcmp(f->k[i], key)) { f->v[i] = val; return; }
    if (f->n < 320) { f->k[f->n] = key; f->v[f->n] = val; f->n++; }
}
static void fields_put(Fields *f, NexArena *a, const char *k, const char *v) { fields_set(f, a, k, strlen(k), v, strlen(v)); }

/* A client's station as the server tells it: tools/nex/server.py's station_url */
int nex_station_url(NexServer *s, NexConn *c, char *out, size_t cap) {
    NexArena *a = &s->arena;
    Fields f = {0};
    char ipt[16], num[32];
    ip_text(c->ip, ipt);
    fields_put(&f, a, "address", ipt);
    snprintf(num, sizeof num, "%u", c->port);
    fields_put(&f, a, "port", num);
    fields_put(&f, a, "natf", "0"); fields_put(&f, a, "natm", "0"); fields_put(&f, a, "pmp", "0");
    fields_put(&f, a, "sid", "15"); fields_put(&f, a, "upnp", "0");
    const char *scheme = "prudp";
    size_t scheme_n = 5;
    if (c->nurls) {
        const char *u = c->urls[0], *sep = strstr(u, ":/");
        scheme = u;
        scheme_n = sep ? (size_t)(sep - u) : strlen(u);
        const char *rest = sep ? sep + 2 : u + strlen(u);
        while (1) {
            const char *end = strchr(rest, ';');
            size_t len = end ? (size_t)(end - rest) : strlen(rest);
            const char *eq = memchr(rest, '=', len);
            if (eq) fields_set(&f, a, rest, (size_t)(eq - rest), eq + 1, len - (size_t)(eq - rest) - 1);
            if (!end) break;
            rest = end + 1;
        }
    }
    fields_put(&f, a, "address", ipt);
    fields_put(&f, a, "type", "3");
    snprintf(num, sizeof num, "%llu", (unsigned long long)c->pid); fields_put(&f, a, "PID", num);
    snprintf(num, sizeof num, "%u", (uint32_t)c->pid); fields_put(&f, a, "RVCID", num);
    snprintf(num, sizeof num, "%u", c->natm); fields_put(&f, a, "natm", num);
    snprintf(num, sizeof num, "%u", c->natf); fields_put(&f, a, "natf", num);
    for (int i = 0; i < s->npia; i++)
        if (s->pia[i].ip == c->ip) { snprintf(num, sizeof num, "%u", s->pia[i].port); fields_put(&f, a, "port", num); }
    NexOut o = {0};
    no_put(&o, scheme, scheme_n);
    no_put(&o, ":/", 2);
    for (int i = 0; i < f.n; i++) {
        if (i) no_put(&o, ";", 1);
        no_put(&o, f.k[i], strlen(f.k[i]));
        no_put(&o, "=", 1);
        no_put(&o, f.v[i], strlen(f.v[i]));
    }
    int ok = o.n < cap;
    if (ok) { memcpy(out, o.p, o.n); out[o.n] = 0; }
    no_free(&o);
    return ok;
}
uint64_t nex_server_local_pid(NexServer *s) {   /* (no side effects, unlike nex_server_player) */
    for (int i = 0; i < s->nconns[1]; i++) if (s->conns[1][i]->in_by_pid && s->conns[1][i]->pid) return s->conns[1][i]->pid;
    return 0;
}
int nex_server_player(NexServer *s, uint64_t *pid, char *url, size_t cap, uint32_t *rating) {
    for (int i = 0; i < s->nconns[1]; i++) {
        NexConn *c = s->conns[1][i];
        if (!c->in_by_pid || !c->pid) continue;
        *pid = c->pid;
        if (!c->registered || !nex_station_url(s, c, url, cap)) url[0] = 0;
        *rating = nex_rating_of(s, c->pid);
        arena_clear(&s->arena);
        return 1;
    }
    return 0;
}
int nex_url_of_pid(NexServer *s, uint64_t pid, char *out, size_t cap) {
    NexConn *c = nex_by_pid(s, pid);
    if (c) return nex_station_url(s, c, out, cap);
    return s->store.station_url && s->store.station_url(s->store.ctx, pid, out, cap);
}

static uint32_t read_urls(NexIn *in, char **urls, uint32_t *n, int *too_many) {
    uint32_t count = ni_list(in);
    *n = 0; *too_many = 0;
    for (uint32_t i = 0; i < count && !in->err; i++) {
        char *u = ni_str(in);
        if (in->err) break;
        if (*n < NEX_MAX_URLS) urls[(*n)++] = u;
        else *too_many = 1;
        if (u8_chars(u) > 512) *too_many = 1;
    }
    return in->err ? NEX_EINVAL : 0;
}
static void set_urls(NexConn *c, char **urls, uint32_t n) {
    for (int i = 0; i < c->nurls; i++) free(c->urls[i]);
    for (uint32_t i = 0; i < n; i++) c->urls[i] = nex_strdup(urls[i]);
    c->nurls = (int)n;
    c->has_urls = 1;
}
static uint32_t do_register(NexServer *s, NexConn *c, char **urls, uint32_t n, NexOut *out) {
    set_urls(c, urls, n);
    c->registered = 1;
    char url[1024];
    if (!nex_station_url(s, c, url, sizeof url)) url[0] = 0;
    no_u32(out, NEX_SUCCESS);
    no_u32(out, (uint32_t)c->pid);
    no_str(out, url);
    return 0;
}
static uint32_t sc_register(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    char *urls[NEX_MAX_URLS];
    uint32_t n;
    int bad;
    if (read_urls(in, urls, &n, &bad)) return NEX_EINVAL;
    if (bad) return NEX_CORE_INVALID_ARGUMENT;
    return do_register(s, c, urls, n, out);
}
static uint32_t sc_register_ex(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    char *urls[NEX_MAX_URLS];
    uint32_t n;
    int bad;
    if (read_urls(in, urls, &n, &bad)) return NEX_EINVAL;
    (void)ni_str(in);
    uint32_t total = ni_u32(in), m = ni_u32(in);
    if (in->err || total != m + 4u) return NEX_EINVAL;
    ni_read(in, m);
    if (in->err) return NEX_EINVAL;
    if (bad) return NEX_CORE_INVALID_ARGUMENT;
    return do_register(s, c, urls, n, out);
}
static uint32_t sc_request_urls(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)c;
    ni_u32(in);
    uint64_t pid = ni_u64(in);
    if (in->err) return NEX_EINVAL;
    NexConn *t = nex_by_pid(s, pid);
    char url[1024];
    int have = t ? t->registered && nex_station_url(s, t, url, sizeof url)
                 : s->store.station_url && s->store.station_url(s->store.ctx, pid, url, sizeof url);
    no_u8(out, have ? 1 : 0);
    no_u32(out, have ? 1 : 0);
    if (have) no_str(out, url);
    return 0;
}
static uint32_t sc_update_urls(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)s; (void)out;
    char *urls[NEX_MAX_URLS];
    uint32_t n;
    int bad;
    if (read_urls(in, urls, &n, &bad)) return NEX_EINVAL;
    if (bad) return NEX_CORE_INVALID_ARGUMENT;
    set_urls(c, urls, n);
    return 0;
}
static uint32_t sc_replace_url(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)s; (void)c; (void)out;
    ni_str(in); ni_str(in);
    return in->err ? NEX_EINVAL : 0;
}
static uint32_t empty_reply(NexServer *s, NexConn *c, NexIn *in, NexOut *out) { (void)s; (void)c; (void)in; (void)out; return 0; }
static uint32_t read_all_reply(NexServer *s, NexConn *c, NexIn *in, NexOut *out) { (void)s; (void)c; (void)out; in->p = in->end; return 0; }

/* ==== the Online menu's other services (tools/nex/services.py) ========================================= */
static uint32_t u32_zero(NexServer *s, NexConn *c, NexIn *in, NexOut *out) { (void)s; (void)c; (void)in; no_u32(out, 0); return 0; }
static uint32_t ut_integer_settings(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)s; (void)c;
    ni_u32(in);
    if (in->err) return NEX_EINVAL;
    no_u32(out, 0);
    return 0;
}
/* 110/11 GetGameEvents (SSBU's own; param struct {u32, String locale}) -> List<GameEvent>: empty, unless
 * SSBU_TOURNEY_EVENTS is set (a probe for Online > Tourney, which says "This service is not active" without asking
 * the server anything, so it decides from what it took at the start; this list is a candidate). The value is the
 * kinds to send, e.g. "4", "0-7" or "1,4,9": one event per kind, every unnamed number of the event and its one period
 * set to that kind, open from 2000-01-01 to 2099-12-31 (the game's clock reads a fixed 2023 date during online fights,
 * hle_rb_core.c rb_net_fixed_clock, so a window around today would be over then). Layout (kinnay's wiki,
 * Utility-Protocol-(SSBU)): GameEvent {u32, u32, u16, String, String, DateTime x4, Map<String,Variant>,
 * Map<String,List<Variant>>, List<GameEventPeriod>}; GameEventPeriod {u32, u32, DateTime x2, Map<String,Variant>,
 * Map<String,List<Variant>>, u32}. Every field's meaning is unknown; struct version 0 is a guess (that of 110/9's). */
static uint64_t nex_date(int y, int mo, int d, int h, int mi, int sec) {
    return (uint64_t)y << 26 | (uint64_t)mo << 22 | (uint64_t)d << 17 | (uint64_t)h << 12 | (uint64_t)mi << 6 | (uint64_t)sec;
}
static int tourney_event_kinds(const char *v, uint32_t *kinds, int max) {
    int n = 0;
    while (v && *v && n < max) {
        char *e;   /* (decimal, or hex with 0x: "08" is 8) */
        unsigned long a = strtoul(v, &e, (v[0] == '0' && (v[1] | 32) == 'x') ? 16 : 10), b = a;
        if (e == v) break;
        if (*e == '-') { const char *f = e + 1; b = strtoul(f, &e, (f[0] == '0' && (f[1] | 32) == 'x') ? 16 : 10); if (e == f) b = a; }
        for (unsigned long k = a; k <= b && n < max; k++) kinds[n++] = (uint32_t)k;
        v = *e == ',' ? e + 1 : e;
        if (*e != ',') break;
    }
    return n;
}
/* The event's rules (SSBU_TOURNEY_RULES=1; unset: the four maps empty, as before), as the game's parser 0x171ff00 reads them:
 * the event's Map<String, Variant> (A) and Map<String, List<Variant>> (B), each period's two of the same (C, D). Every
 * scalar the parser reads is overwritten (a key left out is 0, not the menu's default) and its list buffer is not
 * cleared between keys, so each list key is sent, empty or not. Integers: Variant 1 (s64).
 * SSBU_TOURNEY_STOCK (3), SSBU_TOURNEY_TIME (420 s), SSBU_TOURNEY_SUDDENDEATH (0: off; 1 on), SSBU_TOURNEY_MELEE_RULE (1, a guess: stock), SSBU_TOURNEY_HP (150),
 * SSBU_TOURNEY_STAGES: "id[:form],..." the stage list (form 0 normal, 1 Battlefield, 2 Omega; the ids' numbering is not
 * known yet: unset, none sent), SSBU_TOURNEY_FIGHTERS: "id,..." fighter_flags (unset: none). */
static unsigned long tr_env(const char *name, unsigned long dflt) {
    const char *v = getenv(name);
    return v && *v ? strtoul(v, NULL, 0) : dflt;
}
static void tr_int(NexOut *o, const char *key, int64_t v) { no_str(o, key); no_u8(o, 1); no_u64(o, (uint64_t)v); }
static void tr_list(NexOut *o, const char *key, const int64_t *v, int n) {
    no_str(o, key); no_u32(o, (uint32_t)n);
    for (int i = 0; i < n; i++) { no_u8(o, 1); no_u64(o, (uint64_t)v[i]); }
}
static int tr_parse(const char *v, int64_t *a, int64_t *b, int max) {   /* "x[:y],..." */
    int n = 0;
    while (v && *v && n < max) {
        char *e;
        long x = strtol(v, &e, 0);
        if (e == v) break;
        long y = 0;
        if (*e == ':') { const char *f = e + 1; y = strtol(f, &e, 0); }
        a[n] = x; if (b) b[n] = y; n++;
        if (*e != ',') break;
        v = e + 1;
    }
    return n;
}
static int tourney_rules_on(void) { const char *v = getenv("SSBU_TOURNEY_RULES"); return v && !strcmp(v, "1"); }
static void tourney_event_maps(NexOut *o) {
    if (!tourney_rules_on()) { no_u32(o, 0); no_u32(o, 0); return; }
    no_u32(o, 5);
    tr_int(o, "amiibo", 0); tr_int(o, "operation_id", 1); tr_int(o, "spirits", 0); tr_int(o, "team", 0);
    /* The game's wait for the opponents' stations before each match (the tourney manager's state 7, main+0x16c5520):
     * it goes on once the stations in its match have connected, or after (this - 15) seconds (main+0x16c5594: a u16 less
     * 15 compared unsigned, so 1..14 never time out; 0 reads as 60). With made-up opponents (SSBU_T201=auto) none ever
     * connects: 60 made every match wait 45 s (run AJ); 16 waits ~1 s. In bracket mode a real opponent connects at
     * once (two-window run, 2026-12-15) but a made-up one still waited 45 s: 25 waits 10 s at most. */
    const char *t201v = getenv("SSBU_T201");
    unsigned long entry = tr_env("SSBU_TOURNEY_ENTRY_SECONDS",
                                 t201v && !strcmp(t201v, "auto") ? 16 : t201v && !strcmp(t201v, "bracket") ? 25 : 60);
    if (entry && entry < 15) entry = 15;
    if (entry > 0xffff) entry = 0xffff;
    tr_int(o, "tournament_entry_max_seconds", (int64_t)entry);
    int64_t st[64], sf[64], fi[128];
    int ns = tr_parse(getenv("SSBU_TOURNEY_STAGES"), st, sf, 64), nf = tr_parse(getenv("SSBU_TOURNEY_FIGHTERS"), fi, NULL, 128);
    no_u32(o, 3);
    tr_list(o, "competition_stage_flags", st, ns);
    tr_list(o, "competition_stage_type", sf, ns);
    tr_list(o, "fighter_flags", fi, nf);
}
static void tourney_period_maps(NexOut *o) {
    if (!tourney_rules_on()) { no_u32(o, 0); no_u32(o, 0); return; }
    no_u32(o, 19);
    tr_int(o, "body_option", 0); tr_int(o, "body_size", 0); tr_int(o, "camera", 0); tr_int(o, "charge", 0);
    tr_int(o, "defence_reaction", 10); tr_int(o, "drop_bomb", 0); tr_int(o, "head_option", 0);
    tr_int(o, "hp", (int64_t)tr_env("SSBU_TOURNEY_HP", 150)); tr_int(o, "is_suddendeath", (int64_t)tr_env("SSBU_TOURNEY_SUDDENDEATH", 0));
    tr_int(o, "item_appear", 0); tr_int(o, "melee_kind", (int64_t)tr_env("SSBU_TOURNEY_MELEE_KIND", 0));
    tr_int(o, "melee_rule", (int64_t)tr_env("SSBU_TOURNEY_MELEE_RULE", 1)); tr_int(o, "scaledown_stage", 1);
    tr_int(o, "speed", 0); tr_int(o, "stage_gimmick", 0); tr_int(o, "state_option", 0);
    tr_int(o, "stock", (int64_t)tr_env("SSBU_TOURNEY_STOCK", 3)); tr_int(o, "time_sec", (int64_t)tr_env("SSBU_TOURNEY_TIME", 420));
    tr_int(o, "weight", 0);
    no_u32(o, 6);
    tr_list(o, "item_flags", NULL, 0);
    tr_list(o, "prize_index", NULL, 0); tr_list(o, "prize_param0", NULL, 0); tr_list(o, "prize_param1", NULL, 0);
    tr_list(o, "prize_type", NULL, 0); tr_list(o, "prize_value", NULL, 0);
}
static uint32_t ut_game_events(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)c; (void)in;
    const char *v = getenv("SSBU_TOURNEY_EVENTS");
    uint32_t kinds[16];
    int n = v && *v ? tourney_event_kinds(v, kinds, 16) : 0;
    if (!n) { no_u32(out, 0); return 0; }   /* (as before: an empty list, the parameter not read) */
    uint64_t from = nex_date(2000, 1, 1, 0, 0, 0), to = nex_date(2099, 12, 31, 23, 59, 59);
    const char *dates = getenv("SSBU_TOURNEY_DATES");   /* "near": from a day ago to a week ahead (UTC), not 2000-2099 */
    if (dates && !strcmp(dates, "near")) {
        time_t now = time(NULL), a = now - 86400, b = now + 7 * 86400;
        struct tm g;
#ifdef _WIN32
        gmtime_s(&g, &a);
#else
        gmtime_r(&a, &g);
#endif
        from = nex_date(g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
#ifdef _WIN32
        gmtime_s(&g, &b);
#else
        gmtime_r(&b, &g);
#endif
        to = nex_date(g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
    }
    no_u32(out, (uint32_t)n);
    for (int i = 0; i < n; i++) {
        uint32_t k = kinds[i];
        size_t at = no_struct_begin(out, 0);
        no_u32(out, k); no_u32(out, k); no_u16(out, k);
        no_str(out, "OpenSmash"); no_str(out, "");
        no_u64(out, from); no_u64(out, from); no_u64(out, to); no_u64(out, to);
        tourney_event_maps(out);          /* the two maps (empty unless SSBU_TOURNEY_RULES=1) */
        no_u32(out, 1);                   /* one period */
        size_t pat = no_struct_begin(out, 0);
        no_u32(out, k); no_u32(out, k);
        no_u64(out, from); no_u64(out, to);
        tourney_period_maps(out);
        no_u32(out, k);
        no_struct_end(out, pat);
        no_struct_end(out, at);
    }
    char list[16 * 11 + 1];
    size_t at = 0;
    for (int i = 0; i < n && at < sizeof list - 12; i++) at += (size_t)snprintf(list + at, sizeof list - at, "%s%u", i ? "," : "", kinds[i]);
    list[at] = 0;
    nex_log(s, 1, "110/11 GetGameEvents: %d made-up event(s) sent%s, kinds %s (SSBU_TOURNEY_EVENTS=%s%s), open %llu-%02llu-%02llu to %llu-%02llu-%02llu, %zu bytes",
            n, tourney_rules_on() ? " with rules (SSBU_TOURNEY_RULES=1)" : "", list, v, n == 16 ? "; 16 at most" : "", (unsigned long long)(from >> 26), (unsigned long long)(from >> 22 & 15), (unsigned long long)(from >> 17 & 31),
            (unsigned long long)(to >> 26), (unsigned long long)(to >> 22 & 15), (unsigned long long)(to >> 17 & 31), out->n);
    return 0;
}
/* Up to n numbers (base 10, or hex with 0x) from an environment variable, separated by commas: how many were given */
static int env_numbers(const char *name, uint32_t *v, int n) {
    const char *t = getenv(name);
    int k = 0;
    while (t && *t && k < n) {
        char *e;
        unsigned long x = strtoul(t, &e, (t[0] == '0' && (t[1] | 32) == 'x') ? 16 : 10);
        if (e == t) break;
        v[k++] = (uint32_t)x;
        t = *e == ',' ? e + 1 : e;
        if (*e != ',') break;
    }
    return k;
}
/* 110/9 {u32, u32, String} -> {u32, u32, u32}: zeros; the game hands the answer back in 110/10
 * (SSBU_UT9=a,b,c: these numbers instead, a probe for Online > Tourney) */
static uint32_t ut_9(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)c;
    NexIn p = ni_struct(in, NULL);
    if (in->err) return NEX_EINVAL;
    uint32_t a = ni_u32(&p), b = ni_u32(&p); ni_str(&p);
    if (p.err) return NEX_EINVAL;
    uint32_t v[3] = {0, 0, 0};
    int n = env_numbers("SSBU_UT9", v, 3);
    if (n) nex_log(s, 1, "110/9 (%u, %u): answered %u, %u, %u (SSBU_UT9)", a, b, v[0], v[1], v[2]);
    size_t at = no_struct_begin(out, 0);
    no_u32(out, v[0]); no_u32(out, v[1]); no_u32(out, v[2]);
    no_struct_end(out, at);
    return 0;
}
/* 110/10 {{u32, u32, u32} (110/9's answer), i32} -> {bool, u32} (kinnay's wiki): the bytes 00 00 FF FF FF FF, as ever
 * (SSBU_UT10=b,n: a one-byte bool b and u32 n instead, a probe for Online > Tourney) */
static uint32_t ut_10(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)c;
    in->p = in->end;
    uint32_t v[2] = {0, 0xFFFFFFFFu};
    int n = env_numbers("SSBU_UT10", v, 2);
    if (n) nex_log(s, 1, "110/10: answered %s, %u (SSBU_UT10)", v[0] ? "true" : "false", v[1]);
    size_t at = no_struct_begin(out, 0);
    if (n) { no_u8(out, v[0] != 0); no_u32(out, v[1]); }
    else { no_u16(out, 0); no_u32(out, 0xFFFFFFFFu); }
    no_struct_end(out, at);
    return 0;
}
static uint32_t ds_get_meta(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)c; (void)out;
    NexIn p = ni_struct(in, NULL);
    if (in->err) return NEX_EINVAL;
    uint64_t data_id = ni_u64(&p);
    NexIn t = ni_struct(&p, NULL);
    if (p.err) return NEX_EINVAL;
    uint64_t owner = ni_u64(&t);
    uint32_t slot = ni_u16(&t);
    if (t.err) return NEX_EINVAL;
    const char *probe = getenv("SSBU_TOURNEY_EVENTS");   /* (with the Tourney probe on: which object the game asked for) */
    if (probe && *probe) nex_log(s, 1, "115/8 GetMeta: data id %llu, owner %llu, slot %u: not found", (unsigned long long)data_id, (unsigned long long)owner, slot);
    return NEX_DATASTORE_NOT_FOUND;
}
/* ---- fighter records: DataStore 82 posts one, 84 gives them back (tools/nex/services.py Powers) ---- */
#define MAX_POWER_ENTRIES 4096
static uint64_t power_pid(const uint8_t *e) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | e[i]; return v; }
static int power_put(NexServer *s, uint64_t pid, const uint8_t *rec) {
    for (int i = 0; i < s->npowers; i++) {
        uint8_t *e = s->powers + (size_t)i * NEX_POWER_ENTRY;
        if (power_pid(e) == pid && e[8] == rec[0]) { memcpy(e + 8, rec, NEX_POWER_RECORD); return 1; }
    }
    if (s->npowers >= MAX_POWER_ENTRIES) return 0;
    if (s->npowers == s->cappowers) {
        s->cappowers = s->cappowers ? s->cappowers * 2 : 16;
        s->powers = realloc(s->powers, (size_t)s->cappowers * NEX_POWER_ENTRY);
        if (!s->powers) abort();
    }
    uint8_t *e = s->powers + (size_t)s->npowers++ * NEX_POWER_ENTRY;
    for (int i = 0; i < 8; i++) e[i] = (uint8_t)(pid >> (8 * i));
    memcpy(e + 8, rec, NEX_POWER_RECORD);
    return 1;
}
const uint8_t *nex_server_powers(NexServer *s, size_t *n) { *n = (size_t)s->npowers * NEX_POWER_ENTRY; return s->powers; }
void nex_server_set_powers(NexServer *s, const uint8_t *data, size_t n) {
    for (size_t at = 0; at + NEX_POWER_ENTRY <= n; at += NEX_POWER_ENTRY) power_put(s, power_pid(data + at), data + at + 8);
}
/* 115/82 (SSBU's own) {u8 fighter, u32, u32, u32, DateTime, u32} -> nothing: one of the player's fighter records
 * (its GSP), posted as a match is set up and after it; kept */
static uint32_t ds_post_power(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)out;
    NexIn p = ni_struct(in, NULL);
    if (in->err) return NEX_EINVAL;
    if (p.end - p.p != NEX_POWER_RECORD) return NEX_CORE_INVALID_ARGUMENT;
    const uint8_t *r = p.d + p.p;
    nex_log(s, 1, "pid %llu: fighter %u's record: %u %u %u", (unsigned long long)c->pid, r[0],
            (unsigned)(r[1] | r[2] << 8 | r[3] << 16 | (uint32_t)r[4] << 24),
            (unsigned)(r[5] | r[6] << 8 | r[7] << 16 | (uint32_t)r[8] << 24),
            (unsigned)(r[9] | r[10] << 8 | r[11] << 16 | (uint32_t)r[12] << 24));
    if (power_put(s, c->pid, r) && s->io.powers_changed) s->io.powers_changed(s->io.ctx);
    return 0;
}
/* 115/84 -> Map<u8 fighter, the records 82 posts> (by fighter), then a structure {u32, u32, u32, u64}: zeros */
static uint32_t ds_84(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)in;
    const uint8_t *mine[256] = {0};
    uint32_t count = 0;
    for (int i = 0; i < s->npowers; i++) {
        const uint8_t *e = s->powers + (size_t)i * NEX_POWER_ENTRY;
        if (power_pid(e) == c->pid && !mine[e[8]]) { mine[e[8]] = e + 8; count++; }
    }
    nex_log(s, 1, "pid %llu: %u fighter record%s given back", (unsigned long long)c->pid, (unsigned)count, count == 1 ? "" : "s");
    no_u32(out, count);
    for (int f = 0; f < 256; f++) {
        if (!mine[f]) continue;
        const uint8_t *r = mine[f];
        nex_log(s, 1, "pid %llu: fighter %d's record given back: %u", (unsigned long long)c->pid, f,
                (unsigned)(r[1] | r[2] << 8 | r[3] << 16 | (uint32_t)r[4] << 24));
        no_u8(out, (uint32_t)f);
        size_t at = no_struct_begin(out, 0);
        no_put(out, mine[f], NEX_POWER_RECORD);
        no_struct_end(out, at);
    }
    size_t at = no_struct_begin(out, 0);
    no_u32(out, 0); no_u32(out, 0); no_u32(out, 0); no_u64(out, 0);
    no_struct_end(out, at);
    return 0;
}
/* 115/24 PreparePostObject (DataStorePreparePostParam; after each tourney battle, size 0x4200-0x5020, data type 0x12) ->
 * DataStoreReqPostInfo {u64 data id, String url, List<KeyValue> headers, List<KeyValue> form fields, String root CA}.
 * Unanswered (an error) unless SSBU_DS24=1: then a data id and SSBU_DS24_URL (default http://127.0.0.1:9/upload), a
 * place the game's upload will fail to reach: a test of whether the error reply is what stops the tourney after a battle. */
static uint32_t ds_prepare_post(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    in->p = in->end;
    const char *url = getenv("SSBU_DS24_URL");
    size_t at = no_struct_begin(out, 0);
    no_u64(out, c->pid);
    no_str(out, url && *url ? url : "http://127.0.0.1:9/upload");
    no_u32(out, 0); no_u32(out, 0);
    no_str(out, "");
    no_struct_end(out, at);
    nex_log(s, 1, "115/24 PreparePostObject: answered (SSBU_DS24=1): data id %llu, url %s", (unsigned long long)c->pid, url && *url ? url : "http://127.0.0.1:9/upload");
    return 0;
}
/* 115/21 PostMetaBinary (DataStorePreparePostParam) -> u64 data id: nothing kept, the PID as the id */
static uint32_t ds_post_meta_binary(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)s;
    ni_struct(in, NULL);
    if (in->err) return NEX_EINVAL;
    no_u64(out, c->pid);
    return 0;
}
/* 115/95 (SSBU's own, no parameters) -> structure {bool}: false (SSBU_DS95=1: true, a probe: a yes/no the game takes
 * at the start, a candidate for Online > Tourney's "This service is not active") */
static uint32_t ds_95(NexServer *s, NexConn *c, NexIn *in, NexOut *out) {
    (void)c; (void)in;
    const char *v = getenv("SSBU_DS95");
    int yes = v && !strcmp(v, "1");
    if (yes) nex_log(s, 1, "115/95: answered true (SSBU_DS95=1)");
    size_t at = no_struct_begin(out, 0);
    no_u8(out, yes ? 1 : 0);
    no_struct_end(out, at);
    return 0;
}

/* ---- the Tournament protocol (201, SSBU's own; its methods' forms aren't known yet): a probe ----
 * SSBU_T201=<n>: each call is logged with its parameters whole and answered with n zero bytes (0: an empty answer);
 * SSBU_T201_<method>=<hex>: that method answered with these bytes instead. Unset: not implemented, as ever.
 * SSBU_T201=auto: each answered in the form the game reads (SSBU_T201_JOIN=<n>: what 9, joining, answers), one real
 * player against made-up ones. SSBU_T201=bracket: the same engine for real players sharing this server (a private
 * room's host serving it, SSBU_NEX_SERVE): one bracket for all who join an event, made-up players in the empty
 * slots. (2026-12-15: the state was one player's file-static t201_me / t201_br - a second player's 9 wiped the
 * first's bracket; it is now per tourney and per player, in NexServer.t201.) */
#define T201_MAX 32                     /* slots: 8, 16 or 32, 1-on-1 */
#define T201_KEYS 32                    /* match keys 1..31: a heap, 1 the final */
#define T201_FAKE 100000u               /* a made-up player's pid: 100000 + its slot */
enum { T201_FILLING, T201_RUNNING, T201_OVER };
/* What the server knows of the last player who joined, for the probe's status (SSBU_T201_FLOW=probe, or a size the
 * bracket does not do) and a caller in no tourney: the game's listener for notifications 201000-201999 (0x171f9d0)
 * keeps param1 as the match id once (param2 0 the first time) and param2 as the state; the status's D byte is the
 * server's phase, and the game polls status (12) while D is below that state. */
typedef struct T201Me { uint64_t pid, event; uint32_t match; int state; uint8_t elem[96]; size_t elen; } T201Me;
typedef struct { uint32_t type; uint64_t p1, p2, p3; } T201Push;
typedef struct T201Probe { uint64_t pid, event; double next; T201Push item[64]; int n, at, on; } T201Probe;
/* the bracket as one status shows it: every match's list, and the winners known */
typedef struct T201View { uint32_t list[T201_KEYS][2]; int len[T201_KEYS]; uint32_t winner[T201_KEYS]; } T201View;
typedef struct T201Match {
    int decided;
    int nrep; struct { uint32_t pid, winner; } rep[2];   /* (201/14 from its players, the winner as each saw it) */
    double first_at;                                     /* (the first report's time: REPORT_WAIT) */
    uint32_t present[2]; int npresent;                   /* (201/13: the match started for them) */
} T201Match;
typedef struct T201Player {
    uint32_t pid;
    uint64_t account; int has_account;   /* (the login's NSA id: the u64 the game finds itself by) */
    uint32_t rating; uint16_t rd;        /* (the join's: echoed in its PlayerInfo - bracket only; auto as ever 1500/350) */
    uint8_t elem[96]; size_t elen;       /* (the join's first player entry: fighter, colour, name) */
    int slot, mine;                      /* (its seed, its current match's key) */
    int C, D, view;                      /* (what its status shows: C, D and the snapshot of the bracket) */
    int out, left, detached;             /* (out: lost, or the tourney over for it; left: 11 or gone past the grace
                                            time - forfeits; detached: joined another tourney since) */
    int lag, lag_view, lag_D;            /* (its next status the bracket as it stood: see t201_close_round) */
    int post_polled;                     /* (its post-result status already had, its round still open: see t201_close_round) */
    int push_state, repush; double push_at;
    uint32_t held_for;                   /* (its round's push held until this lag winner's: see t201_hold_opponents) */
    double gone_at;                      /* (its secure connection closed: forfeits GRACE s later unless it is back) */
} T201Player;
typedef struct T201Tourney {
    struct T201Tourney *next;
    uint32_t tid;                        /* (201/9's answer, every push's param1; the game echoes it in 11-14) */
    uint32_t serial;                     /* (unique: auto tourneys all have tid 1; the gathering tag's high half) */
    uint64_t event; char *part;          /* (who joins it: the same event and lobby part, as mm_auto's same_part) */
    int is_auto, phase, size, rounds, round;
    int size_fixed;                      /* (its size told to a game already: t201_fit leaves it) */
    double fill_at, over_at;
    T201Player p[T201_MAX]; int np;      /* (the real players, in join order) */
    uint32_t slot[T201_MAX];             /* (the seeded bracket's pids by slot) */
    T201View live; T201Match m[T201_KEYS];
    T201View snap[6];                    /* (the bracket as each round began; [rounds]: after the final) */
} T201Tourney;
struct T201 { T201Tourney *list; uint32_t next_tid, next_serial; T201Me me; T201Probe probe;
              uint32_t room[64]; int nroom; double room_at; int start_now;   /* (v16: nex_t201_room, nex_t201_start_now) */ };
static void t201_probe_start(NexServer *s, uint64_t pid, uint64_t event);

static struct T201 *t201_of(NexServer *s) {
    if (!s->t201) {
        s->t201 = calloc(1, sizeof *s->t201);
        if (!s->t201) abort();
        s->t201->next_tid = 1;
        s->t201->next_serial = 1;
    }
    return s->t201;
}
static void t201_pushed(T201Me *me, uint32_t type, uint64_t p1, uint64_t p2) {
    if (type < 201000 || type > 201999) return;
    if (!me->match && (uint32_t)p2) return;   /* (as the game: dropped) */
    if (me->match && me->match != (uint32_t)p1) return;
    me->match = (uint32_t)p1;
    me->state = (uint8_t)p2;
}
static unsigned long t201_env(const char *name, unsigned long dflt) {
    const char *v = getenv(name);
    return v && *v ? strtoul(v, NULL, 0) : dflt;
}
static double t201_envf(const char *name, double dflt) {
    const char *v = getenv(name);
    return v && *v ? atof(v) : dflt;
}
static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

/* the account table (10/6) */
static void account_put(NexServer *s, uint64_t pid, uint64_t account) {
    for (int i = 0; i < s->naccts; i++) if (s->accts[i].pid == pid) { s->accts[i].account = account; return; }
    if (s->naccts == s->capaccts) {
        s->capaccts = s->capaccts ? s->capaccts * 2 : 16;
        s->accts = realloc(s->accts, (size_t)s->capaccts * sizeof *s->accts);
        if (!s->accts) abort();
    }
    s->accts[s->naccts].pid = pid;
    s->accts[s->naccts].account = account;
    s->naccts++;
}
uint64_t nex_account_of(NexServer *s, uint64_t pid, int *known) {
    for (int i = 0; i < s->naccts; i++) if (s->accts[i].pid == pid) { if (known) *known = 1; return s->accts[i].account; }
    if (known) *known = 0;
    return 0;
}

/* The status (method 12's answer, read by 0x2b03a0; its use in the scene: 0x170a1a0, 0x16c5200):
 * Structure {u32 A, u32 B, u8 C, u8 D, u32 E, Map<u32, MatchInfo>, Map<u32, PlayerInfo>}, every structure with its header.
 *   C: 0, 2 or 3 (3 skips a check, 0x172bcc0); D: the phase (here the last state pushed);
 *   MatchInfo {u32 id, u32, u8 round (the game's own match must be in round D; its bracket size counts round 0's),
 *     u8 stage (0xff: none), u8, List<u32> pids, u8, u64};
 *   PlayerInfo {u32 pid, u64 account, u32 (1500), u16 (350), u8, u8 (<=2), u8 (<=4), List<the join's player entry> (<=2)}.
 * The game sizes the bracket from the first status only: per match 2 pids (1v1) with 8, 16 or 32 players, or 4 pids with
 * 16-64. SSBU_T201_PLAYERS (8), SSBU_T201_PER_MATCH (2), SSBU_T201_A/B/C/E (0), SSBU_T201_D (default: the state),
 * SSBU_T201_ACCOUNT (the player's own u64, the local
 * account's key: the game finds itself by it; default its pid), SSBU_T201_ROUND (every match's round, no history; default: round 0's
 * matches plus the player's own of rounds 1..D). The other players are made up: pids 100001 and on. (The probe's
 * status, SSBU_T201_FLOW=probe; the bracket's is t201_bracket_status.) */
static const char *t201_status(const T201Me *me, NexOut *out, char *how, size_t hn) {
    unsigned long players = t201_env("SSBU_T201_PLAYERS", 8), per = t201_env("SSBU_T201_PER_MATCH", 2);
    if (players < 2 || players > 64) players = 8;
    if (per != 2 && per != 4) per = 2;
    if (players % per) players -= players % per;
    uint32_t pids[64];
    pids[0] = (uint32_t)me->pid;
    for (unsigned long i = 1; i < players; i++) pids[i] = T201_FAKE + (uint32_t)i;
    uint32_t match = me->match ? me->match : 1;
    int d = me->state >= 0 && me->state < 0xff ? me->state : 0;
    const char *dv = getenv("SSBU_T201_D");
    if (dv && *dv) d = (int)strtoul(dv, NULL, 0);
    size_t at = no_struct_begin(out, 0);
    no_u32(out, (uint32_t)t201_env("SSBU_T201_A", 0)); no_u32(out, (uint32_t)t201_env("SSBU_T201_B", 0));
    no_u8(out, (uint32_t)t201_env("SSBU_T201_C", 0)); no_u8(out, (uint32_t)d); no_u32(out, (uint32_t)t201_env("SSBU_T201_E", 0));
    unsigned long matches = players / per;
    /* The bracket's history: round 0's matches always (round byte 0: the game seeds its bracket chart, 0x237ee50, from
     * them alone and finds the player there; with none it throws out_of_range), and for D > 0 the player's own match of
     * each later round 1..D, the current one (round D) first: the my-match check (0x172bcc0) takes the first match with
     * the player's pid and wants its round to be D. SSBU_T201_ROUND=<n>: the old form, every match in round n, no history. */
    const char *rv = getenv("SSBU_T201_ROUND");
    int old = rv && *rv;
    unsigned long round0 = old ? strtoul(rv, NULL, 0) : 0;
    unsigned long later = old ? 0 : (unsigned long)d;
    for (unsigned long r = 1; r <= later; r++) if ((1ul << r) * per / 2 >= players) { later = r - 1; break; }   /* (no round past the final) */
    no_u32(out, (uint32_t)(matches + later));
    for (unsigned long r = later; r >= 1; r--) {
        uint32_t id = r == later ? match : match + 1000 + (uint32_t)r;
        no_u32(out, id);
        size_t mi = no_struct_begin(out, 0);
        no_u32(out, id); no_u32(out, 1); no_u8(out, (uint32_t)r); no_u8(out, 0xff); no_u8(out, 0);
        no_u32(out, (uint32_t)per);
        no_u32(out, pids[0]);
        for (unsigned long k = 1; k < per; k++) no_u32(out, pids[((k << r) * (per / 2)) % players]);   /* (an opponent from another round-0 match) */
        no_u8(out, 0); no_u64(out, 0);
        no_struct_end(out, mi);
    }
    for (unsigned long m = 0; m < matches; m++) {   /* (round 0; the player's own match first, with the id pushed to it when it is current) */
        uint32_t id = later ? match + 1 + (uint32_t)m : (m ? match + (uint32_t)m : match);
        no_u32(out, id);
        size_t mi = no_struct_begin(out, 0);
        no_u32(out, id); no_u32(out, 1); no_u8(out, (uint32_t)round0); no_u8(out, 0xff); no_u8(out, 0);
        no_u32(out, (uint32_t)per);
        for (unsigned long k = 0; k < per; k++) no_u32(out, pids[m * per + k]);
        no_u8(out, 0); no_u64(out, 0);
        no_struct_end(out, mi);
    }
    no_u32(out, (uint32_t)players);
    const char *acc = getenv("SSBU_T201_ACCOUNT");
    for (unsigned long i = 0; i < players; i++) {
        no_u32(out, pids[i]);
        size_t pi = no_struct_begin(out, 0);
        no_u32(out, pids[i]);
        no_u64(out, acc && *acc && !i ? strtoull(acc, NULL, 0) : pids[i]);
        no_u32(out, 1500); no_u16(out, 350); no_u8(out, 0); no_u8(out, 0); no_u8(out, 0);
        if (me->elen) { no_u32(out, 1); no_put(out, me->elem, me->elen); }   /* (the join's own entry, for all) */
        else no_u32(out, 0);
        no_struct_end(out, pi);
    }
    no_struct_end(out, at);
    snprintf(how, hn, "a status: phase D %d, %lu players in %lu matches of %lu (own match %u), %lu later round(s)%s", d, players, matches, per, match,
             later, acc && *acc ? "" : ", own account key unknown (SSBU_T201_ACCOUNT unset)");
    return how;
}

/* The bracket (SSBU_T201=auto or bracket, with SSBU_T201_PER_MATCH 2 and 8, 16 or 32 players; SSBU_T201_FLOW=probe:
 * the old scripted pushes and status instead): single elimination, as the game's tourney scene reads it (0x16c3c00
 * idle, 0x16c5200 poll, 0x16c83b0 after the battle):
 *   - the matches are a heap: key 1 the final, 2-3 the semi-finals, ..., the first round's at the bottom; every key in
 *     every status (the game keeps them in key order and takes the lowest as the final), a later round's list empty
 *     until it is known (the game copies a list only when it is longer); a real player first against a made-up one
 *     (every proven run had the player first: being second is untested);
 *   - one notification type 201000, param1 the tourney id (1 under auto), param2 the round in play, equal to the
 *     status's D: (tid, 0) once the bracket starts, then one only when a round closes - every match in it decided.
 *     Never ahead: a state pushed early is kept and spoils the next poll;
 *   - method 14 {tourney id (param1), match key, winner pid, u64}: a match against a made-up player is decided by the
 *     real one's report (SSBU_T201_RESULT=win|lose forces it); between two real ones both reports must agree, else
 *     SSBU_T201_DISPUTE decides. Lost, or the final played: C 3 ("over"), D the next round, pushed.
 * auto: one real player in slot 0 and 7 (15, 31) made up, started at the join, (1, 0) SSBU_T201_START_SECONDS (3)
 * later - byte for byte the single-player flow of runs b46baac4 (win) and 60cbec7a (lose).
 * bracket: everyone who joins the same event (and lobby part) in one bracket of SSBU_T201_PLAYERS (8) slots; it starts
 * full, or SSBU_T201_FILL_SECONDS (30; 0: never) after the first join with made-up players in the empty slots, seeded by
 * SSBU_T201_SEED: order|together (the real players in join order in the first slots: they meet early), apart (spread:
 * they meet as late as can be), shuffle (the real players in the first slots as together, in a random order: random
 * first-round pairs; the same order for the same roster, so the bracket seen while filling is the one that starts). */
static int t201_round_of(const T201Tourney *t, int key) { int d = 0; while (key >> (d + 1)) d++; return t->rounds - 1 - d; }
static int t201_lo(const T201Tourney *t, int r) { return 1 << (t->rounds - 1 - r); }   /* (round r's keys: lo .. 2 lo - 1) */
static T201Player *t201_player(T201Tourney *t, uint32_t pid) {   /* (a real player of t, even one gone elsewhere) */
    for (int i = 0; i < t->np; i++) if (t->p[i].pid == pid) return &t->p[i];
    return NULL;
}
static T201Player *t201_find(NexServer *s, uint64_t pid, T201Tourney **tt) {   /* (pid's tourney: one at most) */
    if (!s->t201) return NULL;
    for (T201Tourney *t = s->t201->list; t; t = t->next)
        for (int i = 0; i < t->np; i++)
            if (t->p[i].pid == (uint32_t)pid && !t->p[i].detached) { if (tt) *tt = t; return &t->p[i]; }
    return NULL;
}
static int t201_bracket_ok(NexServer *s, int log) {
    const char *f = getenv("SSBU_T201_FLOW");
    unsigned long players = t201_env("SSBU_T201_PLAYERS", 8), per = t201_env("SSBU_T201_PER_MATCH", 2);
    if ((f && !strcmp(f, "probe")) || per != 2 || (players != 8 && players != 16 && players != 32)) {
        if (log)
            nex_log(s, 1, "201 bracket: off (%s): the scripted pushes (SSBU_T201_NOTIFY) and status instead",
                    f && !strcmp(f, "probe") ? "SSBU_T201_FLOW=probe" : "only 1-on-1 with 8, 16 or 32 players");
        return 0;
    }
    return 1;
}
/* The slots' pids, seeded from the roster (the start and a status asked for while filling: the same bracket) */
static void t201_seed(const T201Tourney *t, uint32_t *slot) {
    for (int i = 0; i < t->size; i++) slot[i] = 0;
    const char *how = getenv("SSBU_T201_SEED");
    int apart = !t->is_auto && how && !strcmp(how, "apart"), shuffle = !t->is_auto && how && !strcmp(how, "shuffle");
    int bits = 0;
    while ((1 << bits) < t->size) bits++;
    int ord[64], n = t->np < t->size ? t->np : t->size;
    if (n > 64) n = 64;
    for (int i = 0; i < n; i++) ord[i] = i;
    if (shuffle) {   /* (by a hash of this server's random salt, the tourney and each pid: a join never reorders the others') */
        static uint64_t salt;
        if (!salt) salt = ((uint64_t)time(NULL) * 0x9e3779b97f4a7c15ull) ^ ((uint64_t)clock() << 20) ^ (uint64_t)(uintptr_t)&salt;
        uint64_t key[64];
        for (int i = 0; i < n; i++) {
            uint64_t z = salt ^ ((uint64_t)t->tid << 32) ^ t->p[i].pid;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull; z = (z ^ (z >> 27)) * 0x94d049bb133111ebull; key[i] = z ^ (z >> 31);
        }
        for (int i = 1; i < n; i++) { int x = ord[i], j = i; while (j > 0 && key[ord[j - 1]] > key[x]) { ord[j] = ord[j - 1]; j--; } ord[j] = x; }
    }
    for (int i = 0; i < n; i++) {
        int at = i;
        if (apart || shuffle) {   /* (shuffle too, 2026-12-29: so with fewer players than slots the made-up ones are spread one a
                                   * match - every made-up player a bye for one real player - not paired with each other) */   /* (bit-reversed: 0, 4, 2, 6, 1, ... of 8 - the first two meet in the final, four in the semis) */
            at = 0;
            for (int b = 0; b < bits; b++) if (i >> b & 1) at |= 1 << (bits - 1 - b);
        }
        slot[at] = t->p[ord[i]].pid;
    }
    for (int i = 0; i < t->size; i++) if (!slot[i]) slot[i] = T201_FAKE + (uint32_t)i;
}
static void t201_pair(T201Tourney *t, T201View *v, int key, uint32_t a, uint32_t b) {
    if (!t201_player(t, a) && t201_player(t, b)) { uint32_t x = a; a = b; b = x; }   /* (a real player first against a made-up one) */
    v->list[key][0] = a; v->list[key][1] = b; v->len[key] = 2;
}
static void t201_round0(T201Tourney *t, T201View *v, const uint32_t *slot) {
    memset(v, 0, sizeof *v);
    int leaf = t201_lo(t, 0);
    for (int m = 0; m < t->size / 2; m++) t201_pair(t, v, leaf + m, slot[2 * m], slot[2 * m + 1]);
}
static void t201_push_at(T201Player *p, int state, double at, int repush) { p->push_state = state; p->push_at = at; p->repush = repush; }

/* The status for one player: the shared bracket as a snapshot (v), its own C and D */
static const char *t201_bracket_status(NexServer *s, T201Tourney *t, T201Player *me, const T201View *v, int C, int D, NexOut *out, char *how, size_t hn) {
    int keys = (1 << t->rounds) - 1;
    int test = t->is_auto;   /* (the test knobs A, B, E, DONE, OPEN, ACCOUNT: auto only) */
    size_t at = no_struct_begin(out, 0);
    no_u32(out, test ? (uint32_t)t201_env("SSBU_T201_A", 0) : 0); no_u32(out, test ? (uint32_t)t201_env("SSBU_T201_B", 0) : 0);
    /* E: the final's winner once decided (the game takes the final's winner from here: main+0x239acc0) */
    no_u8(out, (uint32_t)C); no_u8(out, (uint32_t)D);
    no_u32(out, t201_round_of(t, 1) < D ? v->winner[1] : test ? (uint32_t)t201_env("SSBU_T201_E", 0) : 0);
    no_u32(out, (uint32_t)keys);
    for (int k = 1; k <= keys; k++) {
        no_u32(out, (uint32_t)k);
        size_t mi = no_struct_begin(out, 0);
        /* {key, the key of the match its winner goes on to (0: the final), round, stage (0xff: none), u8, List pids,
         * state, u64}. The game's record of a match (main+0x170a1a0, M+0x550, 0x40 each): +0 key, +4 next, +8 round,
         * +9 state = {0,1,2,3,4,5,5}[the u8 after the pids] (values above 6 leave it), +0x10 the stage looked up (0xff: none),
         * +0x18 the u8 after the stage. After a battle the tourney sequence (state 17, main+0x23825a0 -> main+0x239acc0)
         * waits for the player's match to be decided: its record's state 5, and its winner found in the list of the
         * match its second field names. Runs AH and AI sent 5 in the stage byte: the record's state stayed 0, a blank
         * scene for good. */
        int decided = t201_round_of(t, k) < D && v->len[k] == 2 && (k == 1 || v->len[k >> 1] == 2);
        no_u32(out, (uint32_t)k); no_u32(out, (uint32_t)(k >> 1)); no_u8(out, (uint32_t)t201_round_of(t, k));
        no_u8(out, 0xff); no_u8(out, 0);
        no_u32(out, (uint32_t)v->len[k]);
        for (int i = 0; i < v->len[k]; i++) no_u32(out, v->list[k][i]);
        no_u8(out, decided ? (test ? (uint32_t)t201_env("SSBU_T201_DONE", 5) : 5) : (test ? (uint32_t)t201_env("SSBU_T201_OPEN", 0) : 0)); no_u64(out, 0);
        no_struct_end(out, mi);
    }
    /* PlayerInfo: each real player's own account key - the game finds itself by it (0x172bcc0 compares the selected
     * user's u64 at +0x28, its NSA id) - and its own join entry. auto: SSBU_T201_ACCOUNT for the player when set (the
     * probe hook puts the local account's key there, hle_online_elite.c), else its login's; bracket: always the login's
     * (2026-12-15: in a shared bracket that variable holds the host's key, and slot 0 may be another player). A made-up
     * player: its pid, and the first real player's entry. */
    const char *acc = test ? getenv("SSBU_T201_ACCOUNT") : NULL;
    const T201Player *first = t->np ? &t->p[0] : NULL;
    int unknown = 0;
    no_u32(out, (uint32_t)t->size);
    for (int i = 0; i < t->size; i++) {
        uint32_t pid = t->slot[i];
        const T201Player *pl = t201_player(t, pid);
        uint64_t account = pid;
        if (pl && acc && *acc && i == 0) account = strtoull(acc, NULL, 0);
        else if (pl && pl->has_account) account = pl->account;
        else if (pl) unknown++;
        no_u32(out, pid);
        size_t pi = no_struct_begin(out, 0);
        no_u32(out, pid);
        no_u64(out, account);
        no_u32(out, pl && !test ? pl->rating : 1500); no_u16(out, pl && !test ? pl->rd : 350);
        no_u8(out, 0); no_u8(out, 0); no_u8(out, 0);
        const T201Player *e = pl && pl->elen ? pl : first;
        if (e && e->elen) { no_u32(out, 1); no_put(out, e->elem, e->elen); }
        else no_u32(out, 0);
        no_struct_end(out, pi);
    }
    no_struct_end(out, at);
    int mine = 0;   /* (for the log: its match in round D, else its last) */
    for (int k = keys; k >= 1; k--)
        for (int i = 0; i < v->len[k]; i++)
            if (v->list[k][i] == me->pid && (!mine || t201_round_of(t, k) <= D)) mine = k;
    snprintf(how, hn, "a bracket status (tourney %u): C %d, D %d, view %d, the player's match %d (round %d) %u v %u%s", t->tid, C, D,
             (int)(v - t->snap), mine, mine ? t201_round_of(t, mine) : -1, mine ? v->list[mine][0] : 0, mine ? v->list[mine][1] : 0,
             unknown ? ", a real player's account key unknown (no login seen, SSBU_T201_ACCOUNT unset): its pid instead" : "");
    (void)s;
    return how;
}

static void t201_decide(NexServer *s, T201Tourney *t, int key, uint32_t winner, const char *why) {
    T201Match *m = &t->m[key];
    if (m->decided) return;
    m->decided = 1;
    t->live.winner[key] = winner;
    if (t201_player(t, t->live.list[key][0]) || t201_player(t, t->live.list[key][1]))
        nex_log(s, 1, "201 tourney %u: match %d decided (%s): %u v %u, winner %u", t->tid, key, why, t->live.list[key][0], t->live.list[key][1], winner);
}
static int t201_gone_player(const T201Player *p) { return p && (p->left || p->detached); }
/* A round's matches decided at once: made up against made up (the first wins); with forfeits, also a real player's
 * gone one (11, or gone). t201_close_round settles the new round's made-up matches only: a forfeit decided in the
 * same call would close that round too, and a survivor would go from the push (tid, r) to round r+2's without ever
 * being sent (tid, r+1) - a sequence never run (review of step 2, 2026-12-15). nex_t201_tick runs the forfeits once
 * every survivor has had its push (t201_forfeits_due). */
static void t201_settle_some(NexServer *s, T201Tourney *t, int r, int forfeits) {
    int lo = t201_lo(t, r);
    for (int k = lo; k < 2 * lo; k++) {
        if (t->m[k].decided || t->live.len[k] != 2) continue;
        uint32_t a = t->live.list[k][0], b = t->live.list[k][1];
        T201Player *pa = t201_player(t, a), *pb = t201_player(t, b);
        if (!pa && !pb) t201_decide(s, t, k, a, "made up");
        else if (!forfeits) continue;
        else if (t201_gone_player(pa) && t201_gone_player(pb)) {
            const T201Match *m = &t->m[k];
            t201_decide(s, t, k, m->nrep ? m->rep[0].winner : a, "forfeit, both");
        } else if (t201_gone_player(pa)) t201_decide(s, t, k, b, "forfeit");
        else if (t201_gone_player(pb)) t201_decide(s, t, k, a, "forfeit");
    }
}
static void t201_settle(NexServer *s, T201Tourney *t, int r) { t201_settle_some(s, t, r, 1); }
/* The open round's forfeits may be decided: none of its real players still waits for its push (tid, round) */
static int t201_forfeits_due(const T201Tourney *t) {
    for (int i = 0; i < t->np; i++) {
        const T201Player *p = &t->p[i];
        if (p->out || p->left || p->detached || !p->mine || t201_round_of(t, p->mine) != t->round) continue;
        if (p->push_at > 0 || p->lag) return 0;
    }
    return 1;
}
/* Round r closed, every match in it decided: round r+1 filled from the winners, then each real player of round r
 * told, as the two proven sequences (CRITIQUE C, 2026-12-15) - and nothing else:
 *   (i) won, not the final (b46baac4): its next status is the bracket as it stood (D r), and the push (tid, r+1)
 *       goes 1.5 s after that status. The game's tourney manager (main+0x16c3c00, idle) moves on when the round its
 *       status gave (M+0x549) is below the round the last 201000 push gave (stored at the component's +0x13c), and
 *       pushes its poll state then; its post-battle poll (state 11, the status handler main+0x16c5200) takes a status
 *       whose round equals the pushed one as "nothing new". Runs U-AF: the push (1, r+1) 2 s after the result, then
 *       the post-battle status D r+1: equal, the manager idle, the tourney sequence never told, a blank scene for good.
 *       (SSBU_T201_PUSHFIRST=1: the push first, as before.) A round that closes late - a sibling match of real
 *       players still playing - finds the winner has already had that stale status (post_polled): the push then goes
 *       1.5 s after the close, as the game polls no more (review of step 2, 2026-12-15).
 *   (ii) lost, or the final (won or lost) (60cbec7a; b46baac4's final): C 3 and D r+1 at once, the push (tid, r+1)
 *       2 s later, and once more 1.5 s after the status that follows it. */
static void t201_check_round(NexServer *s, T201Tourney *t);
/* (7-player runs, 2026-12-26) A lag winner (no post-battle status before its round closed) is pushed only 1.5 s after
 * its next status, some 12 s after the close; its new opponent, pushed at the close, opened their match's gathering
 * and waited, and twice the late winner's join then never meshed: it joined again, its own station wait ran out, it
 * sent 201/11 - a forfeit for the round's winner. In every match that played, both were pushed together. So the
 * opponent's push waits for the lag winner's (or its 15 s safety net; at once if the lag winner leaves).
 * SSBU_T201_HOLD=0: as before. */
static void t201_release_held(NexServer *s, T201Tourney *t, uint32_t pid, double at) {
    if (!pid) return;   /* (0: not held) */
    for (int i = 0; i < t->np; i++) {
        T201Player *q = &t->p[i];
        if (q->held_for != pid) continue;
        q->held_for = 0;
        if (q->push_at > 0) q->push_at = at;
        nex_log(s, 1, "201 tourney %u: pid %u: its push no longer held for pid %u", t->tid, q->pid, pid);
    }
}
static void t201_hold_opponents(NexServer *s, T201Tourney *t) {
    const char *e = getenv("SSBU_T201_HOLD");
    if (e && !strcmp(e, "0")) return;
    for (int i = 0; i < t->np; i++) {
        T201Player *p = &t->p[i];
        if (!p->lag || p->out || p->left || p->detached || !p->mine) continue;
        for (int j = 0; j < t->np; j++) {
            T201Player *q = &t->p[j];
            if (q == p || q->out || q->left || q->detached || q->lag || q->mine != p->mine || q->push_at <= 0) continue;
            q->held_for = p->pid;
            q->push_at = p->push_at;
            nex_log(s, 1, "201 tourney %u: pid %u: its push held until pid %u's (both into match %d together; SSBU_T201_HOLD=0: not held)",
                    t->tid, q->pid, p->pid, q->mine);
        }
    }
}
static void t201_close_round(NexServer *s, T201Tourney *t, int r) {
    int pushfirst = getenv("SSBU_T201_PUSHFIRST") && !strcmp(getenv("SSBU_T201_PUSHFIRST"), "1");
    unsigned long end_after = t->is_auto ? t201_env("SSBU_T201_END_AFTER", 0) : 0;   /* (a test: over after this many rounds played) */
    if (r + 1 < t->rounds) {
        int lo = t201_lo(t, r + 1);
        for (int k = lo; k < 2 * lo; k++) t201_pair(t, &t->live, k, t->live.winner[2 * k], t->live.winner[2 * k + 1]);
    }
    t->round = r + 1;
    if (r + 1 < t->rounds) t201_settle_some(s, t, r + 1, 0);
    t->snap[r + 1] = t->live;
    int alive = 0;
    for (int i = 0; i < t->np; i++) {
        T201Player *p = &t->p[i];
        if (p->out || !p->mine || t201_round_of(t, p->mine) != r) continue;
        int won = t->live.winner[p->mine] == p->pid, final = p->mine == 1, end = end_after && (unsigned long)r + 1 >= end_after;
        if (!won || final || end || p->left || p->detached) {
            p->out = 1; p->C = 3; p->D = r + 1; p->view = r + 1; p->lag = 0; p->post_polled = 0;
            if (!p->left && !p->detached) t201_push_at(p, r + 1, s->now + 2, 1);
            nex_log(s, 1, "201 tourney %u: round %d %s for pid %u: over; status C 3, D %d, then the push (%u, %d)", t->tid, r,
                    p->left || p->detached ? "forfeited" : !won ? "lost" : final ? "won, the final" : "won (SSBU_T201_END_AFTER: ended here)",
                    p->pid, r + 1, t->tid, r + 1);
        } else {
            int was = p->mine, polled = p->post_polled;
            p->mine >>= 1; p->D = r + 1; p->view = r + 1; p->post_polled = 0;
            if (pushfirst) { p->lag = 0; t201_push_at(p, r + 1, s->now + 2, 1); }
            else if (polled) { p->lag = 0; t201_push_at(p, r + 1, s->now + 1.5, 1); }
            else {
                /* (a safety net: no status in SSBU_T201_LAG_PUSH s - its post-battle poll came before the server knew
                 * the battle was over, so it polls no more - the push anyway, else its opponent waits alone and gets
                 * a CPU in its place: the 7-player run, 2026-12-24, a winner its opponent's report only decided) */
                p->lag = 1; p->lag_view = r; p->lag_D = r;
                t201_push_at(p, r + 1, s->now + (double)t201_env("SSBU_T201_LAG_PUSH", 15), 0);
            }
            nex_log(s, 1, "201 tourney %u: round %d won by pid %u (match %d): round %d, match %d %u v %u; %s", t->tid, r, p->pid, was, r + 1,
                    p->mine, t->live.list[p->mine][0], t->live.list[p->mine][1],
                    pushfirst ? "the push first (SSBU_T201_PUSHFIRST=1)"
                    : polled ? "it had its post-battle status (D r) while the round was open: the push in 1.5 s, not on a poll that won't come"
                    : "its next status gives the bracket as it stood, the push 1.5 s after it");
        }
    }
    if (!pushfirst) t201_hold_opponents(s, t);
    /* Players out in an earlier round who stay to watch: the bracket as it is now, and the push that has their game ask
     * for it. Without it their bracket stayed at the round they lost (two-window run, 2026-12-15: the joiner, out in
     * round 0, saw nothing past round 1). SSBU_T201_WATCH=0: as before. */
    const char *wv = getenv("SSBU_T201_WATCH");
    if (!(wv && !strcmp(wv, "0")))
        for (int i = 0; i < t->np; i++) {
            T201Player *p = &t->p[i];
            if (!p->out || p->left || p->detached || p->D > r) continue;   /* (D > r: out this round, pushed above) */
            p->C = 3; p->D = r + 1; p->view = r + 1; p->lag = 0;
            t201_push_at(p, r + 1, s->now + 2, 1);
            nex_log(s, 1, "201 tourney %u: pid %u, out, watching: status C 3, D %d, then the push (%u, %d)", t->tid, p->pid, r + 1, t->tid, r + 1);
        }
    for (int i = 0; i < t->np; i++) if (!t->p[i].out && !t->p[i].left && !t->p[i].detached) alive++;
    nex_log(s, 1, "201 tourney %u: round %d closed%s", t->tid, r, r + 1 >= t->rounds ? ": the tourney is over" : !alive ? ": no real player left in it, over" : "");
    if (r + 1 >= t->rounds || !alive) { t->phase = T201_OVER; t->over_at = s->now; return; }
    t201_check_round(s, t);
}
static void t201_check_round(NexServer *s, T201Tourney *t) {
    if (t->phase != T201_RUNNING) return;
    int lo = t201_lo(t, t->round);
    for (int k = lo; k < 2 * lo; k++) if (!t->m[k].decided) return;
    t201_close_round(s, t, t->round);
}

/* The bracket's size: SSBU_T201_PLAYERS is the most that can join; at the start (or a status asked while filling) the
 * smallest of 8, 16, 32 that holds the players who joined, so 8 or fewer play the usual 8-slot bracket in a room
 * set up for 16 (2026-12-29). SSBU_T201_FIT=0: always SSBU_T201_PLAYERS. */
static void t201_fit(NexServer *s, T201Tourney *t) {
    const char *e = getenv("SSBU_T201_FIT");
    if (t->is_auto || t->size_fixed || (e && !strcmp(e, "0"))) return;
    int sz = 8;
    while (sz < t->np && sz < t->size) sz *= 2;
    if (sz < t->size) {
        nex_log(s, 1, "201 tourney %u: %d players: a %d-slot bracket (of %d; SSBU_T201_FIT=0: all)", t->tid, t->np, sz, t->size);
        t->size = sz;
        t->rounds = 0;
        while ((1 << t->rounds) < t->size) t->rounds++;
    }
    t->size_fixed = 1;
}
static void t201_start(NexServer *s, T201Tourney *t) {
    t201_fit(s, t);
    t201_seed(t, t->slot);
    for (int i = 0; i < t->size; i++) { T201Player *p = t201_player(t, t->slot[i]); if (p) p->slot = i; }
    t201_round0(t, &t->live, t->slot);
    memset(t->m, 0, sizeof t->m);
    t->phase = T201_RUNNING; t->round = 0;
    int leaf = t201_lo(t, 0);
    double wait = t->is_auto ? (double)t201_env("SSBU_T201_START_SECONDS", 3) : 1;   /* (auto: the waiting room's time before the bracket: was 5) */
    for (int i = 0; i < t->np; i++) {
        T201Player *p = &t->p[i];
        p->mine = leaf + p->slot / 2; p->C = 0; p->D = 0; p->view = 0; p->out = 0; p->lag = 0; p->post_polled = 0; p->held_for = 0;
        t201_push_at(p, 0, s->now + wait, 0);
    }
    t201_settle(s, t, 0);
    t->snap[0] = t->live;
    if (t->is_auto)
        nex_log(s, 1, "201 bracket: %d players, %d rounds; the player in match %d; (1, 0) in %.0f s", t->size, t->rounds, t->np ? t->p[0].mine : 0, wait);
    else {
        char line[512];
        size_t n = 0;
        line[0] = 0;
        for (int k = leaf; k < 2 * leaf && n < sizeof line - 64; k++)   /* (the round-0 matches with a real player) */
            if (t201_player(t, t->live.list[k][0]) || t201_player(t, t->live.list[k][1]))
                n += (size_t)snprintf(line + n, sizeof line - n, "%s match %d = %u v %u", n ? ";" : "", k, t->live.list[k][0], t->live.list[k][1]);
        nex_log(s, 1, "201 tourney %u: started, %d slots, %d real (seed %s):%s; the rest made up; (%u, 0) in 1 s", t->tid, t->size, t->np,
                getenv("SSBU_T201_SEED") && *getenv("SSBU_T201_SEED") ? getenv("SSBU_T201_SEED") : "order", line, t->tid);
    }
    for (int i = 0; i < t->np; i++)
        if (!t->p[i].has_account && !t->is_auto)
            nex_log(s, 1, "201 tourney %u: pid %u has no login account recorded: its PlayerInfo carries its pid, so the game will not find itself", t->tid, t->p[i].pid);
    t201_check_round(s, t);
}

static void t201_free_tourney(struct T201 *g, T201Tourney *t) {
    for (T201Tourney **pp = &g->list; *pp; pp = &(*pp)->next)
        if (*pp == t) { *pp = t->next; break; }
    free(t->part);
    free(t);
}
static void t201_drop_filling(NexServer *s, T201Tourney *t, int i, const char *why) {
    nex_log(s, 1, "201 tourney %u: pid %u out of the waiting room (%s)", t->tid, t->p[i].pid, why);
    memmove(&t->p[i], &t->p[i + 1], (size_t)(t->np - i - 1) * sizeof t->p[0]);
    t->np--;
}
/* p leaves its running tourney (11, gone past the grace time, or joined again): its undecided match goes to the other */
static void t201_forfeit(NexServer *s, T201Tourney *t, T201Player *p, const char *why) {
    if (p->left) return;
    p->left = 1;
    p->push_at = 0; p->repush = 0;
    t201_release_held(s, t, p->pid, s->now);
    if (t->phase != T201_RUNNING || p->out) { nex_log(s, 1, "201 tourney %u: pid %u left (%s)", t->tid, p->pid, why); return; }
    nex_log(s, 1, "201 tourney %u: pid %u left (%s) while in match %d: a forfeit%s", t->tid, p->pid, why, p->mine,
            t201_forfeits_due(t) ? "" : " once the round's survivors have had their push");
    if (!t201_forfeits_due(t)) return;   /* (nex_t201_tick decides it: see t201_settle_some) */
    t201_settle(s, t, t->round);
    t201_check_round(s, t);
}
static void t201_detach(NexServer *s, uint64_t pid) {   /* (joining again: out of every tourney it was in) */
    struct T201 *g = t201_of(s);
    for (T201Tourney *t = g->list, *nx; t; t = nx) {
        nx = t->next;
        for (int i = 0; i < t->np; i++) {
            if (t->p[i].pid != (uint32_t)pid || t->p[i].detached) continue;
            if (t->is_auto) { t201_free_tourney(g, t); break; }   /* (its own: started again, as ever) */
            if (t->phase == T201_FILLING) { t201_drop_filling(s, t, i, "joined again"); break; }
            t201_forfeit(s, t, &t->p[i], "joined again: a game can't be brought back mid-tourney");
            t->p[i].detached = 1;
            break;
        }
    }
}

/* 201/9: join. {u64 event, u32 rating (1500), u16 deviation (350), List<entry> (the local players: 1)}, the entry a
 * structure at 23 {u8 fighter, u8 colour, u8, String name, 6 bytes} (run b46baac4 :1882) */
static uint32_t t201_join(NexServer *s, NexConn *c, const uint8_t *b, size_t n, int is_auto, char *how, size_t hn) {
    struct T201 *g = t201_of(s);
    uint64_t event = 0;
    if (n >= 13) for (int i = 7; i >= 0; i--) event = event << 8 | b[5 + i];
    memset(&g->me, 0, sizeof g->me);
    g->me.pid = c->pid; g->me.event = event; g->me.state = 0xff;
    if (n >= 28) {
        size_t len = 5 + ((size_t)b[24] | (size_t)b[25] << 8 | (size_t)b[26] << 16 | (size_t)b[27] << 24);
        if (23 + len <= n && len <= sizeof g->me.elem) { memcpy(g->me.elem, b + 23, len); g->me.elen = len; }
    }
    if (!t201_bracket_ok(s, 1)) {
        t201_detach(s, c->pid);
        t201_probe_start(s, c->pid, event);
        snprintf(how, hn, "u32 (SSBU_T201_JOIN, else 1): the probe");
        return (uint32_t)t201_env("SSBU_T201_JOIN", 1);
    }
    memset(&g->probe, 0, sizeof g->probe);   /* (SSBU_T201_NOTIFY not used: the bracket pushes) */
    const char *part = c->has_part ? c->part : NULL;
    T201Tourney *t = NULL;
    T201Player *p = is_auto ? NULL : t201_find(s, c->pid, &t);
    if (p && t->phase == T201_FILLING) {
        nex_log(s, 1, "201 tourney %u: pid %u joined again while filling: its entry updated", t->tid, p->pid);
    } else {
        t201_detach(s, c->pid);
        t = NULL;
        if (!is_auto)
            for (T201Tourney *x = g->list; x; x = x->next)
                if (!x->is_auto && x->phase == T201_FILLING && x->event == event && x->np < x->size &&
                    ((!x->part && !part) || (x->part && part && !strcmp(x->part, part)))) { t = x; break; }
        if (!t) {
            t = calloc(1, sizeof *t);
            if (!t) abort();
            t->is_auto = is_auto;
            t->tid = is_auto ? 1 : g->next_tid++;
            t->serial = g->next_serial++;
            t->event = event;
            t->part = part ? nex_strdup(part) : NULL;
            t->size = (int)t201_env("SSBU_T201_PLAYERS", 8);
            while ((1 << t->rounds) < t->size) t->rounds++;
            t->phase = T201_FILLING;
            double fill = t201_envf("SSBU_T201_FILL_SECONDS", 30);
            t->fill_at = !is_auto && fill > 0 ? s->now + fill : 0;
            T201Tourney **pp = &g->list;   /* (in creation order) */
            while (*pp) pp = &(*pp)->next;
            *pp = t;
            if (!is_auto) nex_log(s, 1, "201 tourney %u: opened for event %llu, %d slots; %s", t->tid, (unsigned long long)event, t->size,
                                  fill > 0 ? "made-up players fill the empty slots SSBU_T201_FILL_SECONDS after this first join" : "it starts once full (SSBU_T201_FILL_SECONDS=0)");
        }
        p = &t->p[t->np++];
        memset(p, 0, sizeof *p);
        p->pid = (uint32_t)c->pid;
    }
    p->account = nex_account_of(s, c->pid, &p->has_account);
    p->rating = n >= 17 ? le32(b + 13) : 1500;
    p->rd = n >= 19 ? (uint16_t)(b[17] | b[18] << 8) : 350;
    memcpy(p->elem, g->me.elem, g->me.elen); p->elen = g->me.elen;
    p->gone_at = 0;
    if (!is_auto)
        nex_log(s, 1, "201 tourney %u: join pid %u (%d of %d)%s", t->tid, p->pid, t->np, t->size, p->has_account ? "" : ", no login account recorded");
    if (t->np >= t->size || is_auto) t201_start(s, t);
    if (is_auto) {
        snprintf(how, hn, "u32 (SSBU_T201_JOIN, else 1)");
        return (uint32_t)t201_env("SSBU_T201_JOIN", 1);
    }
    snprintf(how, hn, "u32 %u: the tourney's id", t->tid);
    return t->tid;
}

/* 201/14: {u32 tid, u32 match key, u32 the winner's pid, u64} (run V sent 1, 4, the player's pid) */
static void t201_result(NexServer *s, NexConn *c, const uint8_t *b, size_t n) {
    T201Tourney *t;
    T201Player *p = n >= 25 ? t201_find(s, c->pid, &t) : NULL;
    if (!p || t->phase != T201_RUNNING || p->out) return;
    uint32_t tid = le32(b + 5), key = le32(b + 9), win = le32(b + 13);
    if ((int)key != p->mine) { nex_log(s, 1, "201 bracket: a result for match %u (tourney %u), not the player's (%d): ignored", key, tid, p->mine); return; }
    if (tid != t->tid) nex_log(s, 1, "201 tourney %u: pid %u reports for tourney %u: taken as its own", t->tid, p->pid, tid);
    T201Match *m = &t->m[key];
    if (m->decided) { nex_log(s, 1, "201 tourney %u: pid %u reports match %u (winner %u), already decided (%u)", t->tid, p->pid, key, win, t->live.winner[key]); return; }
    uint32_t other = t->live.list[key][0] == p->pid ? t->live.list[key][1] : t->live.list[key][0];
    int won = win == p->pid;
    T201Player *op = t201_player(t, other);
    if (!op) {   /* (against a made-up player: its own report decides) */
        const char *force = getenv("SSBU_T201_RESULT");
        if (force && !strcmp(force, "win")) won = 1;
        else if (force && !strcmp(force, "lose")) won = 0;
        t201_decide(s, t, (int)key, won ? p->pid : other, force && *force ? "report, SSBU_T201_RESULT" : "report");
        t201_check_round(s, t);
        return;
    }
    /* (between two real players: both must agree; each sees the winner as itself or the other) */
    uint32_t says = won ? p->pid : other;
    int i = 0;
    while (i < m->nrep && m->rep[i].pid != p->pid) i++;
    if (i == m->nrep) { if (m->nrep == 2) return; m->nrep++; }
    m->rep[i].pid = p->pid; m->rep[i].winner = says;
    if (m->nrep == 1) {
        m->first_at = s->now;
        nex_log(s, 1, "201 tourney %u: match %u: pid %u reports winner %u; waiting for pid %u's report (SSBU_T201_REPORT_WAIT)", t->tid, key, p->pid, says, other);
        return;
    }
    if (m->rep[0].winner == m->rep[1].winner) t201_decide(s, t, (int)key, says, "both reports agree");
    else {
        const char *pol = getenv("SSBU_T201_DISPUTE");
        int present = !pol || !*pol || !strcmp(pol, "present");
        uint32_t w = m->rep[0].winner;
        const char *by = "the first report";
        if (present && m->npresent == 1) { w = m->present[0]; by = "the only one present (201/13)"; }
        /* (each naming itself: the two games played alone - their stations never connected; run 60cbec7a's game
         * that played alone reported itself the winner) */
        nex_log(s, 1, "201 DISPUTE: tourney %u match %u: pid %u says %u, pid %u says %u%s -> %u (%s)", t->tid, key, m->rep[0].pid, m->rep[0].winner,
                m->rep[1].pid, m->rep[1].winner, m->rep[0].winner == m->rep[0].pid && m->rep[1].winner == m->rep[1].pid ? " (each itself: they played alone)" : "", w, by);
        t201_decide(s, t, (int)key, w, "dispute");
    }
    t201_check_round(s, t);
}
/* 201/13: {u32 tid, u32 match key}: the match started for this player (sent once its gathering is up) */
static void t201_present(NexServer *s, NexConn *c, const uint8_t *b, size_t n) {
    T201Tourney *t;
    T201Player *p = n >= 13 ? t201_find(s, c->pid, &t) : NULL;
    if (!p || t->phase != T201_RUNNING || p->out) return;
    uint32_t key = le32(b + 9);
    if ((int)key != p->mine) { nex_log(s, 1, "201 tourney %u: pid %u starts match %u, not its own (%d)", t->tid, p->pid, key, p->mine); return; }
    T201Match *m = &t->m[key];
    for (int i = 0; i < m->npresent; i++) if (m->present[i] == p->pid) return;
    if (m->npresent < 2) m->present[m->npresent++] = p->pid;
    if (!t->is_auto) nex_log(s, 1, "201 tourney %u: pid %u present for match %u", t->tid, p->pid, key);
}
/* 201/11: {u32 tid}: leaving. The game sends it after its tourney is over (C 3: b46baac4 :5927, 60cbec7a :3326) -
 * then nothing; while still in it, a forfeit. */
static void t201_leave(NexServer *s, NexConn *c) {
    T201Tourney *t;
    T201Player *p = t201_find(s, c->pid, &t);
    if (!p) return;
    if (t->phase == T201_FILLING) {
        for (int i = 0; i < t->np; i++) if (&t->p[i] == p) { t201_drop_filling(s, t, i, "201/11"); break; }
        return;
    }
    if (p->out || t->phase == T201_OVER) { p->left = 1; return; }
    t201_forfeit(s, t, p, "201/11");
}

void nex_t201_gone(NexServer *s, NexConn *c) {
    T201Tourney *t;
    T201Player *p = t201_find(s, c->pid, &t);
    if (!p || p->left || (p->out && t->phase != T201_FILLING)) return;
    p->gone_at = s->now;
    nex_log(s, 1, "201 tourney %u: pid %u's connection closed: it forfeits in %.0f s unless it logs in again (SSBU_T201_GRACE)",
            t->tid, p->pid, t201_envf("SSBU_T201_GRACE", 30));
}
void nex_t201_back(NexServer *s, uint64_t pid) {
    T201Tourney *t;
    T201Player *p = t201_find(s, pid, &t);
    if (!p || !p->gone_at || p->left) return;
    p->gone_at = 0;
    nex_log(s, 1, "201 tourney %u: pid %u logged in again within the grace time", t->tid, p->pid);
}
int nex_t201_tag(NexServer *s, uint64_t pid, uint32_t game_mode, uint64_t *tag, uint32_t *tid, uint32_t *key) {
    T201Tourney *t;
    T201Player *p = t201_find(s, pid, &t);
    /* (tagged while its round is open, even once its match is decided - an opponent's forfeit before its 109/40 or a
     * retry: untagged, the game_mode-12 search would fall to Quickplay's and pair two such players of different
     * matches in one gathering; review of step 2, 2026-12-15) */
    if (!p || t->phase != T201_RUNNING || p->out || p->left || !p->mine || t201_round_of(t, p->mine) != t->round) return 0;
    if (game_mode != 12)   /* (every tourney 109/40 logged so far: game_mode 12; routed by the bracket anyway) */
        nex_log(s, 1, "201 tourney %u: pid %u searches with game mode %u, not 12: taken as its match all the same", t->tid, p->pid, game_mode);
    *tag = (uint64_t)t->serial << 32 | (uint32_t)p->mine;
    if (tid) *tid = t->tid;
    if (key) *key = (uint32_t)p->mine;
    return 1;
}
/* (tourney v16, the ready list) "Everyone" is the relay room's members (nex_t201_room, each second from hle_online.c),
 * less those still playing in a running tourney (not out, left or gone: a knocked-out player watching is expected for
 * the next one). flags[i]: 1 joined the main waiting room (the one with the most players; its secure connection's
 * address is that member's), 3 joined another one (another event or lobby part: not counted as joined, the box says so),
 * 2 still playing. Returns the members expected (not 2); *joined: of those, how many joined the main waiting room. */
#define T201_ROOM_STALE 5.0
static int t201_room_view(NexServer *s, uint8_t *flags, int *joined) {
    struct T201 *g = t201_of(s);
    int expected = 0, in = 0;
    if (s->now - g->room_at > T201_ROOM_STALE) { if (joined) *joined = 0; return 0; }
    const T201Tourney *main = NULL;
    for (T201Tourney *t = g->list; t; t = t->next)
        if (!t->is_auto && t->phase == T201_FILLING && (!main || t->np > main->np)) main = t;
    for (int i = 0; i < g->nroom; i++) {
        uint8_t f = 0;
        for (T201Tourney *t = g->list; t; t = t->next) {
            if (t->is_auto || (t->phase != T201_FILLING && t->phase != T201_RUNNING)) continue;
            for (int k = 0; k < t->np; k++) {
                const T201Player *p = &t->p[k];
                if (t->phase == T201_RUNNING && (p->left || p->detached || p->out || p->gone_at > 0)) continue;
                NexConn *c = nex_by_pid(s, p->pid);
                if (!c || c->ip != g->room[i]) continue;
                f |= t->phase == T201_RUNNING ? 2 : t == main ? 1 : 4;
            }
        }
        f = f & 2 ? 2 : f & 1 ? 1 : f & 4 ? 3 : 0;
        if (flags) flags[i] = f;
        if (f != 2) { expected++; if (f == 1) in++; }
    }
    if (joined) *joined = in;
    return expected;
}
void nex_t201_room(NexServer *s, const uint32_t *ips, int n) {
    struct T201 *g = t201_of(s);
    if (n < 0) n = 0;
    if (n > 64) n = 64;
    memcpy(g->room, ips, sizeof ips[0] * (size_t)n);
    g->nroom = n;
    g->room_at = s->now;
}
void nex_t201_start_now(NexServer *s, int min) { t201_of(s)->start_now = min < 1 ? 1 : min; }
int nex_t201_wait(NexServer *s, const uint32_t *ips, int n, uint8_t *flags, int *expected, int *joined, double *fallback_in) {
    struct T201 *g = s->t201;
    if (!g) return 0;
    int filling = 0;
    double at = 0;
    for (T201Tourney *t = g->list; t; t = t->next)
        if (!t->is_auto && t->phase == T201_FILLING && t->np > 0) { filling += t->np; if (t->fill_at > 0 && (at <= 0 || t->fill_at < at)) at = t->fill_at; }
    if (!filling) return 0;
    if (n != g->nroom || memcmp(ips, g->room, sizeof ips[0] * (size_t)n)) nex_t201_room(s, ips, n);
    int j = 0, e = t201_room_view(s, flags, &j);
    if (expected) *expected = e;
    if (joined) *joined = j;
    if (fallback_in) *fallback_in = at > 0 ? at - s->now : -1;
    return filling;
}
void nex_t201_tick(NexServer *s) {
    struct T201 *g = s->t201;
    if (!g) return;
    {   /* (v16) everyone in the room joined (2 or more), or the organizer's start key: every waiting room starts now */
        int joined = 0, expected = t201_room_view(s, NULL, &joined);
        int all = expected >= 2 && joined >= expected, key = g->start_now, any = 0;   /* (all: only the main room has anyone) */
        g->start_now = 0;
        if (all || key) {
            for (T201Tourney *t = g->list, *nx; t; t = nx) {
                nx = t->next;
                if (t->is_auto || t->phase != T201_FILLING) continue;
                if (t->np < (key ? key : 2) || t->np < 1) {
                    if (key) nex_log(s, 1, "201 tourney %u: the start key: %d player%s in its waiting room, not started (%d or more)", t->tid, t->np, t->np == 1 ? "" : "s", key);
                    continue;
                }
                nex_log(s, 1, "201 tourney %u: %s: started with %d player%s", t->tid,
                        key ? "the organizer's start key" : "everyone in the room joined", t->np, t->np == 1 ? "" : "s");
                t201_start(s, t);
                any = 1;
            }
            if (key && !any) nex_log(s, 1, "201: the start key: no waiting room to start");
        }
    }
    double wait = t201_envf("SSBU_T201_REPORT_WAIT", 12), grace = t201_envf("SSBU_T201_GRACE", 30);
    for (T201Tourney *t = g->list, *nx; t; t = nx) {
        nx = t->next;
        if (t->phase == T201_FILLING) {
            for (int i = 0; i < t->np;)
                if (t->p[i].gone_at > 0 && s->now - t->p[i].gone_at >= grace) t201_drop_filling(s, t, i, "its connection closed");
                else i++;
            if (!t->np) { nex_log(s, 1, "201 tourney %u: nobody left in the waiting room: closed", t->tid); t201_free_tourney(g, t); continue; }
            if (t->fill_at > 0 && s->now >= t->fill_at) t201_start(s, t);
        }
        if (t->phase == T201_RUNNING) {
            for (int i = 0; i < t->np; i++) {
                T201Player *p = &t->p[i];
                if (p->gone_at > 0 && !p->left && s->now - p->gone_at >= grace) t201_forfeit(s, t, p, "its connection closed, the grace time passed");
            }
            if (t->phase == T201_RUNNING && t201_forfeits_due(t)) {   /* (deferred by t201_close_round or t201_forfeit) */
                t201_settle(s, t, t->round);
                t201_check_round(s, t);
            }
            int lo = t201_lo(t, t->round);
            for (int k = lo; t->phase == T201_RUNNING && k < 2 * lo; k++) {
                T201Match *m = &t->m[k];
                if (m->decided || m->nrep != 1 || s->now - m->first_at < wait) continue;
                const char *pol = getenv("SSBU_T201_DISPUTE");
                int present = !pol || !*pol || !strcmp(pol, "present");
                uint32_t w = m->rep[0].winner;
                if (present && m->npresent == 1) w = m->present[0];
                nex_log(s, 1, "201 tourney %u: match %d: only pid %u reported (winner %u) in %.0f s (SSBU_T201_REPORT_WAIT)", t->tid, k, m->rep[0].pid, m->rep[0].winner, wait);
                t201_decide(s, t, k, w, present && m->npresent == 1 ? "wait, the only one present" : "wait, the one report");
                t201_check_round(s, t);
            }
        }
        int pending = 0, here = 0;
        for (int i = 0; i < t->np; i++) {
            T201Player *p = &t->p[i];
            if (p->push_at > 0 && s->now >= p->push_at) {
                p->push_at = 0; p->held_for = 0;
                if (p->lag) {
                    p->lag = 0;
                    nex_log(s, 1, "201 tourney %u: pid %u: no status since its round closed: pushed anyway (SSBU_T201_LAG_PUSH)", t->tid, p->pid);
                }
                if (!p->left && !p->detached) {
                    uint64_t pid = p->pid;
                    nex_notify(s, &pid, 1, 201000, pid, t->tid, (uint64_t)p->push_state, "", 0);
                    if (pid == g->me.pid) t201_pushed(&g->me, 201000, t->tid, (uint64_t)p->push_state);
                    if (t->is_auto) nex_log(s, 1, "201 bracket: notification 201000 (%u, %d) sent", t->tid, p->push_state);
                    else nex_log(s, 1, "201 tourney %u: push (%u, %d) to pid %u", t->tid, t->tid, p->push_state, p->pid);
                }
            }
            if (p->push_at > 0 || p->repush || p->lag) pending++;
            if (!p->left && !p->detached) here++;
        }
        /* (an over tourney is kept while its players may still ask for its status: until all left, or 10 min) */
        if (t->phase == T201_OVER && !pending && (!here || s->now - t->over_at >= 600) && !t->is_auto) {
            nex_log(s, 1, "201 tourney %u: over, closed", t->tid);
            t201_free_tourney(g, t);
        }
    }
}

/* SSBU_T201_NOTIFY: notifications sent to the player once joined, one every SSBU_T201_NOTIFY_GAP seconds (default 5),
 * the first 5 s after joining. A comma-separated list (at most 64) of TYPE[-TYPE2][:P1[:P2[:P3]]]: notification
 * {source: the player, TYPE, param1 P1 (default: the event), param2 P2 (default 1), text "", param3 P3 (default 0)};
 * e.g. "201000:7:0,201000:7:1" ("201000::0": param1 the event). (The game's listener takes types 201000-201999: param1 a match id, param2 a state
 * byte, the first one taken only with param2 0.) A probe, for one player. */
static int t201_parse_notify(T201Probe *pr, const char *v, uint64_t event) {
    int n = 0;
    while (v && *v && n < 64) {
        char *e;
        unsigned long a = strtoul(v, &e, 10), b = a;
        if (e == v) break;
        if (*e == '-') { const char *f = e + 1; b = strtoul(f, &e, 10); if (e == f) b = a; }
        uint64_t p[3] = {event, 1, 0};
        for (int i = 0; i < 3 && *e == ':'; i++) {
            const char *f = e + 1;
            unsigned long long x = strtoull(f, &e, 0);
            if (e != f) p[i] = x;   /* (an empty field keeps its default: "201000::0") */
        }
        for (unsigned long t = a; t <= b && n < 64; t++) {
            pr->item[n].type = (uint32_t)t;
            pr->item[n].p1 = p[0]; pr->item[n].p2 = p[1]; pr->item[n].p3 = p[2];
            n++;
        }
        if (*e != ',') break;
        v = e + 1;
    }
    return n;
}
static void t201_probe_start(NexServer *s, uint64_t pid, uint64_t event) {
    T201Probe *pr = &t201_of(s)->probe;
    memset(pr, 0, sizeof *pr);
    pr->n = t201_parse_notify(pr, getenv("SSBU_T201_NOTIFY"), event);
    if (!pr->n) return;
    pr->pid = pid; pr->event = event; pr->on = 1; pr->next = s->now + 5;
    nex_log(s, 1, "201 probe: %d notification(s) from type %u to send pid %llu, event %llu", pr->n, pr->item[0].type,
            (unsigned long long)pid, (unsigned long long)event);
}
static void t201_probe_tick(NexServer *s) {
    if (!s->t201) return;
    T201Probe *pr = &s->t201->probe;
    if (!pr->on || s->now < pr->next) return;
    if (pr->at >= pr->n) { pr->on = 0; nex_log(s, 1, "201 probe: all sent"); return; }
    const char *g = getenv("SSBU_T201_NOTIFY_GAP");
    double gap = g && *g ? atof(g) : 5;
    if (!(gap > 0)) gap = 5;
    const T201Push *it = &pr->item[pr->at++];
    nex_notify(s, &pr->pid, 1, it->type, pr->pid, it->p1, it->p2, "", it->p3);
    t201_pushed(&s->t201->me, it->type, it->p1, it->p2);
    nex_log(s, 1, "201 probe: notification %u (param1 %llu, param2 %llu, param3 %llu) sent (%d of %d; next in %.0f s)", it->type,
            (unsigned long long)it->p1, (unsigned long long)it->p2, (unsigned long long)it->p3, pr->at, pr->n, gap);
    pr->next = s->now + gap;
}
static void t201_free(NexServer *s) {
    if (!s->t201) return;
    while (s->t201->list) t201_free_tourney(s->t201, s->t201->list);
    free(s->t201);
    s->t201 = NULL;
}
static int hex_nibble(char ch) {
    return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
}
static uint32_t t201_answer(NexServer *s, NexConn *c, NexIn *in, NexOut *out, unsigned method) {
    char name[24], hex[2 * 256 + 3];
    size_t n = in->end > in->p ? in->end - in->p : 0, shown = n < 256 ? n : 256;
    for (size_t i = 0; i < shown; i++) snprintf(hex + 2 * i, 3, "%02x", in->d[in->p + i]);
    hex[2 * shown] = 0;
    if (n > shown) strcat(hex, "..");   /* (SSBU_NEX_LOG_FULL=1: the whole body, server_message) */
    in->p = in->end;
    snprintf(name, sizeof name, "SSBU_T201_%u", method);
    const char *body = getenv(name);
    if (body && *body) {
        size_t k = 0;
        for (const char *h = body; *h;) {   /* (two hex digits a byte; spaces and colons between bytes skipped) */
            if (*h == ' ' || *h == ':') { h++; continue; }
            int hi = hex_nibble(h[0]), lo = hi < 0 ? -1 : hex_nibble(h[1]);
            if (hi < 0 || lo < 0) { nex_log(s, 1, "%s: not hex at character %zu: the bytes before it sent", name, (size_t)(h - body)); break; }
            no_u8(out, (uint32_t)(hi << 4 | lo));
            k++;
            h += 2;
        }
        nex_log(s, 1, "201/%u from pid %llu (%zu B): %s -> %zu byte(s) from %s", method, (unsigned long long)c->pid, n, n ? hex : "(nothing)", k, name);
        return 0;
    }
    const char *mode = getenv("SSBU_T201");
    int is_auto = !strcmp(mode, "auto"), is_bracket = !strcmp(mode, "bracket");
    if (is_auto || is_bracket) {
        /* The forms the game's TournamentProtocolClient reads (tools/dev/rmc_find.py on 13.0.5): methods 9, 10, 11, 13 and
         * 14 answer a u32; 12 a structure: the status; the others are read as nothing at all. */
        const uint8_t *b = in->d + in->end - n;
        char howbuf[400];
        const char *how = "nothing";
        if (method == 9) {
            /* (what joining answers: an entry id - the tourney's; 0 is taken as "the tourney has ended") */
            no_u32(out, t201_join(s, c, b, n, is_auto, howbuf, sizeof howbuf));
            how = howbuf;
        } else if (method == 10 || method == 11 || method == 13 || method == 14) {
            if (method == 14) t201_result(s, c, b, n);
            else if (method == 13) t201_present(s, c, b, n);
            else if (method == 11) t201_leave(s, c);
            no_u32(out, 1);   /* (the game's callbacks take 0 from 13 and 14 as an error) */
            how = "u32 1";
        } else if (method == 12) {
            T201Tourney *t;
            T201Player *p = t201_find(s, c->pid, &t);
            if (!p) how = t201_status(&t201_of(s)->me, out, howbuf, sizeof howbuf);
            else if (t->phase == T201_FILLING) {
                /* (the game polls only after the push (tid, 0): b46baac4 :1882 -> :2085. Asked before, the bracket it
                 * would start with now - the same seeding - rather than none: a status with no round-0 match throws) */
                T201View v;
                uint32_t keep[T201_MAX];
                memcpy(keep, t->slot, sizeof keep);
                t201_fit(s, t);   /* (the game sizes its bracket from this status: the size stays from here) */
                t201_seed(t, t->slot);
                t201_round0(t, &v, t->slot);
                t->snap[0] = v;
                t201_bracket_status(s, t, p, &t->snap[0], 0, 0, out, howbuf, sizeof howbuf);
                memcpy(t->slot, keep, sizeof keep);
                nex_log(s, 1, "201 tourney %u: STATUS ASKED WHILE FILLING (%d of %d) by pid %u: the roster padded with made-up players", t->tid, t->np, t->size, p->pid);
                how = howbuf;
            } else if (p->lag) {   /* (the first status after its round closed, won: the bracket as it stood, then the push) */
                how = t201_bracket_status(s, t, p, &t->snap[p->lag_view], p->C, p->lag_D, out, howbuf, sizeof howbuf);
                p->lag = 0;
                t201_push_at(p, p->D, s->now + 1.5, 0);
                t201_release_held(s, t, p->pid, s->now + 1.5);
                strncat(howbuf, " (as it stood: the push follows in 1.5 s)", sizeof howbuf - strlen(howbuf) - 1);
            } else {
                how = t201_bracket_status(s, t, p, &t->snap[p->view], p->C, p->D, out, howbuf, sizeof howbuf);
                if (p->held_for) strncat(howbuf, " (WHILE ITS PUSH IS HELD: a poll the game was not expected to make)", sizeof howbuf - strlen(howbuf) - 1);
                /* (its match decided, or its own report in, and the round still open: this was its post-battle poll,
                 * the stale D r view of (i); the game won't poll again, so the close pushes at once) */
                const T201Match *m = p->mine ? &t->m[p->mine] : NULL;
                int reported = 0;
                for (int i = 0; m && i < m->nrep; i++) if (m->rep[i].pid == p->pid) reported = 1;
                if (!p->out && !p->left && !p->detached && m && (m->decided || reported || m->nrep)) p->post_polled = 1;
            }
            if (p && t->phase != T201_FILLING && p->repush && p->push_at <= 0 && !p->left) {
                /* (after a result: the round's push again, 1.5 s after the status that follows it - if the game took
                 * the first one before its post-battle poll it is a no-op; if it missed it, this clears its wait) */
                t201_push_at(p, p->D, s->now + 1.5, 0);
            }
        }
        nex_log(s, 1, "201/%u from pid %llu (%zu B): %s -> %s (SSBU_T201=%s)", method, (unsigned long long)c->pid, n, n ? hex : "(nothing)", how, mode);
        return 0;
    }
    long zeros = strtol(mode, NULL, 10);
    if (zeros < 0 || zeros > 4096) zeros = 0;
    for (long i = 0; i < zeros; i++) no_u8(out, 0);
    nex_log(s, 1, "201/%u from pid %llu (%zu B): %s -> %ld zero byte(s) (SSBU_T201)", method, (unsigned long long)c->pid, n, n ? hex : "(nothing)", zeros);
    return 0;
}
#define T201(m) static uint32_t t201_##m(NexServer *s, NexConn *c, NexIn *in, NexOut *out) { return t201_answer(s, c, in, out, m); }
T201(1) T201(2) T201(3) T201(4) T201(5) T201(6) T201(7) T201(8) T201(9) T201(10)
T201(11) T201(12) T201(13) T201(14) T201(15) T201(16) T201(17) T201(18) T201(19) T201(20)
#undef T201
static NexHandler t201_handler(uint32_t method) {
    static const NexHandler fns[] = {NULL, t201_1, t201_2, t201_3, t201_4, t201_5, t201_6, t201_7, t201_8, t201_9, t201_10,
                                     t201_11, t201_12, t201_13, t201_14, t201_15, t201_16, t201_17, t201_18, t201_19, t201_20};
    const char *on = getenv("SSBU_T201");
    if (!on || !*on || method >= sizeof fns / sizeof *fns) return NULL;
    return fns[method];
}

static NexHandler core_handler(uint32_t protocol, uint32_t method) {
    static const uint8_t ds_no_reply[] = {3, 6, 11, 18, 22, 26, 31, 32, 37, 38, 41, 51, 56, 57, 58, 74, 76, 78, 79, 83, 86, 89, 91, 92, 94, 96, 97};
    switch (protocol) {
    case 10:
        if (method == 6) return tg_validate_with_param;
        if (method == 3) return tg_request_ticket;
        return NULL;
    case 11:
        switch (method) {
        case 1: return sc_register;
        case 4: return sc_register_ex;
        case 3: return sc_request_urls;
        case 6: return sc_update_urls;
        case 7: return sc_replace_url;
        case 8: return empty_reply;
        }
        return NULL;
    case 110:
        switch (method) {
        case 7: return ut_integer_settings;
        case 9: return ut_9;
        case 10: return ut_10;
        case 11: return ut_game_events;
        }
        return NULL;
    case 115:
        if (method == 8) return ds_get_meta;
        if (method == 60 || method == 61) return u32_zero;
        if (method == 84) return ds_84;
        if (method == 82) return ds_post_power;
        if (method == 21) return ds_post_meta_binary;
        if (method == 24 && getenv("SSBU_DS24") && !strcmp(getenv("SSBU_DS24"), "1")) return ds_prepare_post;
        if (method == 95) return ds_95;
        for (size_t i = 0; i < sizeof ds_no_reply; i++) if (method == ds_no_reply[i]) return read_all_reply;
        return NULL;
    case 124:
        return method == 1 ? read_all_reply : NULL;
    case 201:
        return t201_handler(method);
    }
    return NULL;
}

/* ==== the server ================================================================================= */
NexServer *nex_server_new(const NexIo *io, NexStore store, int verbose) {
    NexServer *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->io = *io;
    s->store = store;
    s->idle_timeout = IDLE_TIMEOUT;
    s->verbose = verbose;
    s->call_id = 1;
    s->next_round = (uint64_t)time(NULL) << 16;
    /* (drawn in tools/nex's order: the ticket key, then the four PRUDP servers' signature keys) */
    uint8_t unused[16];
    nex_random(s, s->server_key, 16);
    nex_random(s, unused, 16);   /* (UDP authentication) */
    nex_random(s, unused, 16);   /* (UDP secure) */
    nex_random(s, s->sig_key[0], 16);
    nex_random(s, s->sig_key[1], 16);
    return s;
}
void nex_server_free(NexServer *s) {
    if (!s) return;
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < s->nconns[k]; i++) conn_free(s->conns[k][i]);
        free(s->conns[k]);
    }
    end_call(s);
    free(s->dead);
    for (int i = 0; i < s->nstreams; i++) { no_free(&s->streams[i].in); no_free(&s->streams[i].lite); }
    free(s->streams);
    free(s->pia);
    free(s->identity);
    nex_ranked_free(s);
    free(s->powers);
    t201_free(s);
    free(s->accts);
    free(s->arena.p);
    if (s->store.destroy) s->store.destroy(s->store.ctx);
    free(s);
}
void nex_server_set_now(NexServer *s, double now) { s->now = now; }
void nex_server_set_idle_timeout(NexServer *s, double seconds) { s->idle_timeout = seconds; }
void nex_server_set_round_base(NexServer *s, uint64_t next_round) { s->next_round = next_round; }
void nex_server_set_identity(NexServer *s, const char *identity) {
    free(s->identity);
    s->identity = identity && *identity ? nex_strdup(identity) : NULL;
}

int nex_stream_open(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport) {
    if (stream_find(s, ip, port, sport)) return 0;
    if (s->nstreams == s->capstreams) {
        s->capstreams = s->capstreams ? s->capstreams * 2 : 8;
        s->streams = realloc(s->streams, (size_t)s->capstreams * sizeof *s->streams);
        if (!s->streams) abort();
    }
    NexStream *st = &s->streams[s->nstreams++];
    memset(st, 0, sizeof *st);
    st->ip = ip; st->port = port; st->sport = sport;
    return 1;
}
void nex_stream_packet(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport, const uint8_t *data, size_t n) {
    int k = sport == NEX_AUTH_PORT ? 0 : sport == NEX_SECURE_PORT ? 1 : -1;
    if (k >= 0) lite_in(s, k, ip, port, data, n);
    end_call(s);
}
void nex_stream_closed(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport) {
    NexStream *st = stream_find(s, ip, port, sport);
    if (st) {
        no_free(&st->in); no_free(&st->lite);
        *st = s->streams[--s->nstreams];
    }
    int k = sport == NEX_AUTH_PORT ? 0 : 1;
    for (int i = 0; i < s->nconns[k];) {
        NexConn *c = s->conns[k][i];
        if (c->ip == ip && c->port == port) conn_close(s, c, "stream closed");
        else i++;
    }
    end_call(s);
}

static int ci_prefix(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i] >= 'A' && a[i] <= 'Z' ? (char)(a[i] + 32) : a[i];
        if (x != b[i]) return 0;
    }
    return 1;
}
/* the stream's bytes as tools/ssbu_online_lobby.py takes them: raw PRUDP Lite, or a WebSocket (HTTP upgrade, then
 * frames: close ends it, a ping is answered); every whole Lite packet goes to the server */
static int lite_packets(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport) {
    for (;;) {
        NexStream *st = stream_find(s, ip, port, sport);
        if (!st) return 0;
        if (st->lite.n > STREAM_BUFFER) return 0;
        long n = lite_size(st->lite.p, st->lite.n);
        if (n < 0 || n > STREAM_PACKET) return 0;
        if (n == 0 || (size_t)n > st->lite.n) return 1;
        uint8_t *pkt = malloc((size_t)n);
        if (!pkt) abort();
        memcpy(pkt, st->lite.p, (size_t)n);
        memmove(st->lite.p, st->lite.p + n, st->lite.n - (size_t)n);
        st->lite.n -= (size_t)n;
        nex_stream_packet(s, ip, port, sport, pkt, (size_t)n);
        free(pkt);
    }
}
int nex_stream_bytes(NexServer *s, uint32_t ip, uint16_t port, uint16_t sport, const uint8_t *data, size_t n) {
    NexStream *st = stream_find(s, ip, port, sport);
    if (!st) return 0;
    int ok = 1;
    if (st->mode == 0 && n) {
        if (data[0] == 'G') st->mode = 2;
        else if (data[0] == 0x80) st->mode = 1;
        else ok = 0;
    }
    if (ok && st->mode == 1) {
        no_put(&st->lite, data, n);
        ok = lite_packets(s, ip, port, sport);
    } else if (ok && st->mode >= 2) {
        no_put(&st->in, data, n);
        if (st->mode == 2) {
            size_t end = 0;
            for (size_t i = 0; i + 4 <= st->in.n; i++) if (!memcmp(st->in.p + i, "\r\n\r\n", 4)) { end = i + 4; break; }
            if (!end) ok = st->in.n <= 16384;
            else {
                char key[256] = "";
                for (size_t i = 0; i < end;) {   /* (the Sec-WebSocket-Key line, its value stripped) */
                    size_t e = i;
                    while (e + 1 < end && !(st->in.p[e] == '\r' && st->in.p[e + 1] == '\n')) e++;
                    const char *line = (const char *)st->in.p + i;
                    size_t len = e - i;
                    if (len >= 18 && ci_prefix(line, "sec-websocket-key:", 18)) {
                        const char *v = line + 18, *ve = line + len;
                        while (v < ve && (*v == ' ' || *v == '\t' || *v == '\v' || *v == '\f' || *v == '\r' || *v == '\n')) v++;
                        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t' || ve[-1] == '\v' || ve[-1] == '\f' || ve[-1] == '\r' || ve[-1] == '\n')) ve--;
                        size_t kn = (size_t)(ve - v) < 200 ? (size_t)(ve - v) : 200;
                        memcpy(key, v, kn);
                        key[kn] = 0;
                        break;
                    }
                    i = e + 2;
                }
                char cat[300], acc[40];
                uint8_t h[20];
                snprintf(cat, sizeof cat, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
                nex_sha1((const uint8_t *)cat, strlen(cat), h);
                base64(h, 20, acc);
                char resp[512];
                int rn = snprintf(resp, sizeof resp, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                  "Sec-WebSocket-Accept: %s\r\nSec-WebSocket-Protocol: NEX\r\n\r\n", acc);
                if (s->io.stream_out) s->io.stream_out(s->io.ctx, ip, port, sport, (const uint8_t *)resp, (size_t)rn);
                memmove(st->in.p, st->in.p + end, st->in.n - end);
                st->in.n -= end;
                st->mode = 3;
            }
        }
        while (ok && st->mode == 3) {   /* (frames) */
            const uint8_t *b = st->in.p;
            size_t have = st->in.n;
            if (have < 2) break;
            uint64_t len = b[1] & 0x7F;
            size_t head = 2;
            if (len == 126) { if (have < 4) break; len = (uint64_t)b[2] << 8 | b[3]; head = 4; }
            else if (len == 127) { if (have < 10) break; len = 0; for (int i = 0; i < 8; i++) len = len << 8 | b[2 + i]; head = 10; }
            if (len > STREAM_PACKET * 4 || ((b[0] & 0x08) && len > 125)) { ok = 0; break; }
            int masked = (b[1] & 0x80) != 0;
            size_t need = head + (masked ? 4 : 0) + (size_t)len;
            if (have < need) break;
            uint32_t opcode = b[0] & 0x0F;
            uint8_t *payload = malloc((size_t)len + 1);
            if (!payload) abort();
            for (size_t i = 0; i < len; i++) payload[i] = b[head + (masked ? 4 : 0) + i] ^ (masked ? b[head + (i & 3)] : 0);
            memmove(st->in.p, st->in.p + need, st->in.n - need);
            st->in.n -= need;
            if (opcode == 8) { free(payload); ok = 0; break; }
            if (opcode == 9 && s->io.stream_out) {
                NexOut f = {0};
                ws_frame(&f, 10, payload, (size_t)len);
                s->io.stream_out(s->io.ctx, ip, port, sport, f.p, f.n);
                no_free(&f);
            }
            if (opcode == 0 || opcode == 2) {
                no_put(&st->lite, payload, (size_t)len);
                free(payload);
                ok = lite_packets(s, ip, port, sport);
                st = stream_find(s, ip, port, sport);
                if (!st) { ok = 0; break; }
            } else free(payload);
        }
    }
    end_call(s);
    return ok;
}

/* Pia's NAT check (nn::pia::nex::NatPropertyDetecter): 16-byte requests, a big-endian type, 101 and 102 to nncs1,
 * 103 to nncs2; the answer is the type, the port and address the request came from - the player's own virtual
 * ones: no NAT, EOS does the traversal - and 0, from where it went (102's from the other port) */
void nex_datagram(NexServer *s, uint32_t ip, uint16_t port, uint16_t dport, uint32_t to_ip, const uint8_t *data, size_t n) {
    int to_host = to_ip == NEX_HOST;
    if (dport == NEX_NAT_PORT1 || dport == NEX_NAT_PORT2) {
        if (n < 16) return;
        uint32_t kind = (uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 | (uint32_t)data[2] << 8 | data[3];
        if (kind < 101 || kind > 103) { nex_log(s, 1, "NAT check of an unknown kind %u", kind); return; }
        uint16_t from = dport;
        if (kind == 102) from = dport == NEX_NAT_PORT1 ? NEX_NAT_PORT2 : NEX_NAT_PORT1;
        uint8_t r[16] = {(uint8_t)(kind >> 24), (uint8_t)(kind >> 16), (uint8_t)(kind >> 8), (uint8_t)kind, 0, 0, (uint8_t)(port >> 8), (uint8_t)port,
                         (uint8_t)(ip >> 24), (uint8_t)(ip >> 16), (uint8_t)(ip >> 8), (uint8_t)ip, 0, 0, 0, 0};
        if (s->io.datagram_out) s->io.datagram_out(s->io.ctx, ip, port, to_ip, from, r, 16);
    } else if (dport == NEX_PIA_KEEPALIVE_PORT && to_host && n >= 4 && !memcmp(data, "\x32\xab\x98\x64", 4)) {
        for (int i = 0; i < s->npia; i++) if (s->pia[i].ip == ip) { s->pia[i].port = port; return; }
        if (s->npia == s->cappia) {
            s->cappia = s->cappia ? s->cappia * 2 : 8;
            s->pia = realloc(s->pia, (size_t)s->cappia * sizeof *s->pia);
            if (!s->pia) abort();
        }
        s->pia[s->npia].ip = ip;
        s->pia[s->npia].port = port;
        s->npia++;
    }
    /* (PRUDP V1 over UDP, 60000/60001: not served - the game's NEX talks over a stream) */
}

void nex_server_tick(NexServer *s, double now) {
    s->now = now;
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < s->nconns[k];) {
            NexConn *c = s->conns[k][i];
            if (s->idle_timeout > 0 && now - c->seen > s->idle_timeout) conn_close(s, c, "timed out");
            else i++;
        }
    nex_ranked_tick(s, now);
    t201_probe_tick(s);
    nex_t201_tick(s);
    end_call(s);
}
