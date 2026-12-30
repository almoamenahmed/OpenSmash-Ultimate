/* Elite Smash off. OpenSmash has no Elite Smash: its online play is casual, and each player's points per fighter
 * are mastery points (they only go up, nothing is a rank of skill); the competitive ladder is SSBU Arena's ranked.
 *
 * In the game (13.0.5, read off the binary; the Lua names are the menus' own) every Elite Smash thing asks one of
 * three functions of the online manager's matchmaking object (main+0x52c4c58 -> + 8 -> + 0xa0, the one the online
 * penalty's ban check takes too, hle_online_delay.c):
 *   main+0x17049d0 (object, ui_chara) -> 1: that fighter may play Elite Smash. Asked by the Online character select
 *                  (its Elite note and the Lua global g_is_vip_fighter), the results ("You can now enter Elite Smash.",
 *                  "...you will lose your Elite Smash status") and the "is this fighter allowed" check of mode 3;
 *   main+0x17048f0 (object, bool *out, ui_chara) -> the same, with a second answer in *out; two callers;
 *   main+0x1704ab0 (object) -> 1: one fighter at least may (Elite Smash is open): what the Online > Smash menu's Lua
 *                  asks through prg_func.is_valid_vip_match (main+0x1beebf0 -> main+0x1797350 kind 0) to show the
 *                  "Elite" badge on Quickplay, the popup "Unlocked Elite Smash" and Quickplay's "Elite Smash" button.
 * All three answer 0 at once unless the game server's integer setting 0x2332 (GetIntegerSettings, protocol 110
 * method 7) is 1; then a fighter's value (+ 0xd0 of its record, 0x20 bytes each from + 0xc0) is compared with the
 * setting 0x4b1, the threshold. OpenSmash's lobbies send no setting (an empty map: the game's defaults), so Elite
 * Smash never showed - but that rests on each server, the local one (SSBU_NEX_LOCAL) and a player's own included.
 * Here the three answer 0 always, as with the setting off: no badge, no popup, no Elite button, no Elite note on the
 * select screen or the results, no Elite matchmaking - whatever a server sends.
 *
 * With the three saying no, the game itself leaves "Elite Only" out of a Battle Arena's types, making one and looking
 * for one alike (main+0x1797350 kind 0 picks the list without it; a saved choice of it falls back to the first type).
 * What else names Elite Smash, off here too - menus only, nothing a fight reads:
 *   the Records' rows of Elite battles and wins: main+0x2309fc0 (records, row {part, line in it, text number, ...})
 *                  -> 1: show this row, with its text number and its count written in it. The list's builder asks it
 *                  row by row (main+0x2309c0c) and leaves out the ones it says no to. Part 5 (online), lines 9 and 10
 *                  are those two (it writes the text numbers 65 and 66). The count is written as ever: the play
 *                  report asks for it too, and never looks at the answer;
 *   the milestone  "the first time in Elite Smash", which only a save brought from a console can hold: taken off the
 *                  list of all milestones main+0x32793f0 (std::vector<u64> *out) makes for the Milestones page and for
 *                  the notices of new ones. The save keeps it;
 *   the replays' name for such a match, as above: its label (elite_names_off) becomes Quickplay's, which is its
 *                  beginning. Five places of the menus read that one string. Read-only data: no savestate holds it.
 * SSBU_ELITE_SMASH=game: the game's own checks, rows and names (tests). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "frame_hooks.h"

int online_tourney_reachable(void);   /* (net.h: hle_online.c) */
int net_hosting(void);                /* (net.h: net_relay.c; settings only, never starts the network) */
int net_relay_client(void);
const char *net_relay_address(void);
int net_means_official_lobby(const char *host);

static int elite_game(void) {
    static int game = -1;
    if (game < 0) {
        const char *e = getenv("SSBU_ELITE_SMASH");
        game = e && !strcmp(e, "game");
        fprintf(stderr, game ? "[online] Elite Smash: the game's own checks (SSBU_ELITE_SMASH=game)\n"
                             : "[online] Elite Smash is off: no fighter may enter it, whatever the server says "
                               "(SSBU_ELITE_SMASH=game: the game's own)\n");
    }
    return game;
}
static void elite_said(const char *what) {   /* (the first few asks, in the log) */
    static long n;
    if (++n <= 3) fprintf(stderr, "[online] Elite Smash: the game asked %s: no (Elite Smash is off)\n", what);
}

/* (object, ui_chara) -> this fighter may play Elite Smash */
/* signature: 16 words, sha256 23e8084eaf8798c0 */
HLE_WRAP(71017049d0) {
    if (elite_game()) { f_71017049d0_orig(c); return; }
    elite_said("whether a fighter may play Elite Smash");
    c->x[0] = 0;
}
/* (object, bool *out, ui_chara) -> the same; *out is left as the game leaves it with the setting off (not written) */
/* signature: 16 words, sha256 63ecd0e87ed5440c */
HLE_WRAP(71017048f0) {
    if (elite_game()) { f_71017048f0_orig(c); return; }
    elite_said("whether a fighter may play Elite Smash (with its note)");
    c->x[0] = 0;
}
/* (object) -> Elite Smash is open to this player (a fighter at least may) */
/* signature: 16 words, sha256 1d31fe702097d82c */
HLE_WRAP(7101704ab0) {
    if (elite_game()) { f_7101704ab0_orig(c); return; }
    elite_said("whether Elite Smash is open");
    c->x[0] = 0;
}

/* ---- (probe, SSBU_SERVICE_PROBE=1) which online service the menus ask about, and what they are told ----
 * Online > Tourney shows "This service is not active. Please check News for information on the service's status." with
 * no call to the game server at all (a 13.0.5 run with SSBU_NEX_LOCAL=1 and SSBU_NET_LOG=2: no NEX call after the main
 * menu), so the game decides from what it took at the start: the integer settings (protocol 110 method 7, an empty map
 * from OpenSmash's servers) and the game events (110 method 11, an empty list). The Online > Smash menu asks whether
 * Elite Smash is open through main+0x1797350 with kind 0 (above); the probe logs every call of that function, its first
 * arguments and its answer, so the kind Tourney asks (if it asks there) and the answer behind the popup show.
 * SSBU_SERVICE_FORCE=<kind>: that kind is answered 1 (open) instead, to see what the game asks the server next. */
#define SERVICE_OPEN 0x7101797350ull
static u64 service_open_original;
static int service_force = -1;
static void service_open(Cpu *c) {
    u64 a0 = c->x[0], a1 = c->x[1], a2 = c->x[2];
    rt_call(c, service_open_original);
    u64 r = c->x[0];
    static int said;
    static u64 last_a0 = ~0ull, last_a1 = ~0ull, last_r = ~0ull;
    int forced = service_force >= 0 && (a0 == (u64)service_force || a1 == (u64)service_force);   /* (kind in x0 or x1: a pointer never matches) */
    if (forced) c->x[0] = 1;
    if ((a0 != last_a0 || a1 != last_a1 || r != last_r || forced) && said < 200) {
        said++;
        last_a0 = a0; last_a1 = a1; last_r = r;
        fprintf(stderr, "[service] main+0x1797350(x0 %#llx, x1 %#llx, x2 %#llx) -> %llu%s\n", (unsigned long long)a0,
                (unsigned long long)a1, (unsigned long long)a2, (unsigned long long)r, forced ? " (SSBU_SERVICE_FORCE: answered 1)" : "");
        fflush(stderr);
    }
}
/* ---- (probe, SSBU_MSG_PROBE=1) which text labels the menus look up, and who asks ----
 * main+0x37a4450 (a label's text) and main+0x37a4570 (whether a label exists) take the label, a C string, in x1
 * (hle_fighter_registry.c NM_MSG_GET / NM_MSG_HAS). The probe logs each label the first time it is asked, with the
 * caller's address; SSBU_MSG_TRACE=<text> also logs the call chain (the guest frames, through x29) of every lookup of
 * a label holding that text, e.g. the popup's label once the first run has shown it. Whether the popup's text comes
 * through these two at all is not known yet: that is what the first run tells. */
#define MSG_GET 0x71037a4450ull
#define MSG_HAS 0x71037a4570ull
static u64 msg_original[2];
static const char *msg_trace;
static u32 msg_seen[8192];
static volatile long msg_logged;
static int msg_label(u64 at, char *out, size_t n) {
    u64 w;
    if (!at || !kernel_read64(at & ~7ull, &w)) return 0;
    size_t i = 0;
    for (; i + 1 < n; i++) {
        u64 a = at + i;
        if ((a & 7) == 0 && !kernel_read64(a, &w)) break;
        char ch = *P(char, a);
        if (!ch) break;
        out[i] = (ch >= 32 && ch < 127) ? ch : '?';
    }
    out[i] = 0;
    return i > 0;
}
static void msg_lookup(Cpu *c, int get) {
    u64 label = c->x[1], lr = c->x[30], fp = c->x[29];
    rt_lookup(msg_original[get])(c);   /* (not rt_call, which zeroes x30: the next hook and the game keep the caller) */
    char s[100], where[96];
    if (!msg_label(label, s, sizeof s)) return;
    u32 h = 0x811c9dc5u;
    for (const char *q = s; *q; q++) h = (h ^ (u8)*q) * 0x01000193u;
    h |= 1;
    u32 slot = h & (sizeof msg_seen / sizeof msg_seen[0] - 1);
    int fresh = 0;
    for (u32 k = 0; k < 64; k++, slot = (slot + 1) & (sizeof msg_seen / sizeof msg_seen[0] - 1)) {
        if (msg_seen[slot] == h) break;
        if (!msg_seen[slot]) { msg_seen[slot] = h; fresh = 1; break; }
    }
    int traced = msg_trace && *msg_trace && strstr(s, msg_trace);
    if ((fresh && msg_logged++ < 20000) || traced) {
        fprintf(stderr, "[msg] %s %s, by %s%s\n", get ? "text of" : "exists?", s, lr ? rt_describe(lr - 4, where, sizeof where) : "(a native caller)",
                get ? "" : (c->x[0] & 1 ? " -> yes" : " -> no"));
        fflush(stderr);
    }
    if (traced) {
        static volatile long traces;
        if (traces++ < 40) {
            u64 ret;
            for (int d = 0; d < 20 && fp && kernel_read64(fp + 8, &ret) && ret; d++) {
                fprintf(stderr, "[msg]   <- %s\n", rt_describe(ret - 4, where, sizeof where));
                if (!kernel_read64(fp, &fp)) break;
            }
            rt_backtrace();
            fflush(stderr);
        }
    }
}
static void msg_get(Cpu *c) { msg_lookup(c, 1); }
static void msg_has(Cpu *c) { msg_lookup(c, 0); }

