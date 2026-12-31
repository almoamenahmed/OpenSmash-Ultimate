/* The game's own Online mode (Quickplay, Battle Arenas, ...) against the NEX game server of
 * tools/nex, which runs inside the online lobby (tools/ssbu_online_lobby.py) at the lobby's
 * virtual address, 10.13.0.1.
 *
 * Online logs in with the network service account's id token (hle_env.c) to the game server
 * "https://g23380901-lp1.s.n.srv.nintendo.net/": NEX's PRUDP Lite, over a WebSocket, over TLS.
 * NEX has a second way in that no retail code uses: a direct server address in the NgsFacade
 * (host at +0x240, an nn::nex::String, and port at +0x268). Set, NEX opens the same WebSocket
 * without TLS to that address - a stream socket, which the stream module below carries to the
 * lobby over TCP. Pia's NAT check servers (nncs1, nncs2) resolve to the server too, and Pia's
 * matches run between the players' virtual addresses, as Local Wireless's do.
 *
 * SSBU_ONLINE_SERVER=host:port overrides the server (default 10.13.0.1:60000); "off" leaves
 * the game's own address (and Online fails, as offline).
 *
 * SSBU_NEX_LOCAL=1 (tests) puts the game server in the game (net_nex*.c, tools/nex in C), over any network: its
 * streams to 10.13.0.1 go to that server instead of a TCP connection, and the datagrams of Pia's NAT check to
 * 10.13.0.1 / 10.13.255.254 are answered here (every player "open", with its own virtual address and port).
 *
 * SSBU_NEX_SERVE=1 with SSBU_NET_HOST=1: the host of a private room runs that server (as SSBU_NEX_LOCAL) and serves it to
 * the room's other games, which reach 10.13.0.1:60000 through the room's relay as they would the lobby's: their streams
 * are TCP connections to the relay's address and port ("serving the room" below), their NAT check's datagrams relay
 * DATA (net_relay.c's T_DATA hands them here; the answers go back as DATA, net_relay_deliver). The other players set
 * nothing: their games find the server at the room's address. (2026-12-15: a shared server for a real Tourney -
 * one per game never shares a gathering or a bracket.)
 *
 * SSBU_NEX_SERVE=1 on a game that joins a relay (a friend's relay on a server, the lobby): the same through a relay that
 * carries nothing but DATA between members - a tunnel in that DATA ("the tunnel" below). The others set nothing: in a
 * private room their games take the tunnel once a member announces a server (SSBU_NEX_VIA, below).
 *
 * SSBU_TOURNEY_SERVER=1: the Tourney's server member in one switch (tourney_server_defaults). */
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_RAND_S
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int SOCKET;
#define INVALID_SOCKET (-1)
#define closesocket close
#define SD_BOTH SHUT_RDWR
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "net.h"
#include "net_backend.h"
#include "net_nex.h"
#include "online.h"
#include "room_code.h"

#define DEFAULT_HOST "10.13.0.1"
#define DEFAULT_PORT 60000

/* SSBU_TOURNEY_SERVER=1: this game serves the room's Tourney - each of these that is not set already is set here, before
 * any other constructor and main, so every reader (serve_register, net_relay.c's start, the server's per-request reads in
 * net_nex_core.c) sees it. The other players set nothing. */
static void env_default(const char *name, const char *value, char *said, size_t n) {
    if (getenv(name)) return;
#ifdef _WIN32
    _putenv_s(name, value);
    SetEnvironmentVariableA(name, value);   /* (the system's copy too, as hle_select_screen.c) */
#else
    setenv(name, value, 0);
#endif
    size_t at = strlen(said);
    snprintf(said + at, n - at, "%s%s=%s", at ? " " : "", name, value);
}
__attribute__((constructor(101))) static void tourney_server_defaults(void) {
    const char *v = getenv("SSBU_TOURNEY_SERVER");
    if (!v || !*v || !strcmp(v, "0")) return;
    static const char *const vars[][2] = {{"SSBU_NEX_SERVE", "1"}, {"SSBU_T201", "bracket"}, {"SSBU_TOURNEY_EVENTS", "3"},
                                          {"SSBU_TOURNEY_RULES", "1"}, {"SSBU_T201_SEED", "shuffle"}, {"SSBU_TOURNEY_DATES", "near"},
                                          {"SSBU_T201_FILL_SECONDS", "600"}, {"SSBU_T201_PLAYERS", "16"}};
    char said[512] = "";
    {   /* (v16: 10 minutes, as the ready list starts it once everyone joined; a game that Hosts the room itself serves no
         * relay tunnel, so it has no ready list: the minute as before) */
        const char *h = getenv("SSBU_NET_HOST");
        if (h && *h && strcmp(h, "0")) env_default("SSBU_T201_FILL_SECONDS", "60", said, sizeof said);
    }
    for (size_t i = 0; i < sizeof vars / sizeof *vars; i++) env_default(vars[i][0], vars[i][1], said, sizeof said);
    /* (no stage list: the game did not follow one - Green Greens came off a list without it, 2026-12-20; each game
     * sets the stage itself instead, hle_rb_core.c tourney_stage_force) */
    fprintf(stderr, "[tourney] SSBU_TOURNEY_SERVER=1: this game serves the room's Tourney; implied: %s\n", said[0] ? said : "nothing (all set already)");
}

/* (the tunnel) This game joined a private room's relay, not a lobby: settled at its first join, 0 before. A lobby
 * carries DATA within a Local Wireless room only and net_room_members is that room (Online play forms none): the
 * tunnel cannot work there, and the lobby's own game server is used as before. */
static int private_room(void) {
    static volatile LONG seen;   /* 1: a private room's relay, 2: a lobby */
    if (!seen && (net_hosting() || net_relay_client()) && net_local_ip()) InterlockedCompareExchange(&seen, net_lobby() ? 2 : 1, 0);
    return seen == 1;
}

/* SSBU_NEX_SERVE=1 on the host of a private room, or on a game that joined a private room's relay (serving through it:
 * the tunnel) (net_hosting: from the settings, it starts nothing - the relay thread asks this; the relay client's case
 * only once joined). Unset, nothing below differs from before. */
static int nex_serve_wanted(void) {
    const char *v = getenv("SSBU_NEX_SERVE");
    return v && *v && atoi(v) != 0 && (net_hosting() || (net_relay_client() && private_room()));
}

/* The game server in the game: SSBU_NEX_LOCAL=1 (tests), or the host serving its room (SSBU_NEX_SERVE): from the start,
 * as net_relay_address() is NULL while hosting and online_server() would otherwise give the host no server. */
static int nex_local(void) {
    if (nex_serve_wanted()) return 1;
    const char *v = getenv("SSBU_NEX_LOCAL");
    if (v && *v) return atoi(v) != 0;
    (void)net_configured();   /* (the network started on first use, as before) */
    return 0;
}

/* The server to log in to: 0 when online play is off (it needs the online lobby: a private
 * room's relay in the host's game has no game server unless its host serves one, SSBU_NEX_SERVE - or the one in the
 * game, SSBU_NEX_LOCAL). */
static int online_server(char *host, size_t n, u16 *port) {
    const char *v = getenv("SSBU_ONLINE_SERVER");
    if (v && !strcmp(v, "off")) return 0;
    if (nex_local()) {   /* (the server in the game answers as 10.13.0.1 and nncs2 as 10.13.255.254, whatever was asked) */
        if (!net_configured()) return 0;
        snprintf(host, n, "%s", DEFAULT_HOST);
        *port = DEFAULT_PORT;
        return 1;
    }
    if (!v || !*v) {
        if (!net_configured() || !net_relay_address()) return 0;
        snprintf(host, n, "%s", DEFAULT_HOST);
        *port = DEFAULT_PORT;
        return 1;
    }
    const char *colon = strrchr(v, ':');
    size_t len = colon ? (size_t)(colon - v) : strlen(v);
    if (!len || len >= n) return 0;
    memcpy(host, v, len);
    host[len] = 0;
    *port = colon && atoi(colon + 1) > 0 && atoi(colon + 1) < 65536 ? (u16)atoi(colon + 1) : DEFAULT_PORT;
    return 1;
}

/* The server's IPv4 address (host order), 0 if it is not a dotted address. */
static u32 online_ip(void) {
    char host[64];
    u16 port;
    unsigned a, b, d, e;
    if (!online_server(host, sizeof host, &port) || sscanf(host, "%u.%u.%u.%u", &a, &b, &d, &e) != 4) return 0;
    return a << 24 | b << 16 | d << 8 | e;
}

/* Names of Nintendo's servers (the game server, the NAT check servers) are ours while online. */
static int nintendo_name(const char *name) { return name && strstr(name, "nintendo.net") != NULL; }

/* A dotted IPv4 address (host order), 0 if the name is not one. Station URLs carry addresses
 * this way, and the SDK's resolver (GetAddrInfo) does not work here. */
static u32 dotted_ip(const char *name) {
    unsigned a, b, d, e;
    char end;
    if (!name || sscanf(name, "%u.%u.%u.%u%c", &a, &b, &d, &e, &end) != 4 || (a | b | d | e) > 255) return 0;
    return a << 24 | b << 16 | d << 8 | e;
}

/* NEX's login job, the step that works out the game server's address (main+0x249190;
 * the job is x0, its NgsFacade at +360). Give the facade the direct address first. */
/* signature: 16 words, sha256 c9c626b15efbb3b4 */
HLE_WRAP(7100249190) {
    u64 facade = ld64(c->x[0] + 360);
    char host[64];
    u16 port;
    if (facade && online_server(host, sizeof host, &port)) {
        u64 str = facade + 576;   /* nn::nex::String { vtable; char local[16]; char *data; u64 capacity } */
        u64 data = ld64(str + 24), capacity = ld64(str + 32);
        if (data && capacity > strlen(host)) {
            memcpy(G2W(data, strlen(host) + 1), host, strlen(host) + 1);
            st16(facade + 616, port);
            if (net_log()) fprintf(stderr, "[online] NEX login to %s:%u\n", host, port);
        } else if (net_log()) {
            fprintf(stderr, "[online] NEX server address left as the game's: no room for \"%s\"\n", host);
        }
    }
    f_7100249190_orig(c);
}

/* NEX's InetAddress from a name (main+0x1becd0; x0 the address, x1 the name -> bool):
 * the address is at +12, in network order. */
/* signature: 16 words, sha256 324bea721ad32d31 */
HLE_WRAP(71001becd0) {
    const char *name = c->x[1] ? P(const char, c->x[1]) : NULL;
    int ours = nintendo_name(name);
    u32 ip = ours ? online_ip() : dotted_ip(name);
    if (net_log() && ours) fprintf(stderr, "[online] NEX resolves \"%s\"%s\n", name, ip ? " -> the online server" : "");
    if (ip) {
        st32(c->x[0] + 12, _byteswap_ulong(ip));
        c->x[0] = 1;
        return;
    }
    f_71001becd0_orig(c);
}

/* Pia's name resolution (main+0xba850; x0 the name, x4 a Pia InetAddress, whose IPv4
 * address is at +8 in host order -> bool): the NAT check servers are the online server too.
 * Pia's NAT check needs its two servers at different addresses: nncs2 gets the last address of
 * the server's /16 (10.13.255.254), which the online lobby keeps for it (tools/nex/server.py). */
/* signature: 16 words, sha256 ea3c274364ccadf2 */
HLE_WRAP(71000ba850) {
    const char *name = c->x[0] ? P(const char, c->x[0]) : NULL;
    int ours = nintendo_name(name);
    u32 ip = ours ? online_ip() : dotted_ip(name);
    if (ip && ours && !strncmp(name, "nncs2", 5)) ip = (ip & 0xFFFF0000) | 0xFFFE;
    if (net_log() && ours) fprintf(stderr, "[online] Pia resolves \"%s\"%s\n", name, ip ? " -> the online server" : "");
    if (ip) {
        if (c->x[4]) {
            memset(G2W(c->x[4] + 8, 16), 0, 16);
            st32(c->x[4] + 8, ip);
        }
        c->x[0] = 1;
        return;
    }
    f_71000ba850_orig(c);
}

/* ---- nn::crypto: SHA-1 ------------------------------------------------------------
 * The SDK's uses the CPU's SHA-1 instructions, which the recompiler does not translate; NEX's
 * WebSocket checks the server's Sec-WebSocket-Accept with it. */
static u32 rol(u32 x, int n) { return x << n | x >> (32 - n); }

