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
 * SSBU_ELITE_SMASH=game: the game's own checks (tests). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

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
        char ch = *P(const char, a);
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

void service_probe_install(void) {
    static int done;
    if (done) return;
    done = 1;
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