/* ---- (probe, SSBU_LUA_PROBE=1) the menu scripts' calls of the game's functions (prg_func.*, actor:*, ...) ----
 * Online > Tourney's "This service is not active" (pop_online_service_error) is opened by a menu script: the label's
 * lookup came from main+0x1eef640 <- main+0x32f1bb0 <- main+0x33671a0 (a function the scripts call) <- main+0x38fb8d0,
 * the Lua VM's call of a C function (Lua 5.3's luaD_precall(L, func, nresults): it calls a C function itself, then
 * leaves its results from func on). The probe hooks that and logs each C function the scripts call, by the name the
 * calling script used (read from its bytecode: the GETTABLE / SELF / GETTABUP that loaded the function), its arguments
 * and its first result: the first call of each, and every call of a name holding SSBU_LUA_WATCH (comma-separated).
 * SSBU_LUA_FORCE=<name>=<0|1>[,...] replaces a yes/no answer of the function of that name (its whole name, or the part
 * after the last . or :), to see what the menu does next; its first 20 forced calls are logged.
 * Neither set (the default, 13.0.5 set to play in a private room): is_invalid_online_sequence=0 while a Tourney server is there
 * (online_tourney_reachable: this game serves its private room, or a member announced one), so Online > Tourney opens
 * there; otherwise every call goes straight to the game's own (lua_precall_auto), and nothing is logged.
 * Lua 5.3, 64-bit (as SSBU Arena's competitive.c reads it): lua_State top +0x10, ci +0x20, stack +0x38; CallInfo func
 * +0, savedpc +0x28; TValue 16 bytes, tag at +8 (1 bool, 3 float, 0x13 integer, 0x44/0x54 string, 0x16 light C
 * function, 0x66 C closure (f at +0x18), 0x46 Lua closure (Proto at +0x18; Proto k +0x30); TString text at +0x18. */
#define LUA_PRECALL 0x71038fb8d0ull
static u64 lua_precall_original;
static char lua_watch[256], lua_force[256];
static volatile long lua_logged;
static int lua_auto;   /* (no SSBU_LUA_PROBE / SSBU_LUA_FORCE) the Tourney's force only, nothing else logged */
static int lua_ok(u64 a, u64 n) { u64 v; return a && kernel_read64(a & ~7ull, &v) && kernel_read64((a + n - 1) & ~7ull, &v); }
static const char *lua_str(u64 tv, char *out, size_t n) {   /* a string TValue's text, or NULL */
    int tag = *P(int, tv + 8);
    if (tag != 0x44 && tag != 0x54) return NULL;
    u64 ts = *P(u64, tv);
    if (!lua_ok(ts, 0x18 + 1)) return NULL;
    size_t i = 0;
    for (; i + 1 < n && lua_ok(ts + 0x18 + i, 1); i++) {
        char ch = *P(char, ts + 0x18 + i);
        if (!ch) break;
        out[i] = (ch >= 32 && ch < 127) ? ch : '?';
    }
    out[i] = 0;
    return out;
}
static void lua_value(u64 tv, char *out, size_t n) {
    char t[64];
    int tag = *P(int, tv + 8);
    if (tag == 0) snprintf(out, n, "nil");
    else if (tag == 1) snprintf(out, n, "%s", *P(int, tv) ? "true" : "false");
    else if (tag == 0x13) snprintf(out, n, "%lld", (long long)*P(i64, tv));
    else if (tag == 3) snprintf(out, n, "%g", (double)*P(float, tv));   /* (the game's Lua numbers are 4-byte floats) */
    else if (lua_str(tv, t, sizeof t)) snprintf(out, n, "\"%s\"", t);
    else snprintf(out, n, "(type %#x)", tag);
}
/* The name the calling Lua function used for the function it calls: table.name or table:name, read off its bytecode,
 * from the CALL back to the instruction that last wrote the called register (a GETTABUP, GETTABLE or SELF that names
 * it; anything else, or a jump in between, and the name is not known: 0). */
static int lua_name(u64 L, char *out, size_t n) {
    snprintf(out, n, "?");
    u64 ci = *P(u64, L + 0x20);
    if (!lua_ok(ci, 0x30)) return 0;
    u64 cf = *P(u64, ci);
    if (!lua_ok(cf, 16) || *P(int, cf + 8) != 0x46) return 0;   /* (called from C, not from a script) */
    u64 cl = *P(u64, cf), pc = *P(u64, ci + 0x28);
    if (!lua_ok(cl, 0x20)) return 0;
    u64 pr = *P(u64, cl + 0x18);
    if (!lua_ok(pr, 0x40)) return 0;
    int sizek = *P(int, pr + 0x14), sizecode = *P(int, pr + 0x18);
    u64 k = *P(u64, pr + 0x30), code = *P(u64, pr + 0x38);
    if (sizecode <= 0 || !lua_ok(code, 4) || pc < code + 4 || pc > code + 4ull * (u64)sizecode || !lua_ok(pc - 4, 4)) return 0;
    u32 call = *P(u32, pc - 4);
    if ((call & 63) != 36 && (call & 63) != 37) return 0;   /* CALL, TAILCALL */
    u32 a = call >> 6 & 255;
    char key[64] = "", base[64] = "";
    int sep = '.';
    for (u64 at = pc - 8, steps = 0; at >= code && steps < 40; at -= 4, steps++) {
        u32 w = *P(u32, at), op = w & 63, wa = w >> 6 & 255, b = w >> 23 & 511, c = w >> 14 & 511;
        if (op == 30 || op == 31 || op == 32 || op == 33 || op == 34 || op == 35 || op >= 39) return 0;   /* jumps, tests, loops, CLOSURE.. */
        if (op == 12 && wa + 1 == a) return 0;                    /* (SELF also writes A + 1) */
        if (op == 4 && a >= wa && a <= wa + b) return 0;          /* LOADNIL A..A+B */
        if (op == 36 && a >= wa && (c == 0 || a <= wa + c - 2)) return 0;   /* an earlier CALL's results */
        if (wa != a) continue;
        if (op == 8 || op == 9 || op == 10 || op == 37 || op == 38) continue;   /* SETTABUP/SETUPVAL/SETTABLE/TAILCALL/RETURN: no write */
        if (op != 6 && op != 7 && op != 12) return 0;            /* written by something else: not a name */
        if (!(c >= 256 && (int)(c - 256) < sizek && lua_ok(k + 16 * (c - 256), 16) && lua_str(k + 16 * (c - 256), key, sizeof key))) return 0;
        if (op == 12) sep = ':';
        if (op != 6) {   /* the table: the GETTABUP that loaded register b, if it is just before */
            for (u64 bt = at - 4, st = 0; bt >= code && st < 16; bt -= 4, st++) {
                u32 x = *P(u32, bt), xc = x >> 14 & 511;
                if ((x >> 6 & 255) != b) continue;
                if ((x & 63) == 6 && xc >= 256 && (int)(xc - 256) < sizek) lua_str(k + 16 * (xc - 256), base, sizeof base);
                break;
            }
        }
        snprintf(out, n, "%s%s%s", base, base[0] ? (sep == ':' ? ":" : ".") : "", key);
        return 1;
    }
    return 0;
}
static int lua_listed(const char *list, const char *name, int exact, int *value) {
    /* name in list (item[=value],...): holding the item (exact: its whole name, or its part after the last . or :) */
    const char *last = name + strlen(name);
    while (last > name && last[-1] != '.' && last[-1] != ':') last--;
    const char *p = list;
    while (p && *p) {
        const char *e = strchr(p, ','), *end = e ? e : p + strlen(p);
        const char *eq = memchr(p, '=', (size_t)(end - p));
        size_t len = (size_t)((eq ? eq : end) - p);
        char item[96];
        if (len && len < sizeof item) {
            memcpy(item, p, len);
            item[len] = 0;
            if (exact ? (!strcmp(name, item) || !strcmp(last, item)) : strstr(name, item) != NULL) { if (value) *value = eq ? atoi(eq + 1) : 1; return 1; }
        }
        p = e ? e + 1 : NULL;
    }
    return 0;
}
/* x0 a lua_State, x1 a slot of its stack: checked (a recent state's memory once, then its stack's bounds), so a wrong
 * guess of this function's arguments passes every call through instead of reading where it should not */
static int lua_state_ok(u64 L, u64 func) {
    static u64 known[16];
    static volatile long next;
    int ok = 0;
    for (int i = 0; i < 16; i++) if (known[i] == L) { ok = 1; break; }
    if (!ok) {
        if (!lua_ok(L, 0x40)) return 0;
        known[next++ & 15] = L;
    }
    u64 stack = *P(u64, L + 0x38), last = *P(u64, L + 0x30);   /* (stack_last = the end - EXTRA_STACK (5 slots)) */
    return stack && func >= stack && func < last + 16 * 5 && !((func - stack) & 15);
}
/* The C functions seen, under a lock: key (a light C function's address, or a C closure's own address: bindings
 * share one function among closures), its name once read (until then retried on later calls) and what to do. */