static void sha1_block(u32 h[5], const u8 *p) {
    u32 w[80];
    for (int i = 0; i < 16; i++) w[i] = (u32)p[4 * i] << 24 | (u32)p[4 * i + 1] << 16 | (u32)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        u32 t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

static void sha1(u8 out[20], const u8 *data, u64 len) {
    u32 h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    u64 i = 0;
    for (; i + 64 <= len; i += 64) sha1_block(h, data + i);
    u8 tail[128] = {0};
    u64 rest = len - i;
    memcpy(tail, data + i, (size_t)rest);
    tail[rest] = 0x80;
    u64 n = rest + 9 <= 64 ? 64 : 128, bits = len * 8;
    for (int k = 0; k < 8; k++) tail[n - 1 - k] = (u8)(bits >> (8 * k));
    sha1_block(h, tail);
    if (n == 128) sha1_block(h, tail + 64);
    for (int k = 0; k < 5; k++) { out[4 * k] = (u8)(h[k] >> 24); out[4 * k + 1] = (u8)(h[k] >> 16); out[4 * k + 2] = (u8)(h[k] >> 8); out[4 * k + 3] = (u8)h[k]; }
}

HLE(_ZN2nn6crypto16GenerateSha1HashEPvmPKvm) {   /* (void *hash, u64 hash size, const void *data, u64 size) */
    u8 h[20];
    sha1(h, P(u8, c->x[2]), c->x[3]);
    memcpy(G2W(c->x[0], c->x[1] < 20 ? (size_t)c->x[1] : 20), h, c->x[1] < 20 ? (size_t)c->x[1] : 20);
}

/* ---- the tunnel's streams: the game server through a plain relay ------------------------------------------------
 * (SSBU_NEX_SERVE=1 as a relay client, SSBU_NEX_VIA=room; "the tunnel" below.) A relay that is not this game carries only
 * DATA between members' own addresses: nothing to 10.13.0.1, no TCP. So the room member that runs the game server and
 * the others' games talk in DATA between their virtual ports NET_NEX_PORT, and each NEX stream is a reliable byte stream
 * made here. This part is the streams alone, no sockets, no locks, no globals (its caller holds its lock; a test drives
 * two of them against each other): packets in (tun_on_packet), timers (tun_tick), packets out through t->send, and
 * what the owner must hear as events (tun_event).
 *
 * Wire (the DATA payload, big-endian): 'T', type, then
 *   1 ANNOUNCE     u8 version 1                       the server, to each member every second
 *   2 OPEN         u16 vport, u16 dport, u32 cid      client: every 500 ms until OPENED or RESET, 10 s at most
 *   3 OPENED       u16 vport, u16 dport, u32 cid      server (again for a repeated OPEN)
 *   4 SEG          key, u32 seq, 1..1200 bytes        seq: the offset of its first byte in its direction
 *   5 ACK          key, u32 next expected [, u8 1]    the 1: "your FIN too" (an ACK alone can't tell a FIN's from a SEG's)
 *   6 FIN          key, u32 final offset              either end; acked once everything before it came; resent 10 s
 *   7 RESET        key                                over; no answer
 *   8 DGRAM        u32 dst, u16 sport, u16 dport, ... client -> server, a datagram to 10.13.0.1 / x.x.255.254
 *   9 DGRAM_BACK   u32 src, u16 sport, u16 dport, ... server -> client, its answer (dport: the client's)
 * (key: u16 vport, u16 dport, u32 cid.) A stream is the client's vip (DATA's source, which the relay checks: the
 * real one the game server needs), its port and the server's port, and the cid of this connection. Each direction:
 * in order only (a later segment is dropped and the expected offset acked again), an ACK for every segment, a 64 KiB
 * window, a retransmission timer from 250 ms doubling to 2 s, back to the first unacked byte on a timeout; nothing
 * acked for 30 s with bytes out, or 16 MiB not taken: RESET. An open stream's ends each send an ACK every 5 s (a
 * keep-alive, on the wall clock: the game's own pings are on its clock, far behind in a slow rollback fight), and a
 * stream that heard nothing of its peer for 60 s is over (RESET): a peer that lost its end of it unheard (a relay
 * outage, its RESET lost) leaves no stream behind - in the game server, no login. No SACK, no congestion control: NEX
 * is a few KiB a second. */
#define TUN_SEG 1200
#define TUN_WINDOW (64u << 10)
#define TUN_BUF_MAX (16u << 20)
#define TUN_RTO_MS 250
#define TUN_RTO_MAX_MS 2000
#define TUN_STALL_MS 30000
#define TUN_OPEN_EVERY_MS 500
#define TUN_OPEN_MS 10000
#define TUN_FIND_MS 5000         /* a client's new stream waits this long for a server's ANNOUNCE */
#define TUN_FIN_EVERY_MS 500
#define TUN_FIN_MS 10000
#define TUN_HEARD_MS 5000        /* a server not announced for this long is gone */
#define TUN_ALIVE_MS 5000        /* an open stream's keep-alive (an ACK) at least this often */
#define TUN_SILENT_MS 60000      /* an open stream that heard nothing of its peer for this long is over */
#define TUN_CONNS 64             /* streams at once (two a game: 60000 and 60001; 64 for a 16-player room, 2026-12-29) */
#define TUN_SERVERS 8
#define TUN_RESETS_PER_S 20      /* RESETs to strangers' packets (a peer that lost its stream keeps sending) */
enum { TT_ANNOUNCE = 1, TT_OPEN, TT_OPENED, TT_SEG, TT_ACK, TT_FIN, TT_RESET, TT_DGRAM, TT_DGRAM_BACK, TT_ROSTER };   /* (TT_ROSTER: v16's ready list, roster_take) */
enum { TC_FREE, TC_OPENING, TC_ACCEPTING, TC_OPEN };
enum { TE_OPENED = 1, TE_ACCEPT, TE_DATA, TE_EOF, TE_END };

typedef struct TunConn {
    int state;
    int owned;               /* its owner (a game's stream, or the game server's) holds it: it hears its events */
    int accepted;            /* (server) the owner opened it in the game server */
    const char *end;         /* over: an END for its owner, then freed (why) */
    u32 peer, cid;           /* the other end's vip (on a client: the server's, from its first OPEN; 0 none yet) */
    u16 vport, dport;        /* the client's port, the server's port */
    u64 born, open_at, open_sent;
    u64 heard_at, alive_at;  /* the peer's last packet of this stream; this end's last packet of it */
    int told_opened, told_accept, told_eof;
    /* sending: the bytes from offset acked on, at sb + sb_head */
    u8 *sb;
    u32 sb_head, sb_len, sb_cap;
    u32 acked, next, hi;     /* hi: the furthest sent (next goes back to acked on a timeout) */
    u32 rto, retrans;
    u64 rto_at, progress_at;
    int fin;                 /* its owner let go: FIN once everything is sent, freed once acked (or TUN_FIN_MS) */
    u64 fin_since, fin_sent;
    /* receiving */
    u32 expected;
    u8 *rx;                  /* in order, not taken by the owner yet */
    u32 rx_len, rx_cap;
    int eof;                 /* the peer's FIN came, everything before it too */
} TunConn;

typedef struct Tun {
    TunConn c[TUN_CONNS];
    int server;              /* this end accepts OPENs */
    void (*send)(void *ctx, u32 to, const u8 *pkt, u32 len);
    void *ctx;
    u32 peer;                /* (client) the server: the lowest vip announced within TUN_HEARD_MS, 0 none */
    struct { u32 vip; u64 at; } heard[TUN_SERVERS];
    u64 resets_at;
    int resets;
} Tun;

typedef struct TunEvent {
    int kind, k;
    u32 peer, cid;
    u16 vport, dport;
    u8 *data;                /* TE_DATA: the owner frees it */
    u32 len;
    const char *why;         /* TE_END */
    int accepted;            /* TE_END: it was open in the game server */
    u32 retrans;
} TunEvent;

static void tun_put16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void tun_put32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static u16 tun_get16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static u32 tun_get32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static int tun_after(u32 a, u32 b) { return (i32)(a - b) > 0; }   /* (offsets wrap after 4 GiB) */

static int tun_live(const TunConn *c) { return c->state != TC_FREE && !c->end; }
static void tun_free(TunConn *c) { free(c->sb); free(c->rx); memset(c, 0, sizeof *c); }

static void tun_key(u8 *p, int type, u16 vport, u16 dport, u32 cid) {
    p[0] = 'T'; p[1] = (u8)type;
    tun_put16(p + 2, vport); tun_put16(p + 4, dport); tun_put32(p + 6, cid);
}
static void tun_ctl(Tun *t, const TunConn *c, int type) {   /* OPEN, OPENED, RESET */
    u8 p[10];
    tun_key(p, type, c->vport, c->dport, c->cid);
    if (t->send && c->peer) t->send(t->ctx, c->peer, p, sizeof p);
}
static void tun_ctl32(Tun *t, const TunConn *c, int type, u32 v, int fin) {   /* ACK, FIN */
    u8 p[15];
    tun_key(p, type, c->vport, c->dport, c->cid);
    tun_put32(p + 10, v);
    p[14] = 1;
    if (t->send && c->peer) t->send(t->ctx, c->peer, p, fin ? 15u : 14u);
}
static void tun_reset_to(Tun *t, u32 to, u16 vport, u16 dport, u32 cid, u64 now) {   /* (a stranger's packet) */
    if (now - t->resets_at >= 1000) { t->resets_at = now; t->resets = 0; }
    if (t->resets++ >= TUN_RESETS_PER_S || !t->send) return;
    u8 p[10];
    tun_key(p, TT_RESET, vport, dport, cid);
    t->send(t->ctx, to, p, sizeof p);
}

/* Over: RESET to the peer (reset), and an END for its owner - or gone now, with none. */
static void tun_end(Tun *t, TunConn *c, const char *why, int reset) {
    if (reset && (c->state != TC_OPENING || c->open_sent)) tun_ctl(t, c, TT_RESET);
    if (!c->owned) { tun_free(c); return; }
    c->end = why;
}

static int tun_slot(Tun *t) {
    for (int k = 0; k < TUN_CONNS; k++)
        if (t->c[k].state == TC_FREE) return k;
    return -1;
}

/* (owner) A client's new stream: OPEN goes once a server is known. Its index, -1 none free. */
static int tun_open(Tun *t, u16 vport, u16 dport, u32 cid, u64 now) {
    int k = tun_slot(t);
    if (k < 0) return -1;
    TunConn *c = &t->c[k];
    memset(c, 0, sizeof *c);
    c->state = TC_OPENING;
    c->owned = 1;
    c->vport = vport; c->dport = dport; c->cid = cid;
    c->born = now;
    c->rto = TUN_RTO_MS;
    return k;
}

/* (owner) A live stream it holds by its key and cid (peer 0: any peer), -1 none. */
static int tun_lookup(const Tun *t, u32 peer, u16 vport, u16 dport, u32 cid) {
    for (int k = 0; k < TUN_CONNS; k++) {
        const TunConn *c = &t->c[k];
        if (tun_live(c) && c->owned && (!peer || c->peer == peer) && c->vport == vport && c->dport == dport && c->cid == cid) return k;
    }
    return -1;
}

/* (owner, server) The open stream of a key, whatever its cid: the game server's output goes there. -1 none. */
static int tun_find_open(const Tun *t, u32 peer, u16 vport, u16 dport) {
    for (int k = 0; k < TUN_CONNS; k++) {
        const TunConn *c = &t->c[k];
        if (tun_live(c) && c->owned && c->state == TC_OPEN && !c->fin && c->peer == peer && c->vport == vport && c->dport == dport) return k;
    }
    return -1;
}

/* (owner) n bytes to send. 0: not taken - not open, or past TUN_BUF_MAX (the peer does not read: RESET, END). */
static int tun_write(Tun *t, int k, const u8 *data, u64 n) {
    TunConn *c = &t->c[k];
    if (!tun_live(c) || !c->owned || c->fin) return 0;
    if (c->sb_len + n > TUN_BUF_MAX) { tun_end(t, c, "16 MiB not taken: the other end does not read", 1); return 0; }
    if (c->sb_head + c->sb_len + n > c->sb_cap) {
        if (c->sb_head) { memmove(c->sb, c->sb + c->sb_head, c->sb_len); c->sb_head = 0; }
        if (c->sb_len + n > c->sb_cap) {
            u32 cap = c->sb_cap ? c->sb_cap : 16384;
            while (cap < c->sb_len + n) cap *= 2;
            u8 *b = realloc(c->sb, cap);
            if (!b) { tun_end(t, c, "out of memory", 1); return 0; }
            c->sb = b;
            c->sb_cap = cap;
        }
    }
    memcpy(c->sb + c->sb_head + c->sb_len, data, (size_t)n);
    c->sb_len += (u32)n;
    return 1;
}

/* (owner) It lets go: what it wrote still goes, then FIN (an unopened one: RESET). No events for it any more. */
static void tun_close(Tun *t, int k, u64 now) {
    TunConn *c = &t->c[k];
    if (c->state == TC_FREE) return;
    c->owned = 0;
    free(c->rx); c->rx = NULL; c->rx_len = c->rx_cap = 0;
    if (c->end) { tun_free(c); return; }
    if (c->state != TC_OPEN) { tun_end(t, c, NULL, 1); return; }
    if (!c->fin) { c->fin = 1; c->fin_since = now; }
}
/* (owner) Over at once: RESET (reset) and gone. */
static void tun_drop(Tun *t, int k, int reset) {
    TunConn *c = &t->c[k];
    if (c->state == TC_FREE) return;
    c->owned = 0;
    if (reset && !c->end) tun_end(t, c, NULL, 1);
    else tun_free(c);
}
/* (owner, server) Its answer to TE_ACCEPT: OPENED, or RESET and gone. */
static void tun_accept(Tun *t, int k, int ok) {
    TunConn *c = &t->c[k];
    if (c->state != TC_ACCEPTING || c->end) return;
    if (!ok) { tun_drop(t, k, 1); return; }
    c->state = TC_OPEN;
    c->accepted = 1;
    tun_ctl(t, c, TT_OPENED);
}
/* (owner, server) vip left the room: its streams end (no RESET: nobody there). How many the owner held. */
static int tun_peer_gone(Tun *t, u32 vip) {
    int n = 0;
    for (int k = 0; k < TUN_CONNS; k++) {
        TunConn *c = &t->c[k];
        if (!tun_live(c) || c->peer != vip) continue;
        n += c->owned;
        tun_end(t, c, "the player left the room", 0);
    }
    return n;
}
/* (client) An ANNOUNCE from vip. */
static void tun_heard(Tun *t, u32 vip, u64 now) {
    int k = 0;
    for (int i = 0; i < TUN_SERVERS; i++) {
        if (t->heard[i].vip == vip) { k = i; break; }
        if (t->heard[i].at < t->heard[k].at) k = i;
    }
    t->heard[k].vip = vip;
    t->heard[k].at = now;
}

/* A packet from src (DATA's verified source). 1: a stream's (OPEN..RESET), 0: another kind or not the tunnel's. */
static int tun_on_packet(Tun *t, u32 src, const u8 *p, u32 n, u64 now) {
    if (n < 10 || p[0] != 'T' || p[1] < TT_OPEN || p[1] > TT_RESET) return 0;
    int type = p[1];
    u16 vport = tun_get16(p + 2), dport = tun_get16(p + 4);
    u32 cid = tun_get32(p + 6);
    TunConn *c = NULL, *other = NULL;
    for (int k = 0; k < TUN_CONNS; k++) {
        TunConn *q = &t->c[k];
        if (!tun_live(q) || !q->peer || q->peer != src || q->vport != vport || q->dport != dport) continue;
        if (q->cid == cid) c = q;
        else other = q;
    }
    if (c) c->heard_at = now;
    switch (type) {
    case TT_OPEN:
        if (!t->server) return 1;
        if (c) {   /* (our OPENED was lost) */
            if (c->state == TC_OPEN && c->owned) tun_ctl(t, c, TT_OPENED);
            return 1;
        }
        if (other) tun_end(t, other, "the client opened it again", 0);   /* (its owner closes it in the game server first) */
        int k = tun_slot(t);
        if (k < 0) { tun_reset_to(t, src, vport, dport, cid, now); return 1; }
        c = &t->c[k];
        memset(c, 0, sizeof *c);
        c->state = TC_ACCEPTING;
        c->owned = 1;
        c->peer = src; c->vport = vport; c->dport = dport; c->cid = cid;
        c->born = c->heard_at = now;
        c->rto = TUN_RTO_MS;
        return 1;
    case TT_OPENED:
        if (t->server) return 1;
        if (!c) { tun_reset_to(t, src, vport, dport, cid, now); return 1; }   /* (one it gave up: the server's goes too) */
        if (c->state == TC_OPENING) { c->state = TC_OPEN; c->progress_at = now; }
        return 1;
    case TT_SEG: {
        if (n < 15 || n > 14 + TUN_SEG) return 1;
        if (!c) { tun_reset_to(t, src, vport, dport, cid, now); return 1; }
        if (c->state != TC_OPEN) return 1;
        u32 seq = tun_get32(p + 10), len = n - 14;
        if (seq == c->expected && !c->eof) {
            if (c->owned) {
                if (c->rx_len + len > TUN_BUF_MAX) { tun_end(t, c, "16 MiB not taken: its owner does not read", 1); return 1; }
                if (c->rx_len + len > c->rx_cap) {
                    u32 cap = c->rx_cap ? c->rx_cap : 16384;
                    while (cap < c->rx_len + len) cap *= 2;
                    u8 *b = realloc(c->rx, cap);
                    if (!b) { tun_end(t, c, "out of memory", 1); return 1; }
                    c->rx = b;
                    c->rx_cap = cap;
                }
                memcpy(c->rx + c->rx_len, p + 14, len);
                c->rx_len += len;
            }   /* (its owner let go: taken and dropped, so that the other end's sending ends) */
            c->expected += len;
        }
        tun_ctl32(t, c, TT_ACK, c->expected, 0);   /* (every segment: the next one wanted) */
        return 1;
    }
    case TT_ACK: {
        if (n < 14) return 1;
        if (!c) { tun_reset_to(t, src, vport, dport, cid, now); return 1; }
        u32 a = tun_get32(p + 10);
        if (tun_after(a, c->acked) && !tun_after(a, c->hi)) {
            u32 drop = a - c->acked;
            c->sb_head += drop;
            c->sb_len -= drop;
            c->acked = a;
            if (!c->sb_len) c->sb_head = 0;
            if (tun_after(a, c->next)) c->next = a;
            c->rto = TUN_RTO_MS;
            c->progress_at = now;
            c->rto_at = c->acked != c->hi ? now + c->rto : 0;
        }
        if (n >= 15 && p[14] == 1 && c->fin && c->fin_sent && !c->sb_len && a == c->acked) tun_free(c);   /* (our FIN came) */
        return 1;
    }
    case TT_FIN: {
        if (n < 14) return 1;
        if (!c) { tun_reset_to(t, src, vport, dport, cid, now); return 1; }
        if (c->state != TC_OPEN) return 1;
        u32 final = tun_get32(p + 10);
        int all = final == c->expected;
        if (all) c->eof = 1;
        tun_ctl32(t, c, TT_ACK, c->expected, all);
        return 1;
    }
    case TT_RESET:
        if (c) tun_end(t, c, c->state == TC_OPENING ? "refused by the server" : "reset by the other end", 0);
        return 1;
    }
    return 1;
}

/* Timers: OPENs, segments within the window, timeouts, FINs; on a client, which server. */
static void tun_tick(Tun *t, u64 now) {
    if (!t->server) {
        u32 best = 0;
        for (int i = 0; i < TUN_SERVERS; i++)
            if (t->heard[i].vip && now - t->heard[i].at <= TUN_HEARD_MS && (!best || t->heard[i].vip < best)) best = t->heard[i].vip;
        t->peer = best;
    }
    u8 seg[14 + TUN_SEG];
    for (int k = 0; k < TUN_CONNS; k++) {
        TunConn *c = &t->c[k];
        if (!tun_live(c)) continue;
        if (c->state == TC_OPENING) {
            if (!c->peer) {
                if (t->peer) c->peer = t->peer;
                else if (now - c->born >= TUN_FIND_MS) { tun_end(t, c, "no game server announced in the room", 0); continue; }
                else continue;
            }
            if (!c->open_at) c->open_at = now;
            if (now - c->open_at >= TUN_OPEN_MS) { tun_end(t, c, "the game server did not answer", 1); continue; }
            if (!c->open_sent || now - c->open_sent >= TUN_OPEN_EVERY_MS) { tun_ctl(t, c, TT_OPEN); c->open_sent = now; }
            continue;
        }
        if (c->state != TC_OPEN) continue;
        if (now - c->heard_at >= TUN_SILENT_MS) { tun_end(t, c, "nothing heard for 60 s", 1); continue; }
        if (!c->alive_at) c->alive_at = now;   /* (opened just now) */
        if (now - c->alive_at >= TUN_ALIVE_MS) { tun_ctl32(t, c, TT_ACK, c->expected, 0); c->alive_at = now; }   /* (keep-alive) */
        if (c->fin && c->fin_sent && !c->sb_len && now - c->fin_since >= TUN_FIN_MS) { tun_end(t, c, NULL, 1); continue; }   /* (FIN unacked: RESET) */
        if (c->acked != c->hi && c->rto_at && now >= c->rto_at) {
            if (now - c->progress_at >= TUN_STALL_MS) { tun_end(t, c, "nothing acked for 30 s", 1); continue; }
            c->next = c->acked;   /* (go back: everything from the first unacked byte again) */
            c->retrans++;
            c->rto = c->rto * 2 > TUN_RTO_MAX_MS ? TUN_RTO_MAX_MS : c->rto * 2;
            c->rto_at = now + c->rto;
        }
        u32 total = c->acked + c->sb_len;
        while (c->next != total && c->next - c->acked < TUN_WINDOW) {
            u32 len = total - c->next < TUN_SEG ? total - c->next : TUN_SEG;
            tun_key(seg, TT_SEG, c->vport, c->dport, c->cid);
            tun_put32(seg + 10, c->next);
            memcpy(seg + 14, c->sb + c->sb_head + (c->next - c->acked), len);
            if (c->acked == c->hi) { c->progress_at = now; c->rto_at = now + c->rto; }   /* (the first byte out: the clocks start) */
            if (t->send && c->peer) t->send(t->ctx, c->peer, seg, 14 + len);
            c->next += len;
            if (tun_after(c->next, c->hi)) c->hi = c->next;
        }
        if (c->fin && c->next == total && (!c->fin_sent || now - c->fin_sent >= TUN_FIN_EVERY_MS)) {
            if (!c->fin_sent || c->sb_len) c->fin_since = now;   /* (TUN_FIN_MS from once only the FIN is unacked: the bytes take long) */
            tun_ctl32(t, c, TT_FIN, total, 0);
            c->fin_sent = now;
        }
    }
}

/* The next thing its owner must hear (1), in order: a stream's OPENED, bytes, end of bytes, END (then freed) - every
 * END before any ACCEPT, so that a stream opened again is closed in the game server before it opens there again. */
static int tun_event(Tun *t, TunEvent *e) {
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < TUN_CONNS; k++) {
            TunConn *c = &t->c[k];
            if (c->state == TC_FREE || !c->owned) continue;
            memset(e, 0, sizeof *e);
            e->k = k; e->peer = c->peer; e->cid = c->cid; e->vport = c->vport; e->dport = c->dport;
            e->accepted = c->accepted; e->retrans = c->retrans;
            if (pass == 1) {
                if (c->state == TC_ACCEPTING && !c->end && !c->told_accept) { c->told_accept = 1; e->kind = TE_ACCEPT; return 1; }
                continue;
            }
            if (c->state == TC_OPEN && !c->told_opened && !t->server) { c->told_opened = 1; e->kind = TE_OPENED; return 1; }
            if (c->rx_len) {
                e->kind = TE_DATA; e->data = c->rx; e->len = c->rx_len;
                c->rx = NULL; c->rx_len = c->rx_cap = 0;
                return 1;
            }
            if (c->eof && !c->told_eof) { c->told_eof = 1; e->kind = TE_EOF; return 1; }
            if (c->end) { e->kind = TE_END; e->why = c->end; tun_free(c); return 1; }
        }
    return 0;
}

/* ---- NEX's stream sockets ---------------------------------------------------------
 * A stream socket connected to the online server is a TCP connection to the lobby
 * (SSBU_NET_RELAY's host, same port number as its UDP), which starts with "SSBUNEX1", this
 * player's virtual address and port and the server port asked for (big-endian u32, u16, u16).
 * A thread per stream connects and then reads into the stream's buffer. */
enum { E_AGAIN_ = 11, E_MFILE_ = 24, E_PIPE_ = 32, E_CONNRESET_ = 104, E_ISCONN_ = 106, E_NOTCONN_ = 107,
       E_CONNREFUSED_ = 111, E_ALREADY_ = 114, E_INPROGRESS_ = 115 };
enum { POLLIN_ = 0x1, POLLOUT_ = 0x4, POLLERR_ = 0x8, POLLHUP_ = 0x10, POLLRDNORM_ = 0x40 };
enum { S_CONNECTING = 1, S_OPEN, S_FAILED };
#define CONNECT_MS 5000

typedef struct Stream {
    i32 fd;                  /* 0: free */
    u32 gen;                 /* (tells a reused slot from the one a thread was started for) */
    int state, err, eof, reported;
    SOCKET s;
    u8 *buf;
    u32 len, cap;
    u32 vip;
    u16 vport, dport;
    /* (rollback, online_rb_*) what the game read and sent, for a savestate's load: the last HIST bytes of each */
    u64 taken, sent, resend;   /* (resend < sent after a load: the game sends again what it had sent; left out while it matches) */
    u8 *hist, *shist;
    int local;               /* to the game server in the game (nex_local) */
    int tunnel;              /* through the tunnel: its stream there is tcid's */
    u32 tcid;
    int await;               /* (auto) its thread waits for a server's announcement first (via_stream 2) */
} Stream;
#define STREAMS 16
static Stream streams[STREAMS];
static SRWLOCK stream_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE stream_change = CONDITION_VARIABLE_INIT;
static u32 stream_gen;

/* ---- rollback (SSBU_RB): a stream through a savestate's load ---------------------------------------
 * A load puts the game's memory back as it was at a save, NEX's state with it: what it read from a stream
 * since is forgotten, and what it sent since it will send again. The stream itself can't go back, so it is
 * the stream's ends that are made to agree: the bytes the game read after the save are put back in front of
 * what is waiting (it reads them again), and the bytes it sends again are left out as long as they are the
 * ones it had sent (once they differ, the rest goes: the lobby's NEX server then sees a packet twice, which
 * it takes as a repeat). Kept only once savestates are taken (online_rb_save), HIST bytes a stream. */
#define HIST (256u << 10)
static int rb_keep;
static long long rb_back_bytes, rb_resent_left_out, rb_resend_differ;
static void hist_put(u8 **ring, u64 at, const u8 *data, u64 n) {
    if (!*ring && !(*ring = malloc(HIST))) return;
    for (u64 i = 0; i < n; i++) (*ring)[(at + i) % HIST] = data[i];
}

static Stream *stream_of(i32 fd) {
    for (int i = 0; i < STREAMS; i++)
        if (streams[i].fd == fd) return &streams[i];
    return NULL;
}

static void changed(void) {
    WakeAllConditionVariable(&stream_change);
    net_wake();
}

/* ---- the game server in the game (net_nex.h) ----------------------------------------------------------
 * One server, its calls under nex_lock (taken before stream_lock, never inside it). What it sends to a stream goes
 * into the stream's buffer, as the lobby's bytes would; its datagrams to this player's sockets. */
static SRWLOCK nex_lock = SRWLOCK_INIT;
static NexServer *nex_srv;
static int nex_woke;
static volatile int serving;   /* (SSBU_NEX_SERVE) the room's games' TCP listener is up: online_serve_start */
static int serve_queue(u32 ip, u16 port, u16 sport, const u8 *data, size_t n);
enum { TUN_MODE_NONE, TUN_MODE_SERVER, TUN_MODE_CLIENT };
static volatile LONG tunnel_mode;   /* (the tunnel) serving through the relay, or reaching such a server; set by its thread */
static int tunnel_queue(u32 ip, u16 port, u16 sport, const u8 *data, size_t n);
static void tunnel_dgram_back(u32 ip, u16 port, u32 src_ip, u16 sport, const u8 *data, size_t n);
static int tunnel_dgram(u32 src_ip, u16 sport, u32 dst, u16 dport, const void *data, u32 len);
static void nex_stream_out(void *ctx, u32 ip, u16 port, u16 sport, const u8 *data, size_t n) {
    (void)ctx;
    int found = 0;
    AcquireSRWLockExclusive(&stream_lock);
    for (int i = 0; i < STREAMS; i++) {
        Stream *st = &streams[i];
        if (!st->fd || !st->local || st->vip != ip || st->vport != port || st->dport != sport || st->eof) continue;
        found = 1;
        if (st->len + n > (16u << 20)) { st->eof = 1; nex_woke = 1; break; }   /* (a game that does not read: the stream ends) */
        if (st->len + n > st->cap) {
            u32 cap = st->cap ? st->cap : 65536;
            while (cap < st->len + n) cap *= 2;
            u8 *b = realloc(st->buf, cap);
            if (!b) { st->eof = 1; break; }
            st->buf = b;
            st->cap = cap;
        }
        memcpy(st->buf + st->len, data, n);
        st->len += (u32)n;
        nex_woke = 1;
        break;
    }
    ReleaseSRWLockExclusive(&stream_lock);
    if (!found && tunnel_mode == TUN_MODE_SERVER && tunnel_queue(ip, port, sport, data, n)) return;   /* (a member's, through the relay) */
    if (!found && serving) serve_queue(ip, port, sport, data, n);   /* (another game of the room's: its TCP connection) */
}
static void nex_datagram_out(void *ctx, u32 ip, u16 port, u32 src_ip, u16 sport, const u8 *data, size_t n) {
    (void)ctx;
    /* (serving the room) to another member's address: relay DATA to its game; to this game's own, its sockets, as before */
    if (serving && ip != net_local_ip() && net_relay_deliver(src_ip, sport, ip, port, data, (u32)n)) return;
    if (tunnel_mode == TUN_MODE_SERVER && ip != net_local_ip()) { tunnel_dgram_back(ip, port, src_ip, sport, data, n); return; }
    vsock_deliver(src_ip, sport, ip, port, data, (u32)n);
}
static const char *nex_part_of(void *ctx, u32 ip) {   /* (who may meet: game build, lobby code, simulation version, mods) */
    static char part[64];
    (void)ctx; (void)ip;
    if (!part[0]) net_part_key(part, sizeof part);
    return part;
}
/* The players' fighter records (their GSP, DataStore 82 / 84) in nex_powers.bin beside the save folder, as
 * netplay_id.txt: the game asks for them at each login and shows the GSP they hold. */
static void nex_powers_path(char *path, size_t n) {
    const char *root = getenv("SSBU_DATA_ROOT");
    if (root) snprintf(path, n, "%s/nex_powers.bin", root);
    else snprintf(path, n, "%s/../../nex_powers.bin", rt_data_dir);
}
static void nex_powers_load(NexServer *ns) {
    char path[1024];
    nex_powers_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    static u8 buf[NEX_POWER_ENTRY * 4096];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    nex_server_set_powers(ns, buf, n);
}
static void nex_powers_changed(void *ctx) {   /* (under nex_lock) */
    (void)ctx;
    size_t n;
    const u8 *d = nex_server_powers(nex_srv, &n);
    char path[1024], tmp[1040];
    nex_powers_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    int ok = fwrite(d, 1, n, f) == n;
    ok &= fclose(f) == 0;
    if (ok) MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
}
static void nex_log_line(void *ctx, int level, const char *line) { (void)ctx; (void)level; if (net_log()) fprintf(stderr, "[nex] %s\n", line); }
static NexServer *nex_enter(void);
static void nex_leave(void);
/* The server's clock, four times a second: without it the server ticks only when the game sends it something, and
 * a push it has timed (the tourney's next round, 1.5 s after a status) waited for the game's next keep-alive, ~10 s
 * (2026-12-15, run AH). */