typedef struct LuaSeen { u64 key, fn; char name[72]; u8 named, tries, watch, force; u32 forced_logs; } LuaSeen;   /* force 0 no, 1 false, 2 true */
static LuaSeen lua_seen[4096];
static SRWLOCK lua_lock = SRWLOCK_INIT;
static void lua_precall(Cpu *c) {
    u64 L = c->x[0], func = c->x[1], lr = c->x[30];
    if (!lua_state_ok(L, func)) {
        static volatile long odd;
        if (odd++ < 3) fprintf(stderr, "[lua] main+0x38fb8d0 called with x0 %#llx, x1 %#llx: not a Lua state and a slot of its stack; passed through\n",
                               (unsigned long long)L, (unsigned long long)func);
        c->x[30] = lr; rt_lookup(lua_precall_original)(c); return;
    }
    int tag = *P(int, func + 8);
    if (tag != 0x16 && tag != 0x66) { c->x[30] = lr; rt_lookup(lua_precall_original)(c); return; }   /* light C function, C closure */
    u64 key = *P(u64, func), fn = key;
    if (tag == 0x66) fn = lua_ok(key, 0x20) ? *P(u64, key + 0x18) : 0;
    u64 slot = (key * 0x9e3779b97f4a7c15ull) >> 52;
    LuaSeen e = {0};
    int fresh = 0, found = 0;
    AcquireSRWLockShared(&lua_lock);
    for (int i = 0; i < 64; i++, slot = (slot + 1) & 4095) {
        if (lua_seen[slot].key == key) { e = lua_seen[slot]; found = 1; break; }
        if (!lua_seen[slot].key) break;
    }
    ReleaseSRWLockShared(&lua_lock);
    if (!found || (!e.named && e.tries < 30)) {   /* (not seen, or not named yet: read the name now) */
        char name[72];
        int named = lua_name(L, name, sizeof name), force_to = 0;
        AcquireSRWLockExclusive(&lua_lock);
        slot = (key * 0x9e3779b97f4a7c15ull) >> 52;
        LuaSeen *s = NULL;
        for (int i = 0; i < 64; i++, slot = (slot + 1) & 4095) {
            if (lua_seen[slot].key == key || !lua_seen[slot].key) { s = &lua_seen[slot]; break; }
        }
        if (s) {
            if (!s->key) { s->key = key; s->fn = fn; fresh = 1; }
            if (named && !s->named) {
                s->named = 1;
                memcpy(s->name, name, sizeof name);
                s->watch = lua_watch[0] && lua_listed(lua_watch, name, 0, NULL);
                s->force = lua_force[0] && lua_listed(lua_force, name, 1, &force_to) ? (force_to ? 2 : 1) : 0;
                fresh = 1;   /* (logged once named) */
            } else if (!s->named) {
                s->tries++;
                memcpy(s->name, name, sizeof name);
            }
            e = *s;
        }
        ReleaseSRWLockExclusive(&lua_lock);
        if (!s) snprintf(e.name, sizeof e.name, "?");
    }
    int watched = e.watch, force = e.force;
    char args[200] = "";
    if (fresh || watched) {
        u64 top = *P(u64, L + 0x10);
        size_t at = 0;
        for (u64 v = func + 16; v < top && v < func + 16 * 5 && at < sizeof args - 40; v += 16) {
            char one[80];
            lua_value(v, one, sizeof one);
            at += (size_t)snprintf(args + at, sizeof args - at, "%s%s", at ? ", " : "", one);
        }
    }
    u64 off = func - *P(u64, L + 0x38);
    int nres = (int)c->x[2];
    c->x[30] = lr;
    rt_lookup(lua_precall_original)(c);
    if (!(fresh || watched || force)) return;
    u64 res = *P(u64, L + 0x38) + off;   /* (the results start at the function's slot; the stack may have moved) */
    char r[96] = "(no result asked)";
    if (nres != 0) lua_value(res, r, sizeof r);
    char where[96];
    if (force && nres != 0 && *P(int, res + 8) == 1) {
        int was = *P(int, res) != 0;
        *PW(int, res) = force == 2;   /* (PW: 0.6.5's P is read-only, writes go through rt_writing) */
        u32 logs = 0;
        AcquireSRWLockExclusive(&lua_lock);
        for (int i = 0; i < 64; i++) { u64 sl = ((key * 0x9e3779b97f4a7c15ull) >> 52) + i & 4095; if (lua_seen[sl].key == key) { logs = lua_seen[sl].forced_logs++; break; } }
        ReleaseSRWLockExclusive(&lua_lock);
        if (logs >= (lua_auto ? 3u : 20u)) return;
        fprintf(stderr, "[lua] %s(%s) -> %s, FORCED to %s (%s)%s\n", e.name, args, was ? "true" : "false", force == 2 ? "true" : "false",
                lua_auto ? "a Tourney server is there" : "SSBU_LUA_FORCE", logs == (lua_auto ? 2u : 19u) ? "; its later calls are forced without a line" : "");
    } else if ((fresh && !lua_auto && lua_logged++ < 4000) || watched) {
        fprintf(stderr, "[lua] %s(%s) -> %s   [%s%s]\n", e.name, args, r, rt_describe(fn, where, sizeof where), tag == 0x66 ? ", a closure" : "");
    } else return;
    fflush(stderr);
}
/* (the default) Each Lua call of a C function: the game's own at once - one test - unless a Tourney server is there.
 * The answer is asked on each call (the hook is installed at the start, before any room is joined). */
static GuestFn *volatile lua_precall_fn;
static void lua_precall_auto(Cpu *c) {
    static volatile long was = -1;
    long on = online_tourney_reachable();
    if (on != was) {
        if (was >= 0 || on) fprintf(stderr, on ? "[lua] auto: a Tourney server is there: Online > Tourney opens (is_invalid_online_sequence answered false)\n"
                                               : "[lua] auto: no Tourney server any more: the menus' own answers\n");
        was = on;
    }
    if (!on) {
        GuestFn *fn = lua_precall_fn;
        if (!fn) lua_precall_fn = fn = rt_lookup(lua_precall_original);
        fn(c);
        return;
    }
    lua_precall(c);
}
static int is_1305(void) { return rt_module_main.build_id && !strcmp(rt_module_main.build_id, "21450C647B8C5940ED5B68218EA128FD3C5D597D"); }
/* (the defaults' hooks) A game set to play in a private room - hosting one, or a relay that is not the official lobby -
 * the only place a Tourney server can be; offline and the official lobby get none (a room changed in the settings
 * restarts the game). */
static int tourney_room_set(void) {
    return is_1305() && (net_hosting() || (net_relay_client() && !net_means_official_lobby(net_relay_address())));
}
static void lua_probe_install(void) {
    const char *on = getenv("SSBU_LUA_PROBE"), *w = getenv("SSBU_LUA_WATCH"), *f = getenv("SSBU_LUA_FORCE");
    if (!(on && !strcmp(on, "1")) && !f) {   /* (SSBU_LUA_FORCE set, even empty: as it says) */
        if (!tourney_room_set()) return;
        lua_auto = 1;
        snprintf(lua_force, sizeof lua_force, "is_invalid_online_sequence=0");
        lua_precall_original = rt_hook_function(LUA_PRECALL, rt_native(lua_precall_auto, "Lua: a C function's call (Tourney)"));
        fprintf(stderr, "[lua] auto: %s\n", lua_precall_original ? "Online > Tourney opens while a Tourney server is there (SSBU_LUA_FORCE: as it says)"
                                                                  : "main+0x38fb8d0 could not be hooked: Online > Tourney stays closed");
        return;
    }
    if (!(on && !strcmp(on, "1")) && !(f && *f)) return;
    if (w) snprintf(lua_watch, sizeof lua_watch, "%s", w);
    if (f) snprintf(lua_force, sizeof lua_force, "%s", f);
    lua_precall_original = rt_hook_function(LUA_PRECALL, rt_native(lua_precall, "Lua: a C function's call (probe)"));
    fprintf(stderr, "[lua] SSBU_LUA_PROBE: %s%s%s%s%s\n", lua_precall_original ? "the scripts' calls of C functions are logged" :
            "main+0x38fb8d0 could not be hooked: no probe", lua_watch[0] ? "; every call of " : "", lua_watch, lua_force[0] ? "; forced: " : "", lua_force);
}

/* ---- (probe, SSBU_TIME_LOG=1) the SDK's own date conversions, where the game has them (the ones OpenSmash implements
 * natively log themselves, hle_env.c): their argument and answer. Each is looked up by name: absent, not hooked. */
static const char *const time_fn_names[] = {
    "_ZN2nn4time18ToPosixTimeFromUtcERKNS0_12CalendarTimeE",                                        /* PosixTime (const CalendarTime &) */
    "_ZN2nn4time11ToPosixTimeEPiPNS0_9PosixTimeEiRKNS0_12CalendarTimeERKNS0_12TimeZoneRuleE",      /* (count*, out*, n, cal, rule) */
    "_ZN2nn4time19ToCalendarTimeInUtcERKNS0_9PosixTimeE",                                          /* CalendarTime (const PosixTime &) */
};
static u64 time_fn_original[3];
static void time_fn_log(Cpu *c, int i) {
    u64 a0 = c->x[0], a1 = c->x[1], a3 = c->x[3], lr = c->x[30];
    char cal[40] = "", where[96];
    u64 calp = i == 0 ? a0 : i == 1 ? a3 : 0;
    if (calp && lua_ok(calp, 8))
        snprintf(cal, sizeof cal, "%04d-%02d-%02d %02d:%02d:%02d", *P(i16, calp), *P(i8, calp + 2), *P(i8, calp + 3), *P(i8, calp + 4), *P(i8, calp + 5), *P(i8, calp + 6));
    long long in = i == 2 && lua_ok(a0, 8) ? (long long)*P(i64, a0) : 0;
    rt_lookup(time_fn_original[i])(c);
    long long outv = i == 0 ? (long long)c->x[0] : i == 1 && lua_ok(a1, 8) ? (long long)*P(i64, a1) : 0;
    static volatile long lines;
    if (lines++ >= 400) return;
    if (i == 2) fprintf(stderr, "[time] %s: clock %lld, by %s\n", "ToCalendarTimeInUtc", in, rt_describe(lr - 4, where, sizeof where));
    else fprintf(stderr, "[time] %s: %s -> clock %lld, by %s\n", i ? "ToPosixTime (a zone's rule)" : "ToPosixTimeFromUtc", cal, outv, rt_describe(lr - 4, where, sizeof where));
    fflush(stderr);
}
static void time_fn_0(Cpu *c) { time_fn_log(c, 0); }
static void time_fn_1(Cpu *c) { time_fn_log(c, 1); }
static void time_fn_2(Cpu *c) { time_fn_log(c, 2); }
static void time_probe_install(void) {
    const char *on = getenv("SSBU_TIME_LOG");
    if (!on || strcmp(on, "1")) return;
    GuestFn *fns[3] = {time_fn_0, time_fn_1, time_fn_2};
    for (int i = 0; i < 3; i++) {
        u64 at = rt_symbol(time_fn_names[i]);
        time_fn_original[i] = at ? rt_hook_function(at, rt_native(fns[i], "date conversion (probe)")) : 0;
        fprintf(stderr, "[time] SSBU_TIME_LOG=1: %s %s\n", time_fn_names[i], !at ? "is not in the game" : time_fn_original[i] ? "logged" : "found, not hookable");
    }
}

/* ---- (probe, SSBU_TOURNEY_PROBE=1) the tourney's "my match" check, main+0x172bcc0 (13.0.5) ----
 * check(st = tourney scene+0x540, the status's copy): the local user's account key, the u64 at +0x28 of the selected
 * user record ([[main+0x593b580]], as the game reads it at 0x172bcd0: the selected index at +0x7300, -1 the first
 * record, else record 1 + index, 0xcc0 apart), is looked for among the status's players (vector at st+0x28, 0x330 apart: +0 the u32 id, +8 the u64
 * account); the match holding that player's id (vector at st+0x10, 0x40 apart: +8 its round, +0x28 its ids) must be in
 * round D (st+9). Logged: the key, each player's id and account, the result: what the server must answer. */