static DWORD WINAPI nex_pulse(LPVOID arg) {
    (void)arg;
    for (;;) {
        Sleep(250);
        nex_enter();
        nex_leave();
    }
    return 0;
}
/* the server, under nex_lock, its clock set (NULL: none could be made) */
static NexServer *nex_enter(void) {
    AcquireSRWLockExclusive(&nex_lock);
    if (!nex_srv) {
        NexIo io = {NULL, nex_stream_out, nex_datagram_out, nex_part_of, nex_log_line, NULL, NULL, nex_powers_changed};
        nex_srv = nex_server_new(&io, nex_store_local(), net_log());
        /* No idle timeout: the only connections are this game's own, which end when it closes its stream
         * (online_stream_close). The game paces its keep-alive pings on its own clock, which in a rollback fight is
         * the fixed clock (kernel.c rt_ticks: one 60 Hz frame a logic frame, set back by every load): with a slow
         * link it falls far behind the wall clock (2026-11-11, SSBU_NET_SIM=130,1,15 at 24 fps shown: 431 logic
         * frames, 7 s of the game's time, in 40 s), and tools/nex's 40 s without a packet closed a live connection
         * in the middle of a fight (error 2306-0332). */
        if (nex_srv) nex_server_set_idle_timeout(nex_srv, 0);
        if (nex_srv) nex_powers_load(nex_srv);
        if (net_log()) fprintf(stderr, "[online] the game server is in the game (%s)\n", serving ? "SSBU_NEX_SERVE: serving the room"
                                                                              : nex_serve_wanted() && !net_hosting() ? "SSBU_NEX_SERVE: serving the room through its relay"
                                                                              : nex_serve_wanted() ? "SSBU_NEX_SERVE, but not serving the room: no TCP listener"
                                                                              : "SSBU_NEX_LOCAL");
        if (nex_srv) CloseHandle(CreateThread(NULL, 0, nex_pulse, NULL, 0, NULL));
    }
    if (nex_srv) {
        static u64 ticked;
        u64 now = GetTickCount64();
        nex_server_set_now(nex_srv, (double)now / 1000.0);
        if (now - ticked >= 250) {
            ticked = now;
            nex_server_tick(nex_srv, (double)now / 1000.0);   /* (idle connections, old rounds) */
        }
    }
    nex_woke = 0;
    return nex_srv;
}
static void nex_leave(void) {
    int woke = nex_woke;
    nex_woke = 0;
    ReleaseSRWLockExclusive(&nex_lock);
    if (woke) changed();
}
/* (hle_net.c's sendto) A datagram for the game server's addresses while it is in the game: answered here. */
int online_nex_datagram(u32 src_ip, u16 sport, u32 dst, u16 dport, const void *data, u32 len) {
    if ((dst & 0xFFFF) != 0x0001 && (dst & 0xFFFF) != 0xFFFE) return 0;   /* (every datagram of the game comes here: the rest at once) */
    u32 server = online_ip();
    if (!server || (dst != server && dst != ((server & 0xFFFF0000u) | 0xFFFE))) return 0;
    if (!nex_local()) return tunnel_dgram(src_ip, sport, dst, dport, data, len);   /* (SSBU_NEX_VIA=room: to the server member) */
    NexServer *s = nex_enter();
    if (s) nex_datagram(s, src_ip, sport, dport, dst == server ? NEX_HOST : NEX_NAT_SECOND, data, len);
    nex_leave();
    return 1;
}

/* ---- serving the room (SSBU_NEX_SERVE=1 with SSBU_NET_HOST=1) ------------------------------------------------------
 * The host's game server, for the room's other games. Each of their NEX streams is a TCP connection to the relay's
 * address and port (stream_thread, on their side), which starts with the 16-byte "SSBUNEX1" header: it is taken when
 * the relay knows that address as a member of the room at the connection's IPv4 address (net_relay_member_ok), and its
 * bytes go to nex_stream_open / nex_stream_bytes / nex_stream_closed under nex_lock, as this game's own do. What the
 * server answers on it (nex_stream_out) is queued in its Remote, under nex_lock; a writer thread a connection sends it
 * outside every lock, so a slow player never stalls the server. A member the relay drops (LEAVE, silent 10 s, a new
 * game from its place) has its streams closed (online_serve_drop): the server's own leave then runs, as when a game
 * closes them - there is no idle timeout (nex_enter). Locks: nex_lock, then remote_lock (never the other way, never with
 * stream_lock); net_relay.c's relay_rooms_lock comes after nex_lock and is never held while it calls here. */
#define REMOTES 64                  /* streams at once (two a game: 60000 and 60001; was 32, a 24-member room 2026-12-29) */
#define SERVE_CONNS 72              /* connections being read at once, before and after their header */
#define SERVE_HEAD_MS 10000         /* (a connection that says nothing holds no thread for long) */
#define SERVE_QUEUE_MAX (16u << 20) /* (a game that does not read: its stream ends, as nex_stream_out's local one) */
#define SERVE_SEND_MS 30000         /* a send that moves nothing for this long: the game does not read (its stream ends) */
#define SERVE_POLL_MS 1000          /* the reader looks at its slot this often between bytes (see serve_conn's loop) */
#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif
typedef struct Remote {
    int used, refs;          /* refs: its reader (serve_conn) and its writer (serve_writer); the last one frees it */
    int open;                /* the server holds its stream: changed under nex_lock and remote_lock both */
    int dead;                /* the writer stops (the stream is over) */
    SOCKET s;
    u32 vip, peer;
    u16 vport, dport, peer_port;
    u8 *q;                   /* what the server answered, not sent yet */
    u32 qlen, qcap;
} Remote;
static Remote remotes[REMOTES];
static SRWLOCK remote_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE remote_change = CONDITION_VARIABLE_INIT;
static int serve_conns;      /* (remote_lock) connections being read */
static SOCKET serve_sock = INVALID_SOCKET;

static void ip_text(char out[16], u32 ip) { snprintf(out, 16, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255); }

/* (nex_stream_out, under nex_lock) n bytes for a room member's stream: 1 if there is one */
static int serve_queue(u32 ip, u16 port, u16 sport, const u8 *data, size_t n) {
    int found = 0;
    AcquireSRWLockExclusive(&remote_lock);
    for (int k = 0; k < REMOTES && !found; k++) {
        Remote *r = &remotes[k];
        if (!r->used || !r->open || r->dead || r->vip != ip || r->vport != port || r->dport != sport) continue;
        found = 1;
        if (r->qlen + n > SERVE_QUEUE_MAX) {   /* (the reader sees dead within SERVE_POLL_MS and closes the stream) */
            char who[16];
            ip_text(who, ip);
            fprintf(stderr, "[online] serving the room: %s's stream to port %u does not read: closed\n", who, sport);
            r->dead = 1;
            shutdown(r->s, SD_BOTH);
            break;
        }
        if (r->qlen + n > r->qcap) {
            u32 cap = r->qcap ? r->qcap : 65536;
            while (cap < r->qlen + n) cap *= 2;
            u8 *b = realloc(r->q, cap);
            if (!b) { r->dead = 1; shutdown(r->s, SD_BOTH); break; }
            r->q = b;
            r->qcap = cap;
        }
        memcpy(r->q + r->qlen, data, n);
        r->qlen += (u32)n;
    }
    if (found) WakeAllConditionVariable(&remote_change);
    ReleaseSRWLockExclusive(&remote_lock);
    return found;
}

static void serve_release(int k) {   /* (its reader or its writer is done with it) */
    Remote *r = &remotes[k];
    SOCKET s = INVALID_SOCKET;
    u8 *q = NULL;
    AcquireSRWLockExclusive(&remote_lock);
    if (--r->refs == 0) {
        s = r->s;
        q = r->q;
        memset(r, 0, sizeof *r);
        r->s = INVALID_SOCKET;
    }
    ReleaseSRWLockExclusive(&remote_lock);
    if (s != INVALID_SOCKET) closesocket(s);
    free(q);
}

static DWORD WINAPI serve_writer(LPVOID arg) {
    int k = (int)(intptr_t)arg;
    Remote *r = &remotes[k];
    AcquireSRWLockExclusive(&remote_lock);
    for (;;) {
        while (!r->qlen && !r->dead) SleepConditionVariableSRW(&remote_change, &remote_lock, INFINITE, 0);
        if (r->dead) break;
        u8 *b = r->q;
        u32 n = r->qlen, at = 0;
        SOCKET s = r->s;
        r->q = NULL;
        r->qlen = r->qcap = 0;
        ReleaseSRWLockExclusive(&remote_lock);
        while (at < n) {   /* (blocking: everything goes, in order) */
            int m = send(s, (const char *)b + at, n - at > 0x10000 ? 0x10000 : (int)(n - at), SEND_FLAGS);
            if (m <= 0) break;
            at += (u32)m;
        }
        free(b);
        AcquireSRWLockExclusive(&remote_lock);
        if (at < n) { r->dead = 1; shutdown(s, SD_BOTH); }   /* (failed or SERVE_SEND_MS stuck: the reader sees dead and closes the stream) */
    }
    ReleaseSRWLockExclusive(&remote_lock);
    serve_release(k);
    return 0;
}

static void serve_conn_done(void) {
    AcquireSRWLockExclusive(&remote_lock);
    serve_conns--;
    ReleaseSRWLockExclusive(&remote_lock);
}

static int recv_all(SOCKET s, u8 *p, int n) {
    for (int got = 0; got < n;) {
        int m = recv(s, (char *)p + got, n - got, 0);
        if (m <= 0) return 0;
        got += m;
    }
    return 1;
}

static void sock_timeout(SOCKET s, int opt, int ms) {   /* (SO_RCVTIMEO / SO_SNDTIMEO; 0: none) */
#ifdef _WIN32
    DWORD t = (DWORD)ms;
#else
    struct timeval t = {ms / 1000, ms % 1000 * 1000};
#endif
    setsockopt(s, SOL_SOCKET, opt, (const char *)&t, sizeof t);
}
static void recv_timeout(SOCKET s, int ms) { sock_timeout(s, SO_RCVTIMEO, ms); }

/* 1: s has bytes (or its end, or an error: recv says which) within ms; 0: not yet. */
static int wait_readable(SOCKET s, int ms) {
#ifdef _WIN32
    fd_set r;
    FD_ZERO(&r);
    FD_SET(s, &r);
    struct timeval tv = {ms / 1000, ms % 1000 * 1000};
    return select(0, &r, NULL, NULL, &tv) != 0;   /* (SOCKET_ERROR too: the recv then fails and ends the loop) */
#else
    struct pollfd p = {s, POLLIN, 0};
    int n = poll(&p, 1, ms);
    return n > 0 || (n < 0 && errno != EINTR);
#endif
}

typedef struct ServeConn { SOCKET s; u32 peer; u16 peer_port; } ServeConn;

/* One connection from a room member: its header, then its bytes to the server until it ends. */
static DWORD WINAPI serve_conn(LPVOID arg) {
    ServeConn c = *(ServeConn *)arg;
    free(arg);
    char peer[16], who[16];
    ip_text(peer, c.peer);
    u8 head[16] = {0};
    recv_timeout(c.s, SERVE_HEAD_MS);
    int ok = recv_all(c.s, head, sizeof head) && !memcmp(head, "SSBUNEX1", 8);
    recv_timeout(c.s, 0);
    u32 vip = ok ? (u32)head[8] << 24 | (u32)head[9] << 16 | (u32)head[10] << 8 | head[11] : 0;
    u16 vport = (u16)(head[12] << 8 | head[13]), dport = (u16)(head[14] << 8 | head[15]);
    ip_text(who, vip);
    int k = -1;
    const char *why = !ok ? "no SSBUNEX1 header" : vip == net_local_ip() ? "that is this game's own address (its streams are in the game)"
                    : !net_relay_member_ok(vip, c.peer) ? "not a member of the room from that address" : NULL;
    if (!why) {
        int one = 1;
        setsockopt(c.s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        /* (2026-12 review) Winsock does not promise that another thread's shutdown() ends a send or recv already
         * blocked on the socket (Linux does, so the loopback test could not show it). So nothing here waits on one:
         * a send that moves nothing for SERVE_SEND_MS fails (the writer marks the slot dead), the reader waits for
         * bytes SERVE_POLL_MS at a time and looks at its slot in between, and keep-alive notices a PC that is gone. */
        sock_timeout(c.s, SO_SNDTIMEO, SERVE_SEND_MS);
        setsockopt(c.s, SOL_SOCKET, SO_KEEPALIVE, (const char *)&one, sizeof one);
        NexServer *ns = nex_enter();
        AcquireSRWLockExclusive(&remote_lock);
        for (int i = 0; i < REMOTES && k < 0; i++)
            if (!remotes[i].used) k = i;
        if (k >= 0) {   /* (the socket is the slot's from here: serve_release closes it) */
            Remote *r = &remotes[k];
            memset(r, 0, sizeof *r);
            r->used = 1; r->refs = 1; r->open = 1;
            r->s = c.s;
            r->vip = vip; r->vport = vport; r->dport = dport;
            r->peer = c.peer; r->peer_port = c.peer_port;
        }
        ReleaseSRWLockExclusive(&remote_lock);
        /* (2026-12 review) The membership again, now that the slot is open and under nex_lock: the relay may have
         * dropped vip since the check above. drop_member takes it out of rooms[] before its hook (online_serve_drop)
         * looks for open slots, and the hook waits for nex_lock - so either this check fails, or the hook finds this
         * slot and closes the stream after it opened. Without it, a stream opened for a player already gone would
         * never close (no idle timeout): a ghost login, and its vip handed to the next one to join. (Lock order:
         * nex_lock, then relay_rooms_lock - allowed; remote_lock is not held.) */
        int member = k >= 0 && net_relay_member_ok(vip, c.peer);
        int opened = ns && member && nex_stream_open(ns, vip, vport, dport);
        if (!opened && k >= 0) {
            AcquireSRWLockExclusive(&remote_lock);
            remotes[k].open = 0;
            ReleaseSRWLockExclusive(&remote_lock);
        }
        nex_leave();
        why = !ns ? "no game server" : k < 0 ? "too many streams" : !member ? "not a member of the room from that address"
            : !opened ? "the server holds that stream already" : NULL;
        if (!why) {
            AcquireSRWLockExclusive(&remote_lock);
            remotes[k].refs++;   /* (the writer's) */
            ReleaseSRWLockExclusive(&remote_lock);
            HANDLE t = CreateThread(NULL, 0, serve_writer, (LPVOID)(intptr_t)k, 0, NULL);
            if (t) CloseHandle(t);
            else { serve_release(k); why = "no writer thread"; }
            if (why) {   /* (opened: the server lets go of it again) */
                ns = nex_enter();
                AcquireSRWLockExclusive(&remote_lock);
                remotes[k].open = 0;
                ReleaseSRWLockExclusive(&remote_lock);
                if (ns) nex_stream_closed(ns, vip, vport, dport);
                nex_leave();
            }
        }
    }
    if (why) {
        if (ok) fprintf(stderr, "[online] serving the room: refused a stream from %s:%u (as %s:%u to port %u): %s\n", peer, c.peer_port,
                        who, vport, dport, why);
        else fprintf(stderr, "[online] serving the room: refused a connection from %s:%u: %s\n", peer, c.peer_port, why);
        if (k >= 0) serve_release(k);
        else closesocket(c.s);
        serve_conn_done();
        return 0;
    }
    fprintf(stderr, "[online] serving the room: stream from %s:%u (%s:%u) to port %u accepted\n", peer, c.peer_port, who, vport, dport);
    const char *end;
    char chunk[16384];
    for (;;) {
        if (!wait_readable(c.s, SERVE_POLL_MS)) {   /* (nothing yet: is the stream still on?) */
            AcquireSRWLockShared(&remote_lock);
            int open = remotes[k].open, dead = remotes[k].dead;
            ReleaseSRWLockShared(&remote_lock);
            if (!open) { end = "the relay dropped the player"; break; }
            if (dead) { end = "its answers could not be sent"; break; }
            continue;
        }
        int n = recv(c.s, chunk, sizeof chunk, 0);
        if (n <= 0) { end = n < 0 ? "error" : "end of stream"; break; }
        NexServer *ns = nex_enter();
        int open = remotes[k].open;   /* (open changes under nex_lock too, which this holds) */
        int fine = open && ns && nex_stream_bytes(ns, vip, vport, dport, (const u8 *)chunk, (size_t)n);
        nex_leave();
        if (!open) { end = "the relay dropped the player"; break; }
        if (!fine) { end = "not NEX"; break; }
    }
    NexServer *ns = nex_enter();
    AcquireSRWLockExclusive(&remote_lock);
    int was_open = remotes[k].open;
    remotes[k].open = 0;
    remotes[k].dead = 1;
    shutdown(c.s, SD_BOTH);   /* (the writer's send ends) */
    WakeAllConditionVariable(&remote_change);
    ReleaseSRWLockExclusive(&remote_lock);
    if (was_open && ns) nex_stream_closed(ns, vip, vport, dport);   /* (the others of its gathering are told) */
    nex_leave();
    if (!was_open) end = "the player left the room";   /* (online_serve_drop let go of it: its shutdown ended the recv) */
    fprintf(stderr, "[online] serving the room: stream from %s (%s:%u) to port %u closed (%s)\n", peer, who, vport, dport, end);
    serve_release(k);
    serve_conn_done();
    return 0;
}

static DWORD WINAPI serve_accept(LPVOID arg) {
    (void)arg;
    for (;;) {
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        SOCKET s = accept(serve_sock, (struct sockaddr *)&from, &len);
        if (s == INVALID_SOCKET) { Sleep(100); continue; }
        AcquireSRWLockExclusive(&remote_lock);
        int room = serve_conns < SERVE_CONNS;
        if (room) serve_conns++;
        ReleaseSRWLockExclusive(&remote_lock);
        ServeConn *c = room ? malloc(sizeof *c) : NULL;
        HANDLE t = NULL;
        if (c) {
            c->s = s;
            c->peer = ntohl(from.sin_addr.s_addr);
            c->peer_port = ntohs(from.sin_port);
            t = CreateThread(NULL, 0, serve_conn, c, 0, NULL);
        }
        if (t) { CloseHandle(t); continue; }
        char peer[16];
        ip_text(peer, ntohl(from.sin_addr.s_addr));
        fprintf(stderr, "[online] serving the room: refused a connection from %s:%u: %s\n", peer, ntohs(from.sin_port),
                room ? "no thread for it" : "too many connections");
        free(c);
        closesocket(s);
        if (room) serve_conn_done();
    }
    return 0;
}

/* (net_relay.c, the relay just up: start()) The listener, on the relay's address and port, when this game serves its
 * room. Nothing here takes nex_lock: start() is still running, and a thread under nex_lock may be waiting for it
 * (net_local_ip). The server itself is made by the first nex_enter, this game's or a member's. */
static void online_serve_start(u16 port, const char *bind_ip) {
    if (serving || !nex_serve_wanted() || !net_hosting()) return;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (bind_ip && *bind_ip) inet_pton(AF_INET, bind_ip, &a.sin_addr);
#ifndef _WIN32
    int one = 1;   /* (a restart within TIME_WAIT's minutes; on Windows the option would let another program take the port) */
    if (s != INVALID_SOCKET) setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
    if (s == INVALID_SOCKET || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 16)) {
        fprintf(stderr, "[online] SSBU_NEX_SERVE: cannot listen on TCP port %u (in use?): the room's other games will not reach the game server\n", port);
        if (s != INVALID_SOCKET) closesocket(s);
        return;
    }
    serve_sock = s;
    serving = 1;   /* (before the first connection) */
    HANDLE t = CreateThread(NULL, 0, serve_accept, NULL, 0, NULL);
    if (!t) {
        serving = 0;
        closesocket(s);
        serve_sock = INVALID_SOCKET;
        fprintf(stderr, "[online] SSBU_NEX_SERVE: no thread for the TCP listener: not serving the room\n");
        return;
    }
    CloseHandle(t);
    fprintf(stderr, "[online] serving the game server to the room on TCP port %u%s%s\n", port, bind_ip && *bind_ip ? " at " : "",
            bind_ip && *bind_ip ? bind_ip : "");
}