#define TOURNEY_CHECK 0x172bcc0ull
static u64 tourney_check_original;
static void tourney_check(Cpu *c) {
    u64 st = c->x[0], lr = c->x[30];
    char line[1024];
    int n = 0;
    u64 users = 0, rec = 0, key = 0;
    u64 slot = 0;   /* (main+0x593b580 is a GOT slot: it holds the variable's address, the variable the table's) */
    if (lua_ok(rt_module_main.base + 0x593b580, 8)) slot = *P(u64, rt_module_main.base + 0x593b580);
    if (slot && lua_ok(slot, 8)) users = *P(u64, slot);
    if (users && lua_ok(users + 0x7300, 4)) {
        int idx = *P(int, users + 0x7300);
        rec = idx == -1 ? users : users + 0xcc0 + 0xcc0ull * (u64)(unsigned)idx;
        if (lua_ok(rec + 0x28, 8)) key = *P(u64, rec + 0x28);
    }
    n += snprintf(line + n, sizeof line - n, "account key %#llx (%llu)", (unsigned long long)key, (unsigned long long)key);
    if (lua_ok(st, 0x40)) {
        u64 pb = *P(u64, st + 0x28), pe = *P(u64, st + 0x30), mb = *P(u64, st + 0x10), me = *P(u64, st + 0x18);
        n += snprintf(line + n, sizeof line - n, "; D %u; players:", *P(u8, st + 9));
        for (u64 e = pb; e < pe && e - pb < 0x330ull * 8 && lua_ok(e, 0x10) && n < 700; e += 0x330)
            n += snprintf(line + n, sizeof line - n, " %u/%#llx", *P(u32, e), (unsigned long long)*P(u64, e + 8));
        n += snprintf(line + n, sizeof line - n, "; matches:");
        for (u64 e = mb; e < me && e - mb < 0x40ull * 4 && lua_ok(e, 0x38) && n < 900; e += 0x40) {
            u64 lb = *P(u64, e + 0x28), le = *P(u64, e + 0x30);
            n += snprintf(line + n, sizeof line - n, " #%u round %u [", *P(u32, e), *P(u8, e + 8));
            for (u64 q = lb; q < le && q - lb < 16 && lua_ok(q, 4); q += 4) n += snprintf(line + n, sizeof line - n, "%s%u", q == lb ? "" : " ", *P(u32, q));
            n += snprintf(line + n, sizeof line - n, "]");
        }
    }
    /* (the server in this process answers the status with this key for the player's own entry: SSBU_T201_ACCOUNT,
     * unless set; it takes it from the next status on) */
    static u64 told;
    const char *acc = getenv("SSBU_T201_ACCOUNT");
    if (key && key != told && (!acc || !*acc || told)) {
        char kv[64];
        snprintf(kv, sizeof kv, "SSBU_T201_ACCOUNT=%llu", (unsigned long long)key);
#ifdef _WIN32
        _putenv(kv);
#else
        putenv(strdup(kv));   /* (putenv keeps the string: a copy, never freed - once per account key) */
#endif
        told = key;
        fprintf(stderr, "[tourney] the server's status now names this account key for the player (%s)\n", kv);
    }
    c->x[30] = lr;
    rt_lookup(tourney_check_original)(c);
    static volatile long lines;
    if (lines++ < 60) { fprintf(stderr, "[tourney] my-match check (from main+%#llx): %s -> %s\n", (unsigned long long)(lr - rt_module_main.base), line, c->x[0] & 1 ? "TRUE" : "false"); fflush(stderr); }
}
/* ---- (probe, SSBU_TOURNEY_PROBE=1) what the tourney's scene sequence waits for (13.0.5) ----
 * The sequence object (the waiting room's: it moved to the bracket scene once its gates passed and the my-match check
 * was TRUE) is caught at its handlers' entries (0x1554ac0 waiting, 0x1555530, 0x1555990 the gates and check, 0x1555dc0);
 * a thread then logs, twice a second and only when something changed: its handler (+0x1c8, a function in main),
 * +0x171, +0x1a4, +0xe0; the online manager OM = [[main+0x52c4c58]+8]: its error sink [OM+0x78] (+0x28 set: the
 * sequence leaves for its error path 0x1555040); the tourney manager M = [OM+0x98]: its state stack (+0x128, depth
 * +0x174), +0x178, +0x17c, pending +0x188, +0x189, +0x18a, C/D +0x548/+0x549, the time window +0x1e8/+0x1f0; and two
 * UI objects the gates wait on: [[main+0x532f828]+8] +0xf8, +0x142 and [[main+0x532f7b8]+8] +0x98. */
static u64 tw_obj, tw_orig[4];
static const u64 tw_at[4] = {0x1554ac0, 0x1555530, 0x1555990, 0x1555dc0};
static u64 tw_rd(u64 a, int n) {   /* (n bytes, little end; 0 if unmapped) */
    u64 v, w;
    if (!a || !kernel_read64(a & ~7ull, &v)) return 0;
    unsigned sh = (unsigned)(a & 7) * 8;
    if (sh && kernel_read64((a & ~7ull) + 8, &w)) v = v >> sh | w << (64 - sh); else if (sh) v >>= sh;
    return n == 8 ? v : v & ((1ull << (8 * n)) - 1);
}
/* An object's C++ class name from its vtable's typeinfo (vtable in main: [vt-8] the typeinfo, its +8 the mangled name);
 * "" when not an object of main's. */
static void tw_class(u64 obj, char *out, size_t cap) {
    u64 base = rt_module_main.base, vt = tw_rd(obj, 8), ti, nm;
    out[0] = 0;
    if (vt < base || vt >= base + 0x8000000 || !(ti = tw_rd(vt - 8, 8)) || ti < base || ti >= base + 0x8000000 || !(nm = tw_rd(ti + 8, 8))) return;
    size_t i = 0;
    for (; i + 1 < cap; i++) { char ch = (char)tw_rd(nm + i, 1); if (ch < 32 || ch > 126) break; out[i] = ch; }
    out[i] = 0;
}
/* The scene manager X = [[main+0x523cd78]+0x20] (gpu_news.c reads the current scene's record at X+0x60: a name at its
 * +0x10). Its first 0x200 bytes: every qword that points to a record with a name at +0x10 (a scene's record: the current
 * one, and, looked for, the one asked next), and the plain values (not pointers into the heap) by offset - logged when
 * they change, to tell the good blank scene before the bracket (about 0.1 s) from the one after a battle that never ends. */
static int tw_name(u64 p, char *out, size_t cap) {
    size_t i = 0;
    if (!p) return 0;
    for (; i + 1 < cap; i++) { char ch = (char)tw_rd(p + 0x10 + i, 1); if (ch < 32 || ch > 126) break; out[i] = ch; }
    out[i] = 0;
    return i >= 4 && tw_rd(p + 0x10 + i, 1) == 0;
}
static void tw_scenes(char *line, size_t cap) {
    u64 base = rt_module_main.base, q = tw_rd(base + 0x523cd78, 8), x = tw_rd(q + 0x20, 8);
    int n = snprintf(line, cap, "scene manager %#llx:", (unsigned long long)x);
    for (u64 off = 0; x && off < 0x200 && n < (int)cap - 120; off += 8) {
        char nm[48];
        u64 o = tw_rd(x + off, 8);
        if (tw_name(o, nm, sizeof nm)) n += snprintf(line + n, cap - n, " +%#llx -> \"%s\"", (unsigned long long)off, nm);
        else if (o && (o < 0x1000000000ull || o >> 48)) n += snprintf(line + n, cap - n, " +%#llx=%#llx", (unsigned long long)off, (unsigned long long)o);
    }
    for (u64 off = 0; q && off < 0x80 && n < (int)cap - 60; off += 8) {   /* (its root too) */
        u64 o = tw_rd(q + off, 8);
        if (o && (o < 0x1000000000ull || o >> 48)) n += snprintf(line + n, cap - n, " root+%#llx=%#llx", (unsigned long long)off, (unsigned long long)o);
    }
}
#define TW_HOOK(i) static void tw_entry##i(Cpu *c) { u64 lr = c->x[30]; \
    if (tw_obj != c->x[0]) { tw_obj = c->x[0]; fprintf(stderr, "[tourney] the scene sequence is %#llx (seen at main+%#llx)\n", (unsigned long long)tw_obj, (unsigned long long)tw_at[i]); } \
    c->x[30] = lr; rt_lookup(tw_orig[i])(c); }