/* (net_relay.c's drop_member, the relay thread, no relay lock held) vip left the room or went silent: its streams close,
 * and the server lets go of them now (the readers see them closed, and stop). */
static void online_serve_drop(u32 vip) {
    if (!serving) return;
    int any = 0;
    AcquireSRWLockShared(&remote_lock);   /* (none: the server is not made for nothing) */
    for (int k = 0; k < REMOTES && !any; k++) any = remotes[k].used && remotes[k].open && remotes[k].vip == vip;
    ReleaseSRWLockShared(&remote_lock);
    if (!any) return;
    struct { u16 vport, dport; } gone[REMOTES];
    int n = 0;
    NexServer *ns = nex_enter();
    AcquireSRWLockExclusive(&remote_lock);
    for (int k = 0; k < REMOTES; k++) {
        Remote *r = &remotes[k];
        if (!r->used || !r->open || r->vip != vip) continue;
        r->open = 0;
        r->dead = 1;
        shutdown(r->s, SD_BOTH);
        gone[n].vport = r->vport;
        gone[n].dport = r->dport;
        n++;
    }
    if (n) WakeAllConditionVariable(&remote_change);
    ReleaseSRWLockExclusive(&remote_lock);
    for (int i = 0; i < n && ns; i++) nex_stream_closed(ns, vip, gone[i].vport, gone[i].dport);
    nex_leave();
    char who[16];
    ip_text(who, vip);
    if (n) fprintf(stderr, "[online] serving the room: %s left the room: %d stream%s closed\n", who, n, n == 1 ? "" : "s");
}

/* (net_relay.c's T_DATA, the relay thread) a member's datagram to 10.13.0.1 / 10.13.255.254 */
static int serve_datagram(u32 src_ip, u16 sport, u32 dst, u16 dport, const void *data, u32 len) {
    return serving && online_nex_datagram(src_ip, sport, dst, dport, data, len);
}

/* (before main: the relay calls these from start() on) */
static void tunnel_sink(u32 src, const void *data, u32 len);
static void tunnel_start(void);
__attribute__((constructor)) static void serve_register(void) {
    static const NetServeHooks hooks = {online_serve_start, serve_datagram, online_serve_drop};
    net_relay_serve(&hooks);
    /* (the tunnel, always: its thread works out whether it applies - a private room's relay - and lets go if not) */
    net_nex_sink(tunnel_sink, tunnel_start);
}

/* ---- the tunnel: serving through a plain relay, and reaching such a server -------------------------------------------
 * SSBU_NEX_SERVE=1 on a game that joins a relay (not hosting): this game runs the game server (nex_local, as the host
 * serving its room does) and serves it to the room's other members through the tunnel ("serving through the relay"):
 * it announces itself to each member every second, takes their OPENs into nex_stream_open, their bytes into
 * nex_stream_bytes, their datagrams to the server's addresses into nex_datagram, and sends back the server's output
 * (nex_stream_out) and datagrams (nex_datagram_out, DGRAM_BACK). A member that leaves the room (net_room_members, once
 * a second) has its streams closed in the server: there is no idle timeout (nex_enter), a ghost login otherwise.
 * The others, in a private room's relay (not a lobby), listen for those announcements (sending nothing): a stream to the
 * server's address goes through the tunnel to the lowest member announcing one, once one is heard (a stream asked for
 * within TUN_AWAIT_MS of joining waits that long for one); none heard, to the relay's address as before. Their
 * datagrams to the server (and to x.x.255.254) go as DGRAM once a stream went through the tunnel. Each stream is
 * decided when it opens (an announcement heard later counts for the next); once one was heard, every later stream goes
 * through the tunnel for the rest of the game, waiting TUN_FIND_MS for a server gone quiet. SSBU_NEX_VIA=room: always the tunnel (a
 * stream waits TUN_FIND_MS for a server), SSBU_NEX_VIA=off (or 0): never. A lobby, or SSBU_NEX_SERVE while hosting:
 * nothing here runs.
 * One thread does it all (tunnel_thread): the netplay client's thread only queues what comes (tunnel_sink). Locks:
 * nex_lock, then tunnel_lock, then tq_lock - never another way; the thread, serving, takes nex_lock first for each
 * round. stream_lock is never held with tunnel_lock (one is let go before the other is taken). */
#define TQ_N 512                 /* packets waiting for the thread */
#define TQ_BYTES 1500            /* (a SEG is 1214; a datagram bigger than an MTU is not the NAT check's) */
static void tunnel_send(void *ctx, u32 to, const u8 *pkt, u32 len) {
    (void)ctx;
    net_send(net_local_ip(), NET_NEX_PORT, to, NET_NEX_PORT, pkt, len);
}
static Tun tun = {.send = tunnel_send};   /* tunnel_lock */
static SRWLOCK tunnel_lock = SRWLOCK_INIT;
static volatile u32 tunnel_server;      /* (client) tun.peer, read without the lock */
static volatile LONG tunnel_started;
typedef struct TunPacket { u32 src, len; u8 data[TQ_BYTES]; } TunPacket;
static TunPacket tq[TQ_N];
static unsigned tq_head, tq_tail;
static int tq_poke;
static long long tq_dropped;
static SRWLOCK tq_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE tq_wake = CONDITION_VARIABLE_INIT;

/* SSBU_NEX_VIA: unset (or anything else), auto; "room", the tunnel always; "off" or "0", never. */
enum { VIA_AUTO, VIA_ROOM, VIA_OFF };
static int via_setting(void) {
    static volatile LONG asked = -1;
    if (asked < 0) {
        const char *v = getenv("SSBU_NEX_VIA");
        InterlockedExchange(&asked, !v || !*v ? VIA_AUTO : !strcmp(v, "room") ? VIA_ROOM : !strcmp(v, "off") || !strcmp(v, "0") ? VIA_OFF : VIA_AUTO);
    }
    return (int)asked;
}
/* This game's streams to the server may go through the tunnel: a private room's relay, not SSBU_NEX_VIA=off (never with
 * the server in the game). */
static int via_room(void) { return via_setting() != VIA_OFF && private_room() && !nex_local(); }
#define TUN_AWAIT_MS 3000   /* (auto) a stream asked for this soon after the tunnel began to listen waits for a server */
static volatile u64 tunnel_listen_at;   /* (client) when its thread began to listen; 0 not yet */
static volatile LONG tunnel_used;       /* (client) a stream went through the tunnel: datagrams to the server go too */
static volatile LONG tunnel_heard;      /* (client) a member announced a server once: for the rest of the game, its room has
                                           a Tourney (an announcing gap - a hitch, lost packets - closes nothing) */
static volatile LONG tunnel_told;       /* (auto) "no room member announced" said once; later ones with SSBU_NET_LOG */
/* (online_stream_connect) This stream: 0 to the relay's address (as before), 1 through the tunnel, 2 (auto) through the
 * tunnel if a server announces within TUN_AWAIT_MS of listening (stream_thread waits for it). */
static int via_stream(void) {
    if (!via_room()) return 0;
    if (via_setting() == VIA_ROOM || tunnel_server || tunnel_heard) return 1;   /* (heard once: tun_open waits TUN_FIND_MS for it) */
    u64 at = tunnel_listen_at;
    return !at || GetTickCount64() - at < TUN_AWAIT_MS ? 2 : 0;
}
/* (net.h; hle_online_elite.c's Lua hook, on each of the menu scripts' calls: cheap) A Tourney server is there: this game
 * serves its private room (SSBU_NEX_SERVE), or a member of its private room announced one (once is enough: tunnel_heard).
 * Never on a room's host that does not serve: its streams have no relay address to go to (online_server). */
int online_tourney_reachable(void) {
    static volatile LONG serve = -1;
    if (serve < 0) {
        const char *v = getenv("SSBU_NEX_SERVE");
        InterlockedExchange(&serve, v && *v && atoi(v) != 0);
    }
    if (tunnel_heard) return !net_hosting();
    return serve && (net_hosting() || (net_relay_client() && private_room()));   /* (nex_serve_wanted, its variable read once) */
}
/* SSBU_NEX_SERVE=1 on a relay client: serving through the relay (hosting, the TCP listener serves instead). */
static int room_serving(void) { return nex_serve_wanted() && !net_hosting(); }

static void tunnel_poke(void) {
    AcquireSRWLockExclusive(&tq_lock);
    tq_poke = 1;
    WakeAllConditionVariable(&tq_wake);
    ReleaseSRWLockExclusive(&tq_lock);
}

/* (the netplay client's thread, net_relay.c's nex_take) A packet to NET_NEX_PORT: queued for the thread, nothing more
 * (a server answer to this game's datagram goes to its socket at once, as the relay's DATA would). */
static void tunnel_sink(u32 src, const void *data, u32 len) {
    const u8 *p = data;
    if (len < 3 || p[0] != 'T') return;
    if (p[1] == TT_DGRAM_BACK) {
        if (tunnel_mode == TUN_MODE_CLIENT && len >= 10 && src && src == tunnel_server)
            vsock_deliver(tun_get32(p + 2), tun_get16(p + 6), net_local_ip(), tun_get16(p + 8), p + 10, len - 10);
        return;
    }
    AcquireSRWLockExclusive(&tq_lock);
    if (len <= TQ_BYTES && tq_tail - tq_head < TQ_N) {
        TunPacket *q = &tq[tq_tail++ % TQ_N];
        q->src = src;
        q->len = len;
        memcpy(q->data, p, len);
        WakeAllConditionVariable(&tq_wake);
    } else tq_dropped++;
    ReleaseSRWLockExclusive(&tq_lock);
}

/* (nex_stream_out, under nex_lock) The server's output for a member's tunnel stream: 1 if there is one. */
static int tunnel_queue(u32 ip, u16 port, u16 sport, const u8 *data, size_t n) {
    AcquireSRWLockExclusive(&tunnel_lock);
    int k = tun_find_open(&tun, ip, port, sport);
    if (k >= 0) tun_write(&tun, k, data, n);   /* (16 MiB not taken: RESET, and an END closes it in the server) */
    ReleaseSRWLockExclusive(&tunnel_lock);
    if (k >= 0) tunnel_poke();
    return k >= 0;
}

/* (nex_datagram_out, under nex_lock) The server's answer to a member's datagram: from src_ip:sport (10.13.0.1 or
 * 10.13.255.254) to ip:port, as DGRAM_BACK - a plain relay takes DATA from this game's own address only. */
static void tunnel_dgram_back(u32 ip, u16 port, u32 src_ip, u16 sport, const u8 *data, size_t n) {
    if (n + 10 > 65000) return;
    u8 stack[1600], *b = n + 10 <= sizeof stack ? stack : malloc(n + 10);
    if (!b) return;
    b[0] = 'T'; b[1] = TT_DGRAM_BACK;
    tun_put32(b + 2, src_ip); tun_put16(b + 6, sport); tun_put16(b + 8, port);
    memcpy(b + 10, data, n);
    net_send(net_local_ip(), NET_NEX_PORT, ip, NET_NEX_PORT, b, (u32)(n + 10));
    if (b != stack) free(b);
}

/* (online_nex_datagram, a client) A datagram to the server's addresses: DGRAM to the server member. 0: none known. */
static int tunnel_dgram(u32 src_ip, u16 sport, u32 dst, u16 dport, const void *data, u32 len) {
    u32 server = tunnel_server;
    if (tunnel_mode != TUN_MODE_CLIENT || !server || len + 10 > 65000) return 0;
    if (!tunnel_used && via_setting() != VIA_ROOM) return 0;   /* (auto: Online went to the relay's address, its datagrams too) */
    u8 stack[1600], *b = len + 10 <= sizeof stack ? stack : malloc(len + 10);
    if (!b) return 0;
    b[0] = 'T'; b[1] = TT_DGRAM;
    tun_put32(b + 2, dst); tun_put16(b + 6, sport); tun_put16(b + 8, dport);
    memcpy(b + 10, data, len);
    net_send(src_ip, NET_NEX_PORT, server, NET_NEX_PORT, b, len + 10);
    if (b != stack) free(b);
    return 1;
}

static u32 tunnel_cid(void) {
    static volatile LONG count;
    unsigned int r = 0;
    rand_s(&r);
    return (u32)r ^ (u32)InterlockedIncrement(&count) * 2654435761u ^ (u32)GetTickCount64();
}

/* ---- (tourney v16) the ready list: who in the room has joined the tourney's waiting room ----------------------------
 * The server game (tunnel_members, each second, under nex_lock) sends every member TT_ROSTER: {'T', TT_ROSTER, 1 (its
 * version), u8 players waiting (0: no waiting room: the box goes), u8 expected, u8 joined, u16 seconds to the fill timer
 * (0xffff none), u8 n, n x {u32 member's address, u8 flags: 1 joined, 2 in a running tourney}}. Each game keeps the last
 * (its own too, on the server) and the overlay draws it at the top right (online_tourney_wait_text). An older build
 * drops the type (tun_on_packet takes TT_OPEN .. TT_RESET only). */
#define ROSTER_MAX 64
#define ROSTER_FRESH_MS 3500
static SRWLOCK roster_lock = SRWLOCK_INIT;
static struct { u64 at; int waiting, expected, joined, fallback, n, server; u32 ip[ROSTER_MAX]; u8 fl[ROSTER_MAX]; } roster;
static void roster_take(const u8 *p, u32 len, int server) {
    if (len < 10 || p[2] != 1) return;
    int n = p[9];
    if (n > ROSTER_MAX || 10 + 5u * (u32)n > len) return;
    AcquireSRWLockExclusive(&roster_lock);
    roster.at = GetTickCount64();
    roster.waiting = p[3]; roster.expected = p[4]; roster.joined = p[5]; roster.fallback = p[6] << 8 | p[7]; roster.server = server;
    roster.n = n;
    for (int i = 0; i < n; i++) { roster.ip[i] = tun_get32(p + 10 + 5 * i); roster.fl[i] = p[14 + 5 * i]; }
    ReleaseSRWLockExclusive(&roster_lock);
}
static volatile LONG roster_key;   /* (the organizer's F12, roster_keys) */
int gfx_window_focused(void);   /* (gpu_window.c, linux/window.c, macos/window.m) */
void menu_toast_for(const char *text, unsigned ms);   /* (gpu_menu.c) */
static DWORD WINAPI roster_keys(LPVOID arg) {   /* (the server game only: F12 in its window starts the waiting rooms) */
    (void)arg;
    int was = 0;
    for (;;) {
        Sleep(40);
        int down = gfx_window_focused() && (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
        if (down && !was) InterlockedExchange(&roster_key, 1);
        was = down;
    }
    return 0;
}
static void roster_send(NexServer *ns, const u32 *m, int n) {   /* (tunnel_members: under nex_lock) */
    static LONG keys;
    if (!InterlockedExchange(&keys, 1)) { HANDLE h = CreateThread(NULL, 0, roster_keys, NULL, 0, NULL); if (h) CloseHandle(h); }
    u8 b[10 + 5 * ROSTER_MAX], fl[ROSTER_MAX] = {0};
    if (n > ROSTER_MAX) n = ROSTER_MAX;
    int expected = 0, joined = 0, waiting = 0;
    double fallback = -1;
    if (ns) {
        if (n > 0) nex_t201_room(ns, m, n);
        waiting = nex_t201_wait(ns, m, n, fl, &expected, &joined, &fallback);
        if (InterlockedExchange(&roster_key, 0)) {
            /* (v17) 2 or more: at once. 1 (the organizer alone, or testing): a second F12 within 5 s starts it anyway, as
             * the fill timer would (byes up to the final) */
            static u64 alone_at;
            u64 t = GetTickCount64();
            if (waiting >= 2) { nex_t201_start_now(ns, 2); menu_toast_for("Starting the tourney now (F12)", 4000); alone_at = 0; }
            else if (waiting == 1 && alone_at && t - alone_at < 5000) {
                nex_t201_start_now(ns, 1); menu_toast_for("Starting the tourney with 1 player (F12)", 4000); alone_at = 0;
            } else if (waiting == 1) {
                alone_at = t;
                menu_toast_for("Only 1 player has joined the tourney: press F12 again to start anyway", 5000);
            }
            fprintf(stderr, "[online] tourney: the organizer's F12: %s\n", waiting ? "the waiting room starts now" : "no waiting room (nothing done)");
        }
    }
    int k = waiting ? n : 0;
    b[0] = 'T'; b[1] = TT_ROSTER; b[2] = 1;
    b[3] = (u8)(waiting > 255 ? 255 : waiting); b[4] = (u8)(expected > 255 ? 255 : expected); b[5] = (u8)(joined > 255 ? 255 : joined);
    unsigned f = fallback < 0 ? 0xffffu : fallback > 0xfffe ? 0xfffeu : (unsigned)(fallback + 0.999);
    b[6] = (u8)(f >> 8); b[7] = (u8)f; b[8] = 0; b[9] = (u8)k;
    for (int i = 0; i < k; i++) {
        u32 a = m[i];
        b[10 + 5 * i] = (u8)(a >> 24); b[11 + 5 * i] = (u8)(a >> 16); b[12 + 5 * i] = (u8)(a >> 8); b[13 + 5 * i] = (u8)a; b[14 + 5 * i] = fl[i];
    }
    u32 len = 10 + 5u * (u32)k, me = net_local_ip();
    roster_take(b, len, 1);   /* (this game's own box) */
    net_send(me, NET_NEX_PORT, NET_BROADCAST, NET_NEX_PORT, b, len);
}
/* (net.h) the box's text: "Tourney: 6 / 8 ready", who the room still waits for, and when it starts */
int online_tourney_wait_text(char *out, size_t cap) {
    if (!out || cap < 64) return 0;
    AcquireSRWLockShared(&roster_lock);
    u64 at = roster.at;
    int waiting = roster.waiting, expected = roster.expected, joined = roster.joined, fallback = roster.fallback, n = roster.n, server = roster.server;
    u32 ip[ROSTER_MAX]; u8 fl[ROSTER_MAX];
    memcpy(ip, roster.ip, sizeof ip); memcpy(fl, roster.fl, sizeof fl);
    ReleaseSRWLockShared(&roster_lock);
    if (!at || GetTickCount64() - at > ROSTER_FRESH_MS || !waiting) return 0;
    u32 me = net_local_ip();
    for (int i = 0; i < n; i++) if (ip[i] == me && fl[i] == 2) return 0;   /* (playing in a running tourney: not its box) */
    u32 mip[ROSTER_MAX]; char names[ROSTER_MAX][33];
    int mn = net_room_member_names(mip, names, ROSTER_MAX);
    size_t len = 0;
    if (expected >= 2) len += (size_t)snprintf(out + len, cap - len, "Tourney: %d / %d ready", joined, expected);
    else len += (size_t)snprintf(out + len, cap - len, "Tourney: %d waiting", waiting);
    for (int i = 0, other = 0; i < n && len < cap - 64; i++) {   /* (in another event's waiting room: not counted) */
        if (fl[i] != 3) continue;
        const char *who = "?";
        if (ip[i] == me) who = "you";
        else for (int j = 0; j < mn; j++) if (mip[j] == ip[i] && names[j][0]) { who = names[j]; break; }
        len += (size_t)snprintf(out + len, cap - len, other++ ? ", %s" : "\nOther event (pick the same): %s", who);
    }
    int listed = 0, more = 0, col = 0;
    for (int i = 0; i < n && len < cap - 48; i++) {
        if (fl[i]) continue;
        const char *who = "?";
        if (ip[i] == me) who = "you";
        else for (int j = 0; j < mn; j++) if (mip[j] == ip[i] && names[j][0]) { who = names[j]; break; }
        if (listed >= 8) { more++; continue; }
        size_t w = strlen(who);
        if (!listed) { len += (size_t)snprintf(out + len, cap - len, "\nWaiting for: %s", who); col = 13 + (int)w; }
        else if (col + 2 + (int)w > 34) { len += (size_t)snprintf(out + len, cap - len, ",\n  %s", who); col = 2 + (int)w; }
        else { len += (size_t)snprintf(out + len, cap - len, ", %s", who); col += 2 + (int)w; }
        listed++;
    }
    if (more && len < cap - 24) len += (size_t)snprintf(out + len, cap - len, " +%d more", more);
    int others = 0;
    for (int i = 0; i < n; i++) others += fl[i] == 3;
    if (!listed && !others && expected >= 2 && joined >= expected && len < cap - 32) len += (size_t)snprintf(out + len, cap - len, "\nEveryone's in: starting");
    if (server && len < cap - 24) len += (size_t)snprintf(out + len, cap - len, "\nF12: start now");
    if (fallback != 0xffff && len < cap - 32) snprintf(out + len, cap - len, "\nStarts anyway in %d:%02d", fallback / 60, fallback % 60);
    return 1;
}

/* (serving, the thread, under nex_lock) One packet from a member. */
static void tunnel_packet(NexServer *ns, const TunPacket *q, u64 now) {
    const u8 *p = q->data;
    if (q->len < 3 || p[0] != 'T' || !q->src) return;
    if (p[1] == TT_ROSTER) {   /* (v16: any mode, the server game's ready list; not its own: roster_send keeps that) */
        if (q->src != net_local_ip()) roster_take(p, q->len, 0);
        return;
    }
    if (tunnel_mode == TUN_MODE_SERVER && p[1] == TT_DGRAM) {   /* (mirrors online_nex_datagram) */
        if (q->len < 10 || !ns || q->src == net_local_ip()) return;
        u32 dst = tun_get32(p + 2), server = online_ip();
        u32 to = !server ? 0 : dst == server ? NEX_HOST : dst == ((server & 0xFFFF0000u) | 0xFFFE) ? NEX_NAT_SECOND : 0;
        if (to) nex_datagram(ns, q->src, tun_get16(p + 6), tun_get16(p + 8), to, p + 10, q->len - 10);
        return;
    }
    if (tunnel_mode == TUN_MODE_CLIENT && p[1] == TT_ANNOUNCE) {
        if (p[2] == 1) {
            AcquireSRWLockExclusive(&tunnel_lock);
            tun_heard(&tun, q->src, now);
            ReleaseSRWLockExclusive(&tunnel_lock);
        }
        return;
    }
    AcquireSRWLockExclusive(&tunnel_lock);
    tun_on_packet(&tun, q->src, p, q->len, now);
    ReleaseSRWLockExclusive(&tunnel_lock);
}

/* (serving, the thread, under nex_lock) What the streams' owner - the game server - must hear. */
static void tunnel_server_event(NexServer *ns, const TunEvent *e) {
    char who[16];
    ip_text(who, e->peer);
    int k, ok;
    switch (e->kind) {
    case TE_ACCEPT:
        ok = ns && e->peer != net_local_ip() && nex_stream_open(ns, e->peer, e->vport, e->dport);
        AcquireSRWLockExclusive(&tunnel_lock);
        k = tun_lookup(&tun, e->peer, e->vport, e->dport, e->cid);
        if (k >= 0) tun_accept(&tun, k, ok);
        ReleaseSRWLockExclusive(&tunnel_lock);
        if (k < 0 && ok) { ok = 0; nex_stream_closed(ns, e->peer, e->vport, e->dport); }   /* (cannot be: only this thread frees it) */
        fprintf(stderr, "[nex-tunnel] stream from %s:%u to port %u %s\n", who, e->vport, e->dport,
                ok ? "opened" : !ns ? "refused: no game server" : "refused: the server holds that stream already");
        break;
    case TE_DATA:
        ok = ns && nex_stream_bytes(ns, e->peer, e->vport, e->dport, e->data, e->len);
        if (ok) break;
        if (ns) nex_stream_closed(ns, e->peer, e->vport, e->dport);
        AcquireSRWLockExclusive(&tunnel_lock);
        if ((k = tun_lookup(&tun, e->peer, e->vport, e->dport, e->cid)) >= 0) tun_drop(&tun, k, 1);
        ReleaseSRWLockExclusive(&tunnel_lock);
        fprintf(stderr, "[nex-tunnel] stream from %s:%u to port %u reset: not NEX\n", who, e->vport, e->dport);
        break;
    case TE_EOF:   /* (the member's game closed it) */
        if (ns) nex_stream_closed(ns, e->peer, e->vport, e->dport);
        AcquireSRWLockExclusive(&tunnel_lock);
        if ((k = tun_lookup(&tun, e->peer, e->vport, e->dport, e->cid)) >= 0) tun_drop(&tun, k, 0);
        ReleaseSRWLockExclusive(&tunnel_lock);
        fprintf(stderr, "[nex-tunnel] stream from %s:%u to port %u closed by its game (%u resent)\n", who, e->vport, e->dport, e->retrans);
        break;
    case TE_END:
        if (e->accepted && ns) nex_stream_closed(ns, e->peer, e->vport, e->dport);   /* (the others of its gathering are told) */
        fprintf(stderr, "[nex-tunnel] stream from %s:%u to port %u closed: %s (%u resent)\n", who, e->vport, e->dport, e->why, e->retrans);
        break;
    }
}

/* (a client, the thread) What this game's streams must hear. */
static void tunnel_client_event(const TunEvent *e) {
    AcquireSRWLockExclusive(&stream_lock);
    Stream *st = NULL;
    for (int i = 0; i < STREAMS && !st; i++)
        if (streams[i].fd && streams[i].tunnel && streams[i].tcid == e->cid && streams[i].vport == e->vport && streams[i].dport == e->dport) st = &streams[i];
    i32 fd = st ? st->fd : 0;
    int over = 0;
    if (st) switch (e->kind) {
    case TE_OPENED:
        if (st->state == S_CONNECTING) st->state = S_OPEN;
        break;
    case TE_DATA:
        if (st->eof) break;
        if (st->len + e->len > (16u << 20)) { st->eof = 1; over = 1; break; }   /* (a game that does not read: as nex_stream_out) */
        if (st->len + e->len > st->cap) {
            u32 cap = st->cap ? st->cap : 65536;
            while (cap < st->len + e->len) cap *= 2;
            u8 *b = realloc(st->buf, cap);
            if (!b) { st->eof = 1; over = 1; break; }
            st->buf = b;
            st->cap = cap;
        }
        memcpy(st->buf + st->len, e->data, e->len);
        st->len += e->len;
        break;
    case TE_EOF:
        st->eof = 1;
        break;
    case TE_END:
        if (st->state == S_CONNECTING) { st->state = S_FAILED; st->err = E_CONNREFUSED_; }
        else st->eof = 1;
        break;
    }
    ReleaseSRWLockExclusive(&stream_lock);
    if (st) changed();
    if ((!st && e->kind != TE_END) || over) {   /* (its stream is gone, or cannot take more: the tunnel's goes too) */
        AcquireSRWLockExclusive(&tunnel_lock);
        int k = tun_lookup(&tun, 0, e->vport, e->dport, e->cid);
        if (k >= 0 && over) tun_drop(&tun, k, 1);
        else if (k >= 0) tun_close(&tun, k, GetTickCount64());   /* (online_stream_close between its two locks: what it
                                                                    wrote still goes, then FIN, as it would have) */
        ReleaseSRWLockExclusive(&tunnel_lock);
    }
    char who[16];
    ip_text(who, e->peer);
    if (e->kind == TE_OPENED && fd) fprintf(stderr, "[nex-tunnel] stream %d to port %u: open, through %s\n", fd, e->dport, who);
    if (e->kind == TE_EOF && fd) fprintf(stderr, "[nex-tunnel] stream %d to port %u: the game server closed it (%u resent)\n", fd, e->dport, e->retrans);
    if (e->kind == TE_END) fprintf(stderr, "[nex-tunnel] stream %d to port %u: %s (%u resent)\n", fd, e->dport, e->why, e->retrans);
    if (over) fprintf(stderr, "[nex-tunnel] stream %d to port %u: the game does not read: reset\n", fd, e->dport);
}

static void tunnel_events(NexServer *ns, int mode) {
    for (;;) {
        TunEvent e;
        AcquireSRWLockExclusive(&tunnel_lock);
        int got = tun_event(&tun, &e);
        ReleaseSRWLockExclusive(&tunnel_lock);
        if (!got) break;
        if (mode == TUN_MODE_SERVER) tunnel_server_event(ns, &e);
        else tunnel_client_event(&e);
        free(e.data);
    }
}

/* (serving, the thread, under nex_lock) Each second: ANNOUNCE to each member (unicast: a lobby carries no broadcast to
 * every one), and the streams of members no longer in the room closed. */
static void tunnel_members(void) {
    u32 m[64], me = net_local_ip();
    int n = net_room_members(m, 64);
    static const u8 announce[3] = {'T', TT_ANNOUNCE, 1};
    for (int i = 0; i < n; i++)
        if (m[i] != me) net_send(me, NET_NEX_PORT, m[i], NET_NEX_PORT, announce, sizeof announce);
    net_send(me, NET_NEX_PORT, NET_BROADCAST, NET_NEX_PORT, announce, sizeof announce);   /* (also to the room: a member
                                                                                         whose MEMBERS was lost) */
    roster_send(nex_srv, m, n);   /* (v16: the ready list) */
    if (n <= 0) return;   /* (not joined just now: nobody is taken for gone) */
    u32 gone[TUN_CONNS];
    int ngone = 0;
    AcquireSRWLockExclusive(&tunnel_lock);
    for (int k = 0; k < TUN_CONNS; k++) {
        TunConn *c = &tun.c[k];
        if (!tun_live(c)) continue;
        int in = 0, seen = 0;
        for (int i = 0; i < n && !in; i++) in = m[i] == c->peer;
        for (int i = 0; i < ngone && !seen; i++) seen = gone[i] == c->peer;
        if (!in && !seen) gone[ngone++] = c->peer;
    }
    int closed[TUN_CONNS];
    for (int i = 0; i < ngone; i++) closed[i] = tun_peer_gone(&tun, gone[i]);
    ReleaseSRWLockExclusive(&tunnel_lock);
    for (int i = 0; i < ngone; i++) {
        char who[16];
        ip_text(who, gone[i]);
        fprintf(stderr, "[nex-tunnel] %s left the room: %d stream%s closed\n", who, closed[i], closed[i] == 1 ? "" : "s");
    }
}

static DWORD WINAPI tunnel_thread(LPVOID arg) {
    (void)arg;
    /* (here, not in tunnel_start: nex_local may start the network, and tunnel_start runs inside start(); once joined:
     * a lobby or a private room's relay, private_room) */
    while (!net_local_ip()) Sleep(100);
    int mode = room_serving() ? TUN_MODE_SERVER : via_room() ? TUN_MODE_CLIENT : TUN_MODE_NONE;
    if (mode == TUN_MODE_NONE) {   /* (SSBU_NEX_SERVE while hosting, a lobby, or SSBU_NEX_VIA=off: port NET_NEX_PORT as before) */
        const char *serve = getenv("SSBU_NEX_SERVE");
        int asked = (serve && *serve && atoi(serve) != 0) || via_setting() == VIA_ROOM;
        if (asked && !net_hosting() && !private_room())   /* (what a player who set one of them needs to know) */
            fprintf(stderr, "[nex-tunnel] off: the relay is a lobby, not a private room's relay (SSBU_NEX_SERVE / SSBU_NEX_VIA work in private rooms only)\n");
        else if (via_setting() == VIA_OFF && private_room() && !nex_local()) fprintf(stderr, "[nex-tunnel] off: SSBU_NEX_VIA=off\n");
        net_nex_sink(NULL, NULL);
        return 0;
    }
    AcquireSRWLockExclusive(&tunnel_lock);
    tun.server = mode == TUN_MODE_SERVER;
    ReleaseSRWLockExclusive(&tunnel_lock);
    InterlockedExchange(&tunnel_mode, mode);
    if (mode == TUN_MODE_CLIENT) tunnel_listen_at = GetTickCount64();
    fprintf(stderr, mode == TUN_MODE_SERVER ? "[nex-tunnel] SSBU_NEX_SERVE: serving the game server to the room through its relay (virtual port %u)\n"
                    : via_setting() == VIA_ROOM ? "[nex-tunnel] SSBU_NEX_VIA=room: the game server is the room member that announces one (virtual port %u)\n"
                    : "[nex-tunnel] auto: a private room: listening for a member that serves the game server (virtual port %u); none, Online as before\n",
            NET_NEX_PORT);
    static TunPacket batch[TQ_N];
    u64 each_second = 0;
    long long dropped_told = 0;
    u32 server_was = 0;
    int idle = 1;
    for (;;) {
        AcquireSRWLockExclusive(&tq_lock);   /* (a client with no stream: once a second, to forget a server gone quiet) */
        if (tq_head == tq_tail && !tq_poke) SleepConditionVariableSRW(&tq_wake, &tq_lock, mode == TUN_MODE_CLIENT && idle ? 1000 : 20, 0);
        int n = 0;
        while (tq_head != tq_tail) batch[n++] = tq[tq_head++ % TQ_N];
        tq_poke = 0;
        long long dropped = tq_dropped;
        ReleaseSRWLockExclusive(&tq_lock);
        u64 now = GetTickCount64();
        NexServer *ns = mode == TUN_MODE_SERVER ? nex_enter() : NULL;   /* (nex_lock first: the lock order) */
        for (int i = 0; i < n; i++) tunnel_packet(ns, &batch[i], now);
        tunnel_events(ns, mode);   /* (the server's answers to these, queued by nex_stream_out, go out just below) */
        if (mode == TUN_MODE_SERVER && now - each_second >= 1000) { each_second = now; tunnel_members(); }
        AcquireSRWLockExclusive(&tunnel_lock);
        tun_tick(&tun, now);
        u32 server = tun.peer;
        idle = 1;
        for (int k = 0; k < TUN_CONNS && idle; k++) idle = tun.c[k].state == TC_FREE;
        ReleaseSRWLockExclusive(&tunnel_lock);
        tunnel_events(ns, mode);
        if (mode == TUN_MODE_SERVER) nex_leave();
        if (mode == TUN_MODE_CLIENT && server != server_was) {
            char a[16], b[16];
            ip_text(a, server);
            ip_text(b, server_was);
            if (!server) fprintf(stderr, "[nex-tunnel] the room's game server at %s announces itself no more\n", b);
            else if (!server_was) fprintf(stderr, via_setting() == VIA_ROOM ? "[nex-tunnel] the room's game server is at %s\n"
                                                                            : "[nex-tunnel] auto: server announced at %s: Online (Tourney) through the room\n", a);
            else fprintf(stderr, "[nex-tunnel] the room's game server is now at %s (was %s)\n", a, b);
            server_was = server;
            tunnel_server = server;
            if (server) InterlockedExchange(&tunnel_heard, 1);
        }
        if (dropped != dropped_told && net_log()) {
            fprintf(stderr, "[nex-tunnel] %lld packets dropped: the thread fell behind\n", dropped - dropped_told);
            dropped_told = dropped;
        }
    }
    return 0;
}

/* (net_relay.c's start(), the client just up) The tunnel's thread, once. Nothing else here: start() is running. */
static void tunnel_start(void) {
    if (InterlockedCompareExchange(&tunnel_started, 1, 0) != 0) return;
    HANDLE t = CreateThread(NULL, 0, tunnel_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else { InterlockedExchange(&tunnel_started, 0); fprintf(stderr, "[nex-tunnel] no thread for the tunnel\n"); }
}

/* The lobby's real address: host[:port], from SSBU_NET_RELAY or online_server.txt (net_relay.c). */
static int lobby_address(struct sockaddr_in *out) {
    const char *v = net_relay_address();
    char host[256];
    if (!v || !*v) return 0;
    u32 code_ip;
    u16 code_port;
    if (room_code_read(v, &code_ip, &code_port)) {   /* a room code: the address in it, never asked of DNS */
        memset(out, 0, sizeof *out);
        out->sin_family = AF_INET;
        out->sin_addr.s_addr = htonl(code_ip);
        out->sin_port = htons(code_port);
        return 1;
    }
    snprintf(host, sizeof host, "%s", v);
    u16 port = NET_DEFAULT_PORT;
    char *colon = strrchr(host, ':');
    if (colon) { port = (u16)atoi(colon + 1); *colon = 0; }
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) || !res) return 0;
    *out = *(struct sockaddr_in *)res->ai_addr;
    out->sin_port = htons(port);
    freeaddrinfo(res);
    return 1;
}