TW_HOOK(0) TW_HOOK(1) TW_HOOK(2) TW_HOOK(3)
static int tq_entries(u64 S, char *out, size_t cap);
static void tq_scene(char name[32]);
static int tc_ring(char *out, size_t cap);
static DWORD WINAPI tw_main(LPVOID arg) {
    (void)arg;
    char last[4096] = "", line[4096];
    u64 base = rt_module_main.base;
    for (int quiet = 0;; Sleep(500)) {
        u64 o = tw_obj, h = o ? tw_rd(o + 0x1c8, 8) : 0;
        u64 om = tw_rd(tw_rd(base + 0x52c4c58, 8) + 8, 8), e = om ? tw_rd(om + 0x78, 8) : 0, m = om ? tw_rd(om + 0x98, 8) : 0;
        u64 x = tw_rd(tw_rd(base + 0x532f828, 8) + 8, 8), g = tw_rd(tw_rd(base + 0x532f7b8, 8) + 8, 8);
        int n = snprintf(line, sizeof line, "sequence %#llx: handler %s%#llx, +0x171 %llu, +0x1a4 %llu, +0xe0 %#llx; error sink +0x28 %#llx; ",
                         (unsigned long long)o, h >= base && h < base + 0x8000000 ? "main+" : "", (unsigned long long)(h >= base && h < base + 0x8000000 ? h - base : h),
                         (unsigned long long)(o ? tw_rd(o + 0x171, 1) : 0), (unsigned long long)(o ? tw_rd(o + 0x1a4, 1) : 0),
                         (unsigned long long)(o ? tw_rd(o + 0xe0, 8) : 0), (unsigned long long)(e ? tw_rd(e + 0x28, 8) : 0));
        if (m) {
            unsigned depth = (unsigned)tw_rd(m + 0x174, 4);
            n += snprintf(line + n, sizeof line - n, "manager stack [");
            for (unsigned i = 0; i <= depth && i < 8; i++) n += snprintf(line + n, sizeof line - n, "%s%u", i ? " " : "", (unsigned)tw_rd(m + 0x128 + 4 * i, 4));
            n += snprintf(line + n, sizeof line - n, "] depth %u, +0x178 %d, +0x17c %u, pending %u, +0x189 %u, +0x18a %u, C %u, D %u, window %#llx-%#llx; ",
                          depth, (int)tw_rd(m + 0x178, 4), (unsigned)tw_rd(m + 0x17c, 4), (unsigned)tw_rd(m + 0x188, 1), (unsigned)tw_rd(m + 0x189, 1),
                          (unsigned)tw_rd(m + 0x18a, 1), (unsigned)tw_rd(m + 0x548, 1), (unsigned)tw_rd(m + 0x549, 1),
                          (unsigned long long)tw_rd(m + 0x1e8, 8), (unsigned long long)tw_rd(m + 0x1f0, 8));
        }
        {
            u64 S = om ? tw_rd(om + 0x88, 8) : 0;
            if (S) {
                n += snprintf(line + n, sizeof line - n, "S +0x74 %u, +0x269c0 %#llx, queue ", (unsigned)tw_rd(S + 0x74, 4), (unsigned long long)tw_rd(S + 0x269c0, 8));
                n += tq_entries(S, line + n, sizeof line - n);
                n += snprintf(line + n, sizeof line - n, ", queue 2 size %llu; ", (unsigned long long)tw_rd(S + 0x26948, 8));
            }
        }
        { char r[256]; tc_ring(r, sizeof r); n += snprintf(line + n, sizeof line - n, "scene commands: %s; ", r); }
        snprintf(line + n, sizeof line - n, "UI +0xf8 %#llx +0x142 %llu, busy +0x98 %llu",
                 (unsigned long long)(x ? tw_rd(x + 0xf8, 8) : 0), (unsigned long long)(x ? tw_rd(x + 0x142, 1) : 0), (unsigned long long)(g ? tw_rd(g + 0x98, 1) : 0));
        {   /* (the scene manager's objects, when they change) */
            static char sc_last[2048];
            char sc[2048];
            tw_scenes(sc, sizeof sc);
            static char cur_last[32];
            char cur[32];
            tq_scene(cur);   /* (logged in a blank scene, and once as each named scene starts) */
            if (strcmp(sc, sc_last) && (!cur[0] || strcmp(cur, cur_last))) { fprintf(stderr, "[tourney] scenes (\"%s\"): %s\n", cur, sc); fflush(stderr); strcpy(sc_last, sc); }
            strcpy(cur_last, cur);
            char cls[96];
            tw_class(o, cls, sizeof cls);
            static char seq_last[96];
            if (strcmp(cls, seq_last)) { fprintf(stderr, "[tourney] the sequence object %#llx is now a %s\n", (unsigned long long)o, cls[0] ? cls : "(no class: freed or not an object)"); strcpy(seq_last, cls); }
        }
        {   /* (+0x17c and the UI's +0xf8 count frames: left out of the change test) */
            char *a = strstr(line, ", +0x17c "), *b = a ? strstr(a, ", pending") : NULL;
            if (a && b) memmove(a, b, strlen(b) + 1);
            a = strstr(line, "UI +0xf8 "); b = a ? strstr(a, " +0x142") : NULL;
            if (a && b) memmove(a + 3, b, strlen(b) + 1);
        }
        if (strcmp(line, last) || ++quiet >= 60) {   /* (a change, or every 30 s) */
            fprintf(stderr, "[tourney] watch: %s\n", line);
            fflush(stderr);
            strcpy(last, line);
            quiet = 0;
        }
    }
    return 0;
}
/* ---- (probe, SSBU_TOURNEY_PROBE=1) the online scene controller S = [OM+0x88] after a tourney battle ----
 * main+0x1692ac0 (S, kind, arg) queues a request on S (a deque of {u8 kind, u32 arg}: map +0x268f8, start +0x26910,
 * size +0x26918; a second deque's size at +0x26948). The waiting room queued (6, 0) just before the bracket scene;
 * after a battle the game stays on a blank scene. S's own update goes on (0x16a2da0 (S, 7, ..) is its gate: 0 while
 * either deque holds something). Logged: every request (its caller), the gate's answer when it changes, and on the
 * watch line S+0x74, both deques' sizes and the first queue's entries.
 * SSBU_TOURNEY_KICK=1 (a test): 3 s into the blank scene after a battle, with the tourney manager idle: (a) if a deque
 * holds something, it is emptied (its size set to 0); (c) 3 s later, if still blank, the waiting room's scene command
 * (main+0x138b9a0) is sent as its step main+0x1555090 does. Once per battle, on the game's thread (the frame end). */
static u64 tq_orig, tg_orig;
static u64 tq_S(void) {
    u64 om = tw_rd(tw_rd(rt_module_main.base + 0x52c4c58, 8) + 8, 8);
    return om ? tw_rd(om + 0x88, 8) : 0;
}
static void tq_scene(char name[32]) {   /* (as gpu_news.c: [[[main+0x523cd78]+0x20]+0x60]+0x10) */
    u64 p = tw_rd(tw_rd(tw_rd(rt_module_main.base + 0x523cd78, 8) + 0x20, 8) + 0x60, 8);
    int i = 0;
    for (; p && i < 31; i++) { char ch = (char)tw_rd(p + 0x10 + i, 1); if (ch < 32 || ch > 126) break; name[i] = ch; }
    name[i] = 0;
}
static int tq_entries(u64 S, char *out, size_t cap) {   /* (the first queue: "kind:arg" each, at most 8) */
    u64 size = tw_rd(S + 0x26918, 8), start = tw_rd(S + 0x26910, 8), map = tw_rd(S + 0x268f8, 8);
    int n = snprintf(out, cap, "%llu [", (unsigned long long)size);
    for (u64 i = 0; i < size && i < 8 && n < (int)cap - 32; i++) {
        u64 k = start + i, blk = tw_rd(map + (k >> 9) * 8, 8), e = blk ? tw_rd(blk + (k & 0x1ff) * 8, 8) : 0;
        n += snprintf(out + n, cap - n, "%s%u:%#x", i ? " " : "", (unsigned)(e & 0xff), (unsigned)(e >> 32));
    }
    n += snprintf(out + n, cap - n, "]");
    return n;
}
static void tq_push(Cpu *c) {
    u64 lr = c->x[30], S = c->x[0];
    unsigned kind = (unsigned)(c->x[1] & 0xff), arg = (unsigned)c->x[2];
    char before[160], sc[32];
    tq_entries(S, before, sizeof before);
    tq_scene(sc);
    c->x[30] = lr;
    rt_lookup(tq_orig)(c);
    static volatile long lines;
    if (lines++ < 400) {
        char after[160];
        tq_entries(S, after, sizeof after);
        fprintf(stderr, "[tourney] S request (%u, %#x) from main+%#llx%s, scene \"%s\": queue %s -> %s\n", kind, arg,
                (unsigned long long)(lr - rt_module_main.base), S == tq_S() ? "" : " (not S)", sc, before, after);
        fflush(stderr);
    }
}
static void tq_gate(Cpu *c) {
    u64 lr = c->x[30];
    unsigned w1 = (unsigned)c->x[1], w2 = (unsigned)(c->x[2] & 1);
    c->x[30] = lr;
    rt_lookup(tg_orig)(c);
    static unsigned last = 0xffffffff;
    unsigned now = w1 << 8 | w2 << 4 | (unsigned)(c->x[0] & 1);
    if (now != last) {
        last = now;
        fprintf(stderr, "[tourney] S gate 0x16a2da0 (S, %u, %u) -> %u (from main+%#llx)\n", w1, w2, (unsigned)(c->x[0] & 1), (unsigned long long)(lr - rt_module_main.base));
        fflush(stderr);
    }
}
/* Who takes S's requests off its queue: the queue's size watched at each frame end (the first frame it drops, with the
 * scene), and two suspects hooked - main+0x16955b0 (the deque's erase, also used by the push's dedupe) and main+0x1555090
 * (the waiting room's step that ran as (6, 0) went) - each logging the size before and after; main+0x16a20e0 (S's
 * update, reached through a pointer) counted, its calls a second logged with the scene. */
static u64 te_orig, tr_orig, tu_orig;
static volatile long tu_calls;
static void te_hook(Cpu *c) {
    u64 lr = c->x[30], a0 = c->x[0], S = tq_S(), b = S ? tw_rd(S + 0x26918, 8) : 0;
    c->x[30] = lr;
    rt_lookup(te_orig)(c);
    static volatile long lines;
    if (lines++ < 200) {
        char sc[32];
        tq_scene(sc);
        fprintf(stderr, "[tourney] deque erase 0x16955b0 (x0 %s%#llx) from main+%#llx, scene \"%s\": S queue size %llu -> %llu\n",
                S && a0 == S + 0x268f0 ? "S+0x268f0 " : S && a0 == S + 0x26920 ? "S+0x26920 " : "", (unsigned long long)a0,
                (unsigned long long)(lr - rt_module_main.base), sc, (unsigned long long)b, (unsigned long long)(S ? tw_rd(S + 0x26918, 8) : 0));
        fflush(stderr);
    }
}
static void tr_hook(Cpu *c) {
    u64 lr = c->x[30], o = c->x[0], S = tq_S(), b = S ? tw_rd(S + 0x26918, 8) : 0, h = tw_rd(o + 0x1c8, 8);
    c->x[30] = lr;
    rt_lookup(tr_orig)(c);
    u64 a = S ? tw_rd(S + 0x26918, 8) : 0, h2 = tw_rd(o + 0x1c8, 8), base = rt_module_main.base;
    static volatile long lines;
    if ((a != b || h != h2) && lines++ < 50) {
        fprintf(stderr, "[tourney] waiting-room step 0x1555090 (%#llx) from main+%#llx: S queue size %llu -> %llu, handler main+%#llx -> main+%#llx\n",
                (unsigned long long)o, (unsigned long long)(lr - base), (unsigned long long)b, (unsigned long long)a,
                (unsigned long long)(h - base), (unsigned long long)(h2 - base));
        fflush(stderr);
    }
}
static void tu_hook(Cpu *c) {
    u64 lr = c->x[30];
    static u64 lr_seen;
    if (lr != lr_seen) {
        lr_seen = lr;
        fprintf(stderr, "[tourney] S update 0x16a20e0 (x0 %#llx%s) called from main+%#llx\n", (unsigned long long)c->x[0],
                c->x[0] == tq_S() ? ": S" : "", (unsigned long long)(lr - rt_module_main.base));
        fflush(stderr);
    }
    tu_calls++;
    c->x[30] = lr;
    rt_lookup(tu_orig)(c);
}
/* The scene command the waiting room's step sends (main+0x1555090): an event {vtable main+0x5063bc0, [G+0xb98],
 * [G+0xba0]} (G = [[[main+0x52c3420]+8]]) to main+0x138b9a0, which, K = [[G+0xb98]], queues {kind 3, -1, 1} on
 * [K+0xa50]'s ring (capacity +0x148, count +0x150, head +0x160, 16-byte entries at +0x168) - or, with K+0xd3a 0, sets
 * [K+0x420]+0x263. The
 * PracticeScene -> bracket change followed it. Logged: each call (its caller, the scene, the ring before and after). */
static u64 tc_orig;
static u64 tc_G(void) { return tw_rd(tw_rd(tw_rd(rt_module_main.base + 0x52c3420, 8) + 8, 8), 8); }
static int tc_ring(char *out, size_t cap) {
    u64 G = tc_G(), K = G ? tw_rd(tw_rd(G + 0xb98, 8), 8) : 0, r = K ? tw_rd(K + 0xa50, 8) : 0;   /* (K = [[G+0xb98]]: the event's +8, read by 0x138b9a0) */
    if (!r) return snprintf(out, cap, "no ring (G %#llx, K %#llx)", (unsigned long long)G, (unsigned long long)K);
    u64 capn = tw_rd(r + 0x148, 8), cnt = tw_rd(r + 0x150, 8), head = tw_rd(r + 0x160, 8), d = tw_rd(r + 0x168, 8);
    int n = snprintf(out, cap, "K+0xd3a %u, ring %llu/%llu head %llu [", (unsigned)tw_rd(K + 0xd3a, 1), (unsigned long long)cnt, (unsigned long long)capn, (unsigned long long)head);
    for (u64 i = 0; capn && i < cnt && i < 6 && n < (int)cap - 48; i++) {
        u64 e = d + ((head + i) % capn) * 16;
        n += snprintf(out + n, cap - n, "%s%u:%#llx:%u", i ? " " : "", (unsigned)tw_rd(e, 4), (unsigned long long)tw_rd(e + 4, 8), (unsigned)tw_rd(e + 12, 1));
    }
    return n + snprintf(out + n, cap - n, "]");
}
static void tc_hook(Cpu *c) {
    u64 lr = c->x[30];
    char b[256], a[256], sc[32];
    tc_ring(b, sizeof b);
    tq_scene(sc);
    c->x[30] = lr;
    rt_lookup(tc_orig)(c);
    tc_ring(a, sizeof a);
    static volatile long lines;
    if (lines++ < 100) {
        fprintf(stderr, "[tourney] scene command 0x138b9a0 from main+%#llx, scene \"%s\": %s -> %s\n", (unsigned long long)(lr - rt_module_main.base), sc, b, a);
        fflush(stderr);
    }
}
static void tq_poll(Cpu *c, const u64 args[8], void *ctx) {
    (void)c; (void)args; (void)ctx;
    static u64 last_size, frame, sec_frame;
    static long last_calls;
    static char last_sc[32];
    u64 S = tq_S();
    char sc[32];
    tq_scene(sc);
    frame++;
    if (S) {
        u64 n = tw_rd(S + 0x26918, 8), n2 = tw_rd(S + 0x26948, 8);
        if (n < last_size) { fprintf(stderr, "[tourney] S queue drained %llu -> %llu at frame %llu, scene \"%s\" (queue 2 size %llu)\n",
                                     (unsigned long long)last_size, (unsigned long long)n, (unsigned long long)frame, sc, (unsigned long long)n2); fflush(stderr); }
        last_size = n;
    }
    if (strcmp(sc, last_sc)) { strcpy(last_sc, sc); sec_frame = 0; }
    if (++sec_frame % 60 == 0 && (!sc[0] || sec_frame <= 600)) {   /* (each second: in a blank scene, and the first 10 s of each scene) */
        long calls = tu_calls;
        fprintf(stderr, "[tourney] S update calls in the last second: %ld (scene \"%s\", %llu s in)\n", calls - last_calls, sc, (unsigned long long)(sec_frame / 60));
        last_calls = calls;
        fflush(stderr);
    }
}
/* The tourney sequence scene T (OnlineMeleeTournamentSequenceScene: vtable main+0x50b94b8, created by main+0x22d6fd0)
 * and its 25-state machine ST = [T+0xe8] (stack of u32 at +0x1c8, top index +0x214, current +0x218, frames +0x21c,
 * previous +0x220, state i's update at +0x38+16*i). T is caught at its per-frame entries (main+0x22defb0, the base
 * slot 5 of every sequence; main+0x2387c70, T's slot 12); main+0x22e0470 (slot 18, run when T has no child) counted;
 * main+0x17f4bb0 (a scene change message) logged with its caller. At each frame end, a line when anything changes: T's
 * +0xe0/+0xe1/+0xe4, its child (C = [T+0x78]: +0x60, +0x30, +0x38; [[T+0x70]+0x10]), ST's stack and state, the gate
 * bytes B = [[main+0x532f7c8]+8] +0x69/+0x6a/+0x6b, and the round the last push gave (R, the tourney component's
 * +0x13c: table [main+0x533a0b8], 8 entries of 0x18, key 0x6f04cf59f) against the manager's D (M+0x549). */
static u64 ts_T, ts5_orig, ts12_orig, ts18_orig, tsm_orig;
static volatile long ts5_n, ts12_n, ts18_n;
static void ts_catch(u64 x0) { if (tw_rd(x0, 8) == rt_module_main.base + 0x50b94b8 && ts_T != x0) { ts_T = x0; fprintf(stderr, "[tourney] the tourney sequence scene T is %#llx\n", (unsigned long long)x0); fflush(stderr); } }
static void ts5_hook(Cpu *c) { u64 lr = c->x[30]; ts_catch(c->x[0]); if (c->x[0] == ts_T) ts5_n++; c->x[30] = lr; rt_lookup(ts5_orig)(c); }
static void ts12_hook(Cpu *c) { u64 lr = c->x[30]; ts_catch(c->x[0]); ts12_n++; c->x[30] = lr; rt_lookup(ts12_orig)(c); }
static void ts18_hook(Cpu *c) { u64 lr = c->x[30]; if (c->x[0] == ts_T) ts18_n++; c->x[30] = lr; rt_lookup(ts18_orig)(c); }
static void tsm_hook(Cpu *c) {
    u64 lr = c->x[30];
    static volatile long lines;
    if (lines++ < 60) {
        char sc[32];
        tq_scene(sc);
        fprintf(stderr, "[tourney] scene change message 0x17f4bb0 (x0 %#llx, x1 %#llx, x2 %#llx) from main+%#llx, scene \"%s\"\n", (unsigned long long)c->x[0],
                (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)(lr - rt_module_main.base), sc);
        fflush(stderr);
    }
    c->x[30] = lr;
    rt_lookup(tsm_orig)(c);
}
static int ts_R(void) {
    u64 t = tw_rd(rt_module_main.base + 0x533a0b8, 8);
    for (int i = 0; t && i < 8; i++) {
        u64 e = t + 0x18 * (u64)i;
        if ((tw_rd(e, 8) & 0xffffffffffull) == 0x6f04cf59full) { u64 o = tw_rd(tw_rd(e + 8, 8) + 0x10, 8); return o ? (int)tw_rd(o + 0x13c, 1) : -2; }
    }
    return -1;
}
static int ts_tree(u64 ST, char *line, size_t cap);
static void ts_line(char *line, size_t cap) {
    u64 base = rt_module_main.base, T = ts_T;
    int n = snprintf(line, cap, "T %#llx", (unsigned long long)T);
    if (T && tw_rd(T, 8) == base + 0x50b94b8) {
        u64 C = tw_rd(T + 0x78, 8), ch = C ? tw_rd(C + 0x60, 8) : 0, ST = tw_rd(T + 0xe8, 8);
        u64 chv = ch ? tw_rd(ch, 8) : 0;
        n += snprintf(line + n, cap - n, ": +0xe0 %u +0xe1 %u +0xe4 %d; child %#llx (vt %s%#llx), C+0x30 %#llx C+0x38 %#llx, [[T+0x70]+0x10] %#llx",
                      (unsigned)tw_rd(T + 0xe0, 1), (unsigned)tw_rd(T + 0xe1, 1), (int)tw_rd(T + 0xe4, 4), (unsigned long long)ch,
                      chv >= base && chv < base + 0x8000000 ? "main+" : "", (unsigned long long)(chv >= base && chv < base + 0x8000000 ? chv - base : chv),
                      (unsigned long long)(C ? tw_rd(C + 0x30, 8) : 0), (unsigned long long)(C ? tw_rd(C + 0x38, 8) : 0), (unsigned long long)tw_rd(tw_rd(T + 0x70, 8) + 0x10, 8));
        if (ST) {
            unsigned d = (unsigned)tw_rd(ST + 0x214, 4), cur = (unsigned)tw_rd(ST + 0x218, 4);
            n += snprintf(line + n, cap - n, "; states [");
            for (unsigned i = 0; i <= d && i < 0x13; i++) n += snprintf(line + n, cap - n, "%s%d", i ? " " : "", (int)tw_rd(ST + 0x1c8 + 4 * i, 4));
            u64 h = cur < 25 ? tw_rd(ST + 0x38 + 16 * cur, 8) : 0;
            n += snprintf(line + n, cap - n, "] current %d (main+%#llx), previous %d, +0x224 %u", (int)cur, (unsigned long long)(h ? h - base : 0), (int)tw_rd(ST + 0x220, 4), (unsigned)tw_rd(ST + 0x224, 1));
            if (cur == 17 || cur == 15) n += ts_tree(ST, line + n, cap - n);
        }
    }
    u64 B = tw_rd(tw_rd(base + 0x532f7c8, 8) + 8, 8), om = tw_rd(tw_rd(base + 0x52c4c58, 8) + 8, 8), M = om ? tw_rd(om + 0x98, 8) : 0;
    snprintf(line + n, cap - n, "; B %u/%u/%u; R %d, D %d, M +0x18a %d", B ? (unsigned)tw_rd(B + 0x69, 1) : 9, B ? (unsigned)tw_rd(B + 0x6a, 1) : 9, B ? (unsigned)tw_rd(B + 0x6b, 1) : 9,
             ts_R(), M ? (int)tw_rd(M + 0x549, 1) : -1, M ? (int)tw_rd(M + 0x18a, 1) : -1);
}
/* What the post-battle state 17 (main+0x23825a0) checks, read the way main+0x239acc0 reads it: the bracket tree
 * G2 = [[main+0x5329740]+8] (+4 the rounds; round r's nodes at [G2+8+0x18r] .. [+0x10]: 16-byte shared pointers; a node:
 * +4 its kind, +0x50 the decided slot (-1 not yet), its children's slots at +0x10 (nodes, kind != 0) or +0x38 (u32s);
 * the players at [G2+0x80], 0x820 each: +0x810 this console's, +0x81c the pid), r = ST+0x228; and the manager's copy
 * of the last status's matches (M+0x550, 0x40 each: +0 key, +4 next key, +8 round, +9 state, pids at +0x28). */