/* Connects s to the lobby within CONNECT_MS (a lobby that does not answer fails the connect, not
 * hangs it), and leaves it blocking. */
#ifdef _WIN32
static int connect_within(SOCKET s, const struct sockaddr_in *at) {
    u_long nb = 1;
    int ok = ioctlsocket(s, FIONBIO, &nb) == 0;
    if (ok && connect(s, (const struct sockaddr *)at, sizeof *at) != 0) {
        fd_set w, e;
        FD_ZERO(&w); FD_ZERO(&e);
        FD_SET(s, &w); FD_SET(s, &e);
        struct timeval tv = {CONNECT_MS / 1000, CONNECT_MS % 1000 * 1000};
        ok = WSAGetLastError() == WSAEWOULDBLOCK && select(0, NULL, &w, &e, &tv) == 1 && FD_ISSET(s, &w);
    }
    nb = 0;
    return ok && ioctlsocket(s, FIONBIO, &nb) == 0;
}
#else
static int connect_within(SOCKET s, const struct sockaddr_in *at) {
    int flags = fcntl(s, F_GETFL, 0);
    int ok = flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
    if (ok && connect(s, (const struct sockaddr *)at, sizeof *at) != 0) {   /* (a failed one polls as writable, with SO_ERROR set) */
        struct pollfd p = {s, POLLOUT, 0};
        int err = 0;
        socklen_t n = sizeof err;
        ok = errno == EINPROGRESS && poll(&p, 1, CONNECT_MS) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &n) == 0 && !err;
    }
    return ok && fcntl(s, F_SETFL, flags) == 0;
}
#endif

/* (stream_thread, auto) Waits for a room member's announcement until TUN_AWAIT_MS after the tunnel began to listen: 1 if
 * one came (the stream is the tunnel's now, or failed) or the stream was closed meanwhile, 0 none: to the relay as before. */
static int stream_await(Stream *st, i32 fd, u32 gen, u16 vport, u16 dport) {
    u64 begun = GetTickCount64();
    for (;;) {
        u64 now = GetTickCount64(), at = tunnel_listen_at;
        if (tunnel_server || (at && now - at >= TUN_AWAIT_MS) || now - begun >= 2 * TUN_AWAIT_MS) break;
        Sleep(20);
        AcquireSRWLockShared(&stream_lock);
        int gone = st->fd != fd || st->gen != gen;
        ReleaseSRWLockShared(&stream_lock);
        if (gone) return 1;
    }
    char who[16];
    u32 server = tunnel_server;
    ip_text(who, server);
    if (!server) {
        if (!InterlockedExchange(&tunnel_told, 1) || net_log())
            fprintf(stderr, "[nex-tunnel] auto: no room member announced a game server: stream %d to port %u to the relay's address, as before\n", fd, dport);
        return 0;
    }
    fprintf(stderr, "[nex-tunnel] auto: server announced at %s: stream %d to port %u through the room\n", who, fd, dport);
    u32 cid = tunnel_cid();
    AcquireSRWLockExclusive(&stream_lock);
    int live = st->fd == fd && st->gen == gen;
    if (live) { st->tunnel = 1; st->tcid = cid; }   /* (before its tunnel stream: the thread's events find it) */
    ReleaseSRWLockExclusive(&stream_lock);
    if (!live) return 1;
    InterlockedExchange(&tunnel_used, 1);
    AcquireSRWLockExclusive(&tunnel_lock);
    int k = tun_open(&tun, vport, dport, cid, GetTickCount64());
    ReleaseSRWLockExclusive(&tunnel_lock);
    AcquireSRWLockExclusive(&stream_lock);
    live = st->fd == fd && st->gen == gen;
    if (live && k < 0) { st->state = S_FAILED; st->err = E_CONNREFUSED_; }
    ReleaseSRWLockExclusive(&stream_lock);
    if (k < 0) { fprintf(stderr, "[nex-tunnel] stream %d to port %u: too many streams\n", fd, dport); changed(); return 1; }
    if (!live) {   /* (closed between the two: online_stream_close found no tunnel stream yet) */
        AcquireSRWLockExclusive(&tunnel_lock);
        if ((k = tun_lookup(&tun, 0, vport, dport, cid)) >= 0) tun_drop(&tun, k, 0);
        ReleaseSRWLockExclusive(&tunnel_lock);
        return 1;
    }
    tunnel_poke();
    return 1;
}

static DWORD WINAPI stream_thread(void *arg) {
    Stream *st = arg;
    AcquireSRWLockExclusive(&stream_lock);
    i32 fd = st->fd;
    u32 gen = st->gen, vip = st->vip;
    u16 vport = st->vport, dport = st->dport;
    int await = st->await;
    ReleaseSRWLockExclusive(&stream_lock);
    if (await && stream_await(st, fd, gen, vport, dport)) return 0;
    struct sockaddr_in at;
    SOCKET s = INVALID_SOCKET;
    int ok = lobby_address(&at);
    if (ok) {
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok = s != INVALID_SOCKET && connect_within(s, &at);
    }
    if (ok) {
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
        u8 head[16] = {'S', 'S', 'B', 'U', 'N', 'E', 'X', '1', (u8)(vip >> 24), (u8)(vip >> 16), (u8)(vip >> 8), (u8)vip,
                       (u8)(vport >> 8), (u8)vport, (u8)(dport >> 8), (u8)dport};
        ok = send(s, (const char *)head, sizeof head, 0) == (int)sizeof head;
    }
    AcquireSRWLockExclusive(&stream_lock);
    if (st->fd != fd || st->gen != gen) {   /* (closed meanwhile) */
        ReleaseSRWLockExclusive(&stream_lock);
        if (s != INVALID_SOCKET) closesocket(s);
        return 0;
    }
    if (ok) { st->s = s; st->state = S_OPEN; }
    else { st->state = S_FAILED; st->err = E_CONNREFUSED_; if (s != INVALID_SOCKET) closesocket(s); s = INVALID_SOCKET; }
    ReleaseSRWLockExclusive(&stream_lock);
    if (net_log()) fprintf(stderr, "[online] stream %d to port %u: %s\n", fd, dport, ok ? "connected to the lobby" : "the lobby did not answer");
    changed();
    if (!ok) return 0;
    char chunk[16384];
    for (;;) {
        int n = recv(s, chunk, sizeof chunk, 0);
        AcquireSRWLockExclusive(&stream_lock);
        if (st->fd != fd || st->gen != gen) { ReleaseSRWLockExclusive(&stream_lock); break; }
        if (n <= 0) {
            st->eof = 1;
            ReleaseSRWLockExclusive(&stream_lock);
            if (net_log()) fprintf(stderr, "[online] stream %d to port %u: the lobby closed it (%s)\n", fd, dport, n < 0 ? "error" : "end of stream");
            changed();
            break;
        }
        if (st->len + (u32)n > (16u << 20)) {
            st->eof = 1;
            ReleaseSRWLockExclusive(&stream_lock);
            changed();
            break;
        }
        if (st->len + (u32)n > st->cap) {
            u32 cap = st->cap ? st->cap : 65536;
            while (cap < st->len + (u32)n && cap < (16u << 20)) cap *= 2;
            if (cap > (16u << 20)) cap = 16u << 20;
            u8 *b = realloc(st->buf, cap);
            if (!b) { st->eof = 1; ReleaseSRWLockExclusive(&stream_lock); changed(); break; }
            st->buf = b;
            st->cap = cap;
        }
        memcpy(st->buf + st->len, chunk, (size_t)n);
        st->len += (u32)n;
        ReleaseSRWLockExclusive(&stream_lock);
        changed();
    }
    return 0;
}