static int ts_kids(u64 node, int *out, int max) {
    int n = 0;
    if (tw_rd(node + 4, 4)) {
        for (u64 b = tw_rd(node + 0x10, 8), e = tw_rd(node + 0x18, 8); b && b < e && n < max; b += 16) out[n++] = (int)tw_rd(tw_rd(b, 8) + 0x50, 4);
    } else {
        for (u64 b = tw_rd(node + 0x38, 8), e = tw_rd(node + 0x40, 8); b && b < e && n < max; b += 4) out[n++] = (int)tw_rd(b, 4);
    }
    return n;
}
static int ts_tree(u64 ST, char *line, size_t cap) {
    u64 base = rt_module_main.base, G2 = tw_rd(tw_rd(base + 0x5329740, 8) + 8, 8);
    int n = snprintf(line, cap, "; r %d", ST ? (int)tw_rd(ST + 0x228, 4) : -9);
    if (!G2) return n + snprintf(line + n, cap - n, ", no tree");
    int rounds = (int)tw_rd(G2 + 4, 4), me = -1, np = 0;
    for (u64 b = tw_rd(G2 + 0x80, 8), e = tw_rd(G2 + 0x88, 8), i = 0; b && b + i * 0x820 < e && i < 64; i++, np++)
        if (me < 0 && tw_rd(b + i * 0x820 + 0x810, 1)) me = (int)i;
    n += snprintf(line + n, cap - n, ", tree: %d rounds, %d players, this console's slot %d (pid %u)", rounds, np, me,
                  me >= 0 ? (unsigned)tw_rd(tw_rd(G2 + 0x80, 8) + (u64)me * 0x820 + 0x81c, 4) : 0);
    for (int r = 0; r < rounds && r < 6 && n < (int)cap - 200; r++) {
        n += snprintf(line + n, cap - n, "; round %d:", r);
        for (u64 b = tw_rd(G2 + 8 + 0x18 * (u64)r, 8), e = tw_rd(G2 + 0x10 + 0x18 * (u64)r, 8); b && b < e && n < (int)cap - 80; b += 16) {
            u64 node = tw_rd(b, 8);
            int kids[8], k = ts_kids(node, kids, 8);
            n += snprintf(line + n, cap - n, " {kind %u, decided %d, children", (unsigned)tw_rd(node + 4, 4), (int)tw_rd(node + 0x50, 4));
            for (int i = 0; i < k; i++) n += snprintf(line + n, cap - n, " %d", kids[i]);
            n += snprintf(line + n, cap - n, "}");
        }
    }
    u64 om = tw_rd(tw_rd(base + 0x52c4c58, 8) + 8, 8), M = om ? tw_rd(om + 0x98, 8) : 0;
    if (M) {
        n += snprintf(line + n, cap - n, "; status E %u, matches", (unsigned)tw_rd(M + 0x54c, 4));
        for (u64 b = tw_rd(M + 0x550, 8), e = tw_rd(M + 0x558, 8), i = 0; b && b + i * 0x40 < e && i < 8 && n < (int)cap - 80; i++) {
            u64 rc = b + i * 0x40;
            n += snprintf(line + n, cap - n, " #%u->%u r%u s%u [", (unsigned)tw_rd(rc, 4), (unsigned)tw_rd(rc + 4, 4), (unsigned)tw_rd(rc + 8, 1), (unsigned)tw_rd(rc + 9, 1));
            for (u64 q = tw_rd(rc + 0x28, 8), qe = tw_rd(rc + 0x30, 8); q && q < qe && q - tw_rd(rc + 0x28, 8) < 16; q += 4)
                n += snprintf(line + n, cap - n, "%s%u", q == tw_rd(rc + 0x28, 8) ? "" : " ", (unsigned)tw_rd(q, 4));
            n += snprintf(line + n, cap - n, "]");
        }
    }
    return n;
}
/* An eliminated player watching (the tourney sequence's state 21, the replay select over the bracket, main+0x2384610):
 * the server pushes each round's close (201000, its round stored at R), but nothing on that screen asks the tourney
 * manager to fetch the status - its idle state (main+0x16c3c00) polls only with its pending byte M+0x188 set, which the
 * battle states set (two-window run with 0040, 2026-12-15: R went 2, 3, D stayed 1, the bracket stood at round 1). So
 * with a newer round pushed than the status's (D < R) and the manager idle, the pending byte is set: the idle state
 * then pushes its poll (state 6) as after a battle. Once per round. SSBU_TOURNEY_WATCH_KICK=0: off. On by default (13.0.5, a
 * private room's settings):
 * without the probe, only what it needs - T caught at slots 5 and 12, and this at each frame's end (ts_kick_frame);
 * outside the Tourney sequence it returns at its first test. */
static void ts_watch_kick(void) {
    static int off = -1, kicked = -1;
    static u64 kicked_T;
    if (off < 0) { const char *e = getenv("SSBU_TOURNEY_WATCH_KICK"); off = e && !strcmp(e, "0"); }
    u64 base = rt_module_main.base, T = ts_T;
    if (off || !T || tw_rd(T, 8) != base + 0x50b94b8) return;
    if (T != kicked_T) { kicked_T = T; kicked = -1; }   /* (another Tourney's sequence: its rounds count afresh) */
    u64 ST = tw_rd(T + 0xe8, 8);
    if (!ST || (int)tw_rd(ST + 0x218, 4) != 21) return;
    u64 om = tw_rd(tw_rd(base + 0x52c4c58, 8) + 8, 8), M = om ? tw_rd(om + 0x98, 8) : 0;
    if (!M) return;
    int R = ts_R(), D = (int)tw_rd(M + 0x549, 1);
    if (R < 0 || R == 0xff || D == 0xff) return;
    if (D >= R) { kicked = -1; return; }   /* (the status caught up: a later Tourney's round of the same number is kicked too) */
    if (R == kicked) return;
    if (tw_rd(M + 0x178, 4) != 0 || tw_rd(M + 0x174, 4) != 0 || tw_rd(M + 0x188, 1)) return;
    st8(M + 0x188, 1);
    kicked = R;
    fprintf(stderr, "[tourney] watching: round %d pushed, the status still at %d: the manager's pending byte set (it polls)\n", R, D);
    fflush(stderr);
}
/* (a Tourney's stage: Final Destination) While the Tourney sequence is up, the stage screen's choice in use (13.0.5
 * 0x710530a7c0, three entries of 0x20 bytes, the index at 0x710530a968: + 0 ui_stage id, + 8 the form) is kept at
 * ui_stage_end in its normal form, so the stage the sequence takes for its match is Final Destination: the event's stage
 * list is not followed as sent, and at the match's set-up (hle_rb_core.c tourney_stage_force) the stage was already in the
 * match block (2026-12-20 logs: the choice there named the stage the fight was on). Written only when it differs, and the
 * same on every game. SSBU_TOURNEY_STAGE=off: the game's own pick. */