int online_stream_connect(i32 fd, u32 ip, u16 port, u32 my_ip, u16 my_port, int nonblock) {
    u32 server = online_ip();
    if (!server || ip != server) return E_CONNREFUSED_;   /* (no other stream reaches anything) */
    if (net_unreachable() || !my_ip) return E_CONNREFUSED_;   /* (the lobby is gone: Online is too) */
    int local = nex_local(), via = local ? 0 : via_stream();
    NexServer *ns = local ? nex_enter() : NULL;   /* (before stream_lock: the lock order) */
    if (local && !ns) { nex_leave(); return E_CONNREFUSED_; }
    AcquireSRWLockExclusive(&stream_lock);
    Stream *st = stream_of(fd);
    if (st) {
        int e = st->state == S_OPEN ? E_ISCONN_ : E_ALREADY_;
        ReleaseSRWLockExclusive(&stream_lock);
        if (local) nex_leave();
        return e;
    }
    for (int i = 0; i < STREAMS && !st; i++)
        if (!streams[i].fd) st = &streams[i];
    if (!st) { ReleaseSRWLockExclusive(&stream_lock); if (local) nex_leave(); return E_MFILE_; }
    memset(st, 0, sizeof *st);
    st->fd = fd;
    st->gen = ++stream_gen;
    st->state = S_CONNECTING;
    st->s = INVALID_SOCKET;
    st->vip = my_ip;
    st->vport = my_port;
    st->dport = port;
    if (local) {   /* (connected at once, to the server in the game; as with a socket that connects quickly, a
                      non-blocking connect still says "in progress" and polls writable) */
        st->local = 1;
        st->state = S_OPEN;
        ReleaseSRWLockExclusive(&stream_lock);
        int ok = nex_stream_open(ns, my_ip, my_port, port);
        nex_leave();
        if (!ok) {   /* (one the server holds already: this slot goes, the other stays) */
            AcquireSRWLockExclusive(&stream_lock);
            if ((st = stream_of(fd)) != NULL) st->local = 0;
            ReleaseSRWLockExclusive(&stream_lock);
            online_stream_close(fd);
            return E_CONNREFUSED_;
        }
        if (net_log()) fprintf(stderr, "[online] stream %d to port %u: the game server in the game\n", fd, port);
        changed();
        return nonblock ? E_INPROGRESS_ : 0;
    }
    if (via == 1) {   /* (the tunnel's thread opens it with the server member; OPENED or not, it says) */
        u32 cid = tunnel_cid();
        st->tunnel = 1;
        st->tcid = cid;
        ReleaseSRWLockExclusive(&stream_lock);
        tunnel_start();   /* (started with the network already; this is in case) */
        if (!tunnel_started) { online_stream_close(fd); return E_CONNREFUSED_; }   /* (no thread: nothing would answer) */
        InterlockedExchange(&tunnel_used, 1);
        if (via_setting() == VIA_AUTO) {
            char who[16];
            u32 server = tunnel_server;
            ip_text(who, server);
            if (server) fprintf(stderr, "[nex-tunnel] auto: server announced at %s: stream %d to port %u through the room\n", who, fd, port);
            else fprintf(stderr, "[nex-tunnel] auto: the room's server announced itself before, not lately: stream %d to port %u through the room (it waits for it)\n", fd, port);
        }
        AcquireSRWLockExclusive(&tunnel_lock);
        int k = tun_open(&tun, my_port, port, cid, GetTickCount64());
        ReleaseSRWLockExclusive(&tunnel_lock);
        if (k < 0) { fprintf(stderr, "[nex-tunnel] stream %d to port %u: too many streams\n", fd, port); online_stream_close(fd); return E_CONNREFUSED_; }
        tunnel_poke();
        if (net_log()) fprintf(stderr, "[online] stream %d to port %u: through the tunnel\n", fd, port);
    } else {
        st->await = via == 2;
        ReleaseSRWLockExclusive(&stream_lock);
        if (via == 2) tunnel_start();   /* (the listener: started with the network already; this is in case) */
        if (!via && via_room() && via_setting() == VIA_AUTO && (!InterlockedExchange(&tunnel_told, 1) || net_log()))
            fprintf(stderr, "[nex-tunnel] auto: no room member announced a game server: stream %d to port %u to the relay's address, as before\n", fd, port);
        HANDLE t = CreateThread(NULL, 0, stream_thread, st, 0, NULL);
        if (!t) { online_stream_close(fd); return E_CONNREFUSED_; }
        CloseHandle(t);
    }
    if (nonblock) return E_INPROGRESS_;
    AcquireSRWLockExclusive(&stream_lock);
    while (st->fd == fd && st->state == S_CONNECTING) SleepConditionVariableSRW(&stream_change, &stream_lock, INFINITE, 0);
    int err = st->fd == fd && st->state == S_FAILED ? st->err : 0;
    if (err) st->reported = 1;
    ReleaseSRWLockExclusive(&stream_lock);
    return err;
}

i64 online_stream_send(i32 fd, const void *data, u64 len, int nonblock) {
    AcquireSRWLockExclusive(&stream_lock);
    Stream *st = stream_of(fd);
    while (st && st->state == S_CONNECTING && !nonblock) {
        SleepConditionVariableSRW(&stream_change, &stream_lock, INFINITE, 0);
        st = stream_of(fd);
    }
    i64 r = !st ? -E_NOTCONN_ : st->state == S_CONNECTING ? -E_AGAIN_ : st->state != S_OPEN || st->eof ? -E_PIPE_ : 0;
    SOCKET s = st && !r ? st->s : INVALID_SOCKET;
    int local = st && !r && st->local, tunnel = st && !r && st->tunnel;
    u32 vip = st ? st->vip : 0, tcid = st ? st->tcid : 0;
    u16 vport = st ? st->vport : 0, dport = st ? st->dport : 0;
    const char *p = data;
    u64 left = len;
    if (!r && rb_keep) {   /* (after a load: what the game sends again) */
        while (left && st->resend < st->sent) {
            if (st->shist && (u8)*p == st->shist[st->resend % HIST]) { p++; left--; st->resend++; rb_resent_left_out++; continue; }
            rb_resend_differ++;
            if (rb_resend_differ <= 5) fprintf(stderr, "[online] stream %d: after a load the game sends other bytes than before (%llu of %llu again matched): the rest goes\n",
                                              fd, (unsigned long long)(st->resend), (unsigned long long)st->sent);
            st->resend = st->sent;
            if (st->local) { p = data; left = len; }   /* (the server in the game takes this call's bytes whole again - a
                                                          WebSocket frame, whose mask differs at once: a repeat it ignores,
                                                          not the rest of a frame it cannot read) */
        }
        if (left) { hist_put(&st->shist, st->sent, (const u8 *)p, left); st->sent += left; st->resend = st->sent; }
    }
    ReleaseSRWLockExclusive(&stream_lock);
    if (r) return r;
    if (!left) return (i64)len;
    if (local) {   /* (to the game server in the game: its answers are in the stream's buffer when this returns) */
        NexServer *ns = nex_enter();
        int ok = ns && nex_stream_bytes(ns, vip, vport, dport, (const u8 *)p, left);
        if (!ok && ns) nex_stream_closed(ns, vip, vport, dport);   /* (not NEX: the lobby would close it too) */
        nex_leave();
        if (!ok) {
            AcquireSRWLockExclusive(&stream_lock);
            if ((st = stream_of(fd)) != NULL) st->eof = 1;
            ReleaseSRWLockExclusive(&stream_lock);
            changed();
        }
        if (net_log() > 1) fprintf(stderr, "[online] stream %d: sent %llu bytes to the game server in the game\n", fd, (unsigned long long)len);
        return (i64)len;
    }
    if (tunnel) {   /* (queued for the tunnel's thread, which sends it in order) */
        AcquireSRWLockExclusive(&tunnel_lock);
        int k = tun_lookup(&tun, 0, vport, dport, tcid);
        int ok = k >= 0 && tun_write(&tun, k, (const u8 *)p, left);
        ReleaseSRWLockExclusive(&tunnel_lock);
        tunnel_poke();
        if (!ok) {   /* (its stream there is over, or 16 MiB not taken: RESET) */
            AcquireSRWLockExclusive(&stream_lock);
            if ((st = stream_of(fd)) != NULL) st->eof = 1;
            ReleaseSRWLockExclusive(&stream_lock);
            changed();
            return -E_PIPE_;
        }
        if (net_log() > 1) fprintf(stderr, "[online] stream %d: sent %llu bytes through the tunnel\n", fd, (unsigned long long)len);
        return (i64)len;
    }
    while (left) {   /* (the host socket blocks: everything goes, in order) */
        int n = send(s, p, left > 0x10000 ? 0x10000 : (int)left, 0);
        if (n <= 0) return len - left ? (i64)(len - left) : -E_CONNRESET_;
        p += n;
        left -= (u64)n;
    }
    if (net_log() > 1) fprintf(stderr, "[online] stream %d: sent %llu bytes\n", fd, (unsigned long long)len);
    return (i64)len;
}

i64 online_stream_recv(i32 fd, void *buf, u64 len, int peek, int nonblock) {
    AcquireSRWLockExclusive(&stream_lock);
    Stream *st;
    for (;;) {
        st = stream_of(fd);
        if (!st || st->len || st->eof || st->state == S_FAILED || nonblock) break;
        SleepConditionVariableSRW(&stream_change, &stream_lock, INFINITE, 0);
    }
    i64 r;
    if (!st) r = -E_NOTCONN_;
    else if (st->len) {
        u32 n = st->len < len ? st->len : (u32)len;
        memcpy(buf, st->buf, n);
        if (!peek) {
            if (rb_keep) { hist_put(&st->hist, st->taken, st->buf, n); st->taken += n; }
            memmove(st->buf, st->buf + n, st->len - n); st->len -= n;
        }
        r = n;
    } else if (st->eof) r = 0;
    else if (st->state == S_FAILED) r = -st->err;
    else r = -E_AGAIN_;
    ReleaseSRWLockExclusive(&stream_lock);
    if (net_log() > 1 && r > 0) fprintf(stderr, "[online] stream %d: received %lld bytes\n", fd, (long long)r);
    return r;
}

u16 online_stream_revents(i32 fd, u16 events) {
    AcquireSRWLockShared(&stream_lock);
    Stream *st = stream_of(fd);
    u16 r = 0;
    if (!st) r = POLLHUP_;
    else {
        if (st->state == S_OPEN && !st->eof) r |= events & POLLOUT_;
        if (st->len || st->eof) r |= events & (POLLIN_ | POLLRDNORM_);
        if (st->eof) r |= POLLHUP_;
        if (st->state == S_FAILED) r |= POLLERR_ | (events & POLLOUT_);
    }
    ReleaseSRWLockShared(&stream_lock);
    return r;
}

int online_stream_error(i32 fd) {
    AcquireSRWLockExclusive(&stream_lock);
    Stream *st = stream_of(fd);
    int err = 0;
    if (st && st->state == S_FAILED && !st->reported) { err = st->err; st->reported = 1; }
    ReleaseSRWLockExclusive(&stream_lock);
    return err;
}

void online_stream_close(i32 fd) {
    AcquireSRWLockExclusive(&stream_lock);
    Stream *st = stream_of(fd);
    SOCKET s = INVALID_SOCKET;
    int local = st && st->local, tunnel = st && st->tunnel;
    u32 vip = st ? st->vip : 0, tcid = st ? st->tcid : 0;
    u16 vport = st ? st->vport : 0, dport = st ? st->dport : 0;
    if (st) {
        s = st->s;
        free(st->buf); free(st->hist); free(st->shist);
        memset(st, 0, sizeof *st);   /* (its thread sees its fd gone and stops) */
    }
    ReleaseSRWLockExclusive(&stream_lock);
    if (s != INVALID_SOCKET) { shutdown(s, SD_BOTH); closesocket(s); }
    if (tunnel) {   /* (what it sent still goes, then FIN; nothing waits for it) */
        AcquireSRWLockExclusive(&tunnel_lock);
        int k = tun_lookup(&tun, 0, vport, dport, tcid);
        if (k >= 0) tun_close(&tun, k, GetTickCount64());
        ReleaseSRWLockExclusive(&tunnel_lock);
        if (k >= 0) tunnel_poke();
    }
    if (local) {   /* (the server's connections from it go: the others of its gathering are told) */
        NexServer *ns = nex_enter();
        if (ns) nex_stream_closed(ns, vip, vport, dport);
        nex_leave();
    }
    if (st) changed();
}

/* (hle_net.c's net_rb_save / net_rb_load, rollback) Each stream's place in what it read and sent. */
void online_rb_save(OnlineRb *o) {
    AcquireSRWLockExclusive(&stream_lock);
    rb_keep = 1;
    for (int i = 0; i < STREAMS && i < ONLINE_RB_STREAMS; i++) {
        o->s[i].fd = streams[i].fd; o->s[i].gen = streams[i].gen;
        o->s[i].taken = streams[i].taken; o->s[i].sent = streams[i].sent;
    }
    ReleaseSRWLockExclusive(&stream_lock);
}
void online_rb_load(const OnlineRb *o) {
    int any = 0;
    AcquireSRWLockExclusive(&stream_lock);
    for (int i = 0; i < STREAMS && i < ONLINE_RB_STREAMS; i++) {
        Stream *st = &streams[i];
        if (!o->s[i].fd || st->fd != o->s[i].fd || st->gen != o->s[i].gen) continue;
        u64 back = st->taken - o->s[i].taken;
        if (back && back <= HIST && st->hist) {   /* (read since the save: in front of what is waiting, to be read again) */
            if (st->len + back > st->cap) {
                u32 cap = st->cap ? st->cap : 65536;
                while (cap < st->len + back) cap *= 2;
                u8 *b = realloc(st->buf, cap);
                if (!b) continue;
                st->buf = b; st->cap = cap;
            }
            memmove(st->buf + back, st->buf, st->len);
            for (u64 k = 0; k < back; k++) st->buf[k] = st->hist[(o->s[i].taken + k) % HIST];
            st->len += (u32)back; st->taken = o->s[i].taken;
            rb_back_bytes += (long long)back; any = 1;
        } else if (back) fprintf(stderr, "[online] stream %d: a load %llu bytes back: more than kept, not read again\n", st->fd, (unsigned long long)back);
        if (o->s[i].sent < st->sent && st->sent - o->s[i].sent <= HIST) st->resend = o->s[i].sent;
    }
    ReleaseSRWLockExclusive(&stream_lock);
    if (any) changed();
}
void online_rb_counts(long long *back, long long *left_out, long long *differ) { *back = rb_back_bytes; *left_out = rb_resent_left_out; *differ = rb_resend_differ; }