static void ts_stage_keep(void) {
    static int off = -1;
    static u64 told_T;
    if (off < 0) { const char *e = getenv("SSBU_TOURNEY_STAGE"); off = e && (!strcmp(e, "off") || !strcmp(e, "0")); }
    u64 T = ts_T;
    if (off || !T || tw_rd(T, 8) != rt_module_main.base + 0x50b94b8) return;
    u64 base = rt_module_main.base;
    u32 cur = (u32)tw_rd(base + 0x530a968, 4);
    u64 e = base + 0x530a7c0 + 0x20ull * (cur < 3 ? cur : 0);
    u64 id = tw_rd(e, 8), end = 0x6900000c40bf5050ull;   /* (0x69 << 56 | hash40("ui_stage_end")) */
    u32 form = (u32)tw_rd(e + 8, 4);
    {   /* (to learn where a Tourney's stage is decided: the match block's stage id and this choice, logged as they change) */
        static u64 was_id; static u32 was_block = 0xfffffffeu; static int said;
        u32 block = (u32)tw_rd(base + 0x52c51b0 + 0x420, 4);
        if ((block != was_block || id != was_id) && said < 60) {
            said++;
            fprintf(stderr, "[tourney] stage: the match block's stage id %#x, the choice %u %#llx form %u\n", block, cur, (unsigned long long)id, form);
            fflush(stderr);
        }
        was_block = block; was_id = id;
    }
    if (!(id >> 56 == 0x69) || (id == end && form == 0)) return;
    st64(e, end); st32(e + 8, 0);
    static int n;
    if (told_T != T || n < 20) { told_T = T; n++; fprintf(stderr, "[tourney] stage: the choice %u was %#llx form %u: Final Destination kept there while the Tourney is up (SSBU_TOURNEY_STAGE=off: the game's own)\n", cur, (unsigned long long)id, form); fflush(stderr); }
}
static void ts_kick_frame(Cpu *c, const u64 args[8], void *ctx) { (void)c; (void)args; (void)ctx; ts_stage_keep(); ts_watch_kick(); }
static void ts_poll(Cpu *c, const u64 args[8], void *ctx) {
    (void)c; (void)args; (void)ctx;
    static char last[4096];
    static u64 frame;
    char line[4096], sc[32];
    frame++;
    ts_stage_keep();
    ts_watch_kick();
    ts_line(line, sizeof line);
    if (strcmp(line, last)) {
        tq_scene(sc);
        fprintf(stderr, "[tourney] seq (frame %llu, scene \"%s\"): %s\n", (unsigned long long)frame, sc, line);
        fflush(stderr);
        strcpy(last, line);
    }
    if (frame % 60 == 0) {
        tq_scene(sc);
        if (!sc[0]) { fprintf(stderr, "[tourney] seq calls in the last second (blank scene): slot 5 %ld, slot 12 %ld, slot 18 %ld\n", ts5_n, ts12_n, ts18_n); fflush(stderr); }
        ts5_n = ts12_n = ts18_n = 0;
    }
}
static struct { int melee, blank, stage; } tk;
static void tq_kick(Cpu *c, const u64 args[8], void *ctx) {
    (void)args; (void)ctx;
    char sc[32];
    tq_scene(sc);
    if (!strcmp(sc, "MeleeScene")) { tk.melee = 1; tk.blank = 0; tk.stage = 0; return; }
    if (!tk.melee || sc[0]) { tk.blank = 0; return; }
    if (++tk.blank < 180) return;
    u64 base = rt_module_main.base, om = tw_rd(tw_rd(base + 0x52c4c58, 8) + 8, 8);
    u64 S = om ? tw_rd(om + 0x88, 8) : 0, M = om ? tw_rd(om + 0x98, 8) : 0, E = om ? tw_rd(om + 0x78, 8) : 0;
    if (!S || !M || !lua_ok(S + 0x26948, 8)) return;
    if (tw_rd(M + 0x174, 4) || tw_rd(M + 0x128, 4) || tw_rd(M + 0x188, 1) || !tw_rd(M + 0x189, 1) || (E && tw_rd(E + 0x28, 8))) return;
    u64 q1 = tw_rd(S + 0x26918, 8), q2 = tw_rd(S + 0x26948, 8);
    if (tk.stage == 0) {
        tk.stage = 1;
        if (q1 || q2) {
            char e[160];
            tq_entries(S, e, sizeof e);
            fprintf(stderr, "[tourney] kick (a): 3 s blank after the battle, the tourney manager idle; S's queues hold %s and %llu: emptied\n", e, (unsigned long long)q2);
            if (q1) st64(S + 0x26918, 0);
            if (q2) st64(S + 0x26948, 0);
        } else fprintf(stderr, "[tourney] kick (a): 3 s blank after the battle, the tourney manager idle; S's queues are empty: nothing to empty\n");
        fflush(stderr);
        tk.blank = 0;
        return;
    }
    if (tk.stage == 1) {
        tk.stage = 2;
        char b[256];
        tc_ring(b, sizeof b);
        u64 G = tc_G();
        fprintf(stderr, "[tourney] kick (c): still blank 3 s later: the waiting room's scene command (main+0x138b9a0), as before the bracket; %s\n", b);
        fflush(stderr);
        if (!G) { tk.melee = 0; return; }
        Cpu saved = *c;
        u64 sp = (c->sp - 0x100) & ~15ull, ev = sp + 0x40;   /* (the event on the guest stack, as 0x1555090's sp+8) */
        st64(ev, base + 0x5063bc0);
        st64(ev + 8, tw_rd(G + 0xb98, 8));
        st64(ev + 16, tw_rd(G + 0xba0, 4));
        c->x[0] = ev;
        c->sp = sp;
        rt_call(c, base + 0x138b9a0);
        *c = saved;
        tc_ring(b, sizeof b);
        fprintf(stderr, "[tourney] kick (c): sent; %s\n", b);
        fflush(stderr);
        tk.melee = 0;   /* (once per battle) */
    }
}
static void tq_install(void) {
    tq_orig = rt_hook_function(rt_module_main.base + 0x1692ac0, rt_native(tq_push, "online scene request (probe)"));
    tg_orig = rt_hook_function(rt_module_main.base + 0x16a2da0, rt_native(tq_gate, "online scene gate (probe)"));
    tc_orig = rt_hook_function(rt_module_main.base + 0x138b9a0, rt_native(tc_hook, "scene command (probe)"));
    te_orig = rt_hook_function(rt_module_main.base + 0x16955b0, rt_native(te_hook, "online scene deque erase (probe)"));
    tr_orig = rt_hook_function(rt_module_main.base + 0x1555090, rt_native(tr_hook, "waiting-room step (probe)"));
    tu_orig = rt_hook_function(rt_module_main.base + 0x16a20e0, rt_native(tu_hook, "online scene update (probe)"));
    frame_hook_add(FRAME_HOOK_END, 299, NULL, tq_poll, NULL);
    ts5_orig = rt_hook_function(rt_module_main.base + 0x22defb0, rt_native(ts5_hook, "sequence slot 5 (probe)"));
    ts12_orig = rt_hook_function(rt_module_main.base + 0x2387c70, rt_native(ts12_hook, "tourney sequence slot 12 (probe)"));
    ts18_orig = rt_hook_function(rt_module_main.base + 0x22e0470, rt_native(ts18_hook, "sequence slot 18 (probe)"));
    tsm_orig = rt_hook_function(rt_module_main.base + 0x17f4bb0, rt_native(tsm_hook, "scene change message (probe)"));
    frame_hook_add(FRAME_HOOK_END, 298, NULL, ts_poll, NULL);
    fprintf(stderr, "[tourney] SSBU_TOURNEY_PROBE=1: the tourney sequence watched; hooks: slot 5 %s, slot 12 %s, slot 18 %s, scene change %s\n",
            ts5_orig ? "ok" : "failed", ts12_orig ? "ok" : "failed", ts18_orig ? "ok" : "failed", tsm_orig ? "ok" : "failed");
    fprintf(stderr, "[tourney] SSBU_TOURNEY_PROBE=1: S's queue drain watched; hooks: scene command %s, erase %s, waiting-room step %s, S update %s\n",
            tc_orig ? "ok" : "failed", te_orig ? "ok" : "failed", tr_orig ? "ok" : "failed", tu_orig ? "ok" : "failed");
    const char *k = getenv("SSBU_TOURNEY_KICK");
    int kick = k && !strcmp(k, "1");
    if (kick) frame_hook_add(FRAME_HOOK_END, 300, NULL, tq_kick, NULL);
    fprintf(stderr, "[tourney] SSBU_TOURNEY_PROBE=1: the online scene controller's requests %s%s\n", tq_orig && tg_orig ? "are logged" : "could not all be hooked",
            kick ? "; SSBU_TOURNEY_KICK=1: kicked after a battle" : "");
}
static void tourney_watch_install(void) {
    static GuestFn *const fns[4] = {tw_entry0, tw_entry1, tw_entry2, tw_entry3};
    for (int i = 0; i < 4; i++) tw_orig[i] = rt_hook_function(rt_module_main.base + tw_at[i], rt_native(fns[i], "tourney scene sequence (probe)"));
    tq_install();
    CloseHandle(CreateThread(NULL, 0, tw_main, NULL, 0, NULL));
    fprintf(stderr, "[tourney] SSBU_TOURNEY_PROBE=1: the scene sequence and the tourney manager are watched\n");
}
/* (the default, no probe) An eliminated player's bracket moves on (ts_watch_kick): its hooks alone, nothing logged. */
static void tourney_kick_install(void) {
    if (!tourney_room_set()) return;   /* (installed for the stage keep too: SSBU_TOURNEY_WATCH_KICK=0 turns off the kick alone, ts_watch_kick) */
    ts5_orig = rt_hook_function(rt_module_main.base + 0x22defb0, rt_native(ts5_hook, "sequence slot 5 (Tourney watch)"));
    ts12_orig = rt_hook_function(rt_module_main.base + 0x2387c70, rt_native(ts12_hook, "tourney sequence slot 12 (Tourney watch)"));
    int framed = (ts5_orig || ts12_orig) && frame_hook_add(FRAME_HOOK_END, 298, NULL, ts_kick_frame, NULL);
    fprintf(stderr, "[tourney] watching a bracket after elimination: %s (SSBU_TOURNEY_WATCH_KICK=0: off)\n",
            framed ? "the status is fetched each round" : "could not be hooked: off");
}
static void tourney_probe_install(void) {
    const char *on = getenv("SSBU_TOURNEY_PROBE");
    if (!on || strcmp(on, "1")) { tourney_kick_install(); return; }
    if (!is_1305()) {
        fprintf(stderr, "[tourney] SSBU_TOURNEY_PROBE=1: not 13.0.5's main: no probe\n");
        return;
    }
    tourney_check_original = rt_hook_function(rt_module_main.base + TOURNEY_CHECK, rt_native(tourney_check, "tourney my-match check (probe)"));
    fprintf(stderr, "[tourney] SSBU_TOURNEY_PROBE=1: the my-match check (main+0x172bcc0) %s\n", tourney_check_original ? "is logged" : "could not be hooked");
    tourney_watch_install();
}

void service_probe_install(void) {
    static int done;
    if (done) return;
    done = 1;
    lua_probe_install();
    time_probe_install();
    tourney_probe_install();
    const char *mp = getenv("SSBU_MSG_PROBE");
    if (mp && !strcmp(mp, "1")) {
        msg_trace = getenv("SSBU_MSG_TRACE");
        msg_original[1] = rt_hook_function(MSG_GET, rt_native(msg_get, "message label text (probe)"));
        msg_original[0] = rt_hook_function(MSG_HAS, rt_native(msg_has, "message label exists (probe)"));
        fprintf(stderr, "[msg] SSBU_MSG_PROBE=1: label text %s, label exists %s%s%s\n", msg_original[1] ? "logged" : "NOT HOOKED",
                msg_original[0] ? "logged" : "NOT HOOKED", msg_trace && *msg_trace ? "; call chains of labels holding " : "",
                msg_trace && *msg_trace ? msg_trace : "");
        if (!msg_original[1]) msg_original[1] = MSG_GET;
        if (!msg_original[0]) msg_original[0] = MSG_HAS;
    }
    const char *on = getenv("SSBU_SERVICE_PROBE"), *f = getenv("SSBU_SERVICE_FORCE");
    if (!on || strcmp(on, "1")) return;
    if (f && *f) service_force = (int)strtol(f, NULL, 0);
    service_open_original = rt_hook_function(SERVICE_OPEN, rt_native(service_open, "online service open (probe)"));
    fprintf(stderr, "[service] SSBU_SERVICE_PROBE=1: %s%s\n", service_open_original ? "every call of main+0x1797350 is logged" :
            "main+0x1797350 is not the start of a function here: no probe", service_force >= 0 && service_open_original ? " (SSBU_SERVICE_FORCE on)" : "");
}

/* (records, row) -> show this row of the Records */
/* signature: 16 words, sha256 f5346fbd00dc9edf */
HLE_WRAP(7102309fc0) {
    const u32 *row = P(u32, c->x[1]);
    int elite = row[0] == 5 && (row[1] == 9 || row[1] == 10);
    f_7102309fc0_orig(c);
    if (elite && !elite_game()) c->x[0] = 0;
}
/* (std::vector<u64> *out): the ids of all milestones, in the page's order */
#define MILESTONE_ELITE 0xAF00002A4CC5A03Full
/* signature: 16 words, sha256 f94ade3d00249a65 */
HLE_WRAP(71032793f0) {
    u64 out = c->x[0];
    f_71032793f0_orig(c);
    if (elite_game()) return;
    u64 at = P(u64, out)[0], end = P(u64, out)[1], to = at;
    for (; at < end; at += 8) {
        u64 id = *P(u64, at);
        if ((id & 0xFF0000FFFFFFFFFFull) == MILESTONE_ELITE) continue;
        if (to != at) *PW(u64, to) = id;
        to += 8;
    }
    if (to != end) *PW(u64, out + 8) = to;
}
/* The replays' label of an Elite Smash match, cut to Quickplay's (host.c, before the game's threads start) */
#define REPLAY_ELITE 0x43ad282ull
void elite_names_off(void) {
    static const char elite[] = "mnu_replay_detail_anyone_vip";
    u64 at = rt_module_main.base + REPLAY_ELITE;
    if (elite_game() || rt_module_main.image_size < REPLAY_ELITE + sizeof elite || memcmp(P(char, at), elite, sizeof elite)) return;
    *PW(char, at + sizeof elite - 1 - 4) = 0;
}
