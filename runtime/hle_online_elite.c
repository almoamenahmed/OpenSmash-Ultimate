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
void service_probe_install(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *on = getenv("SSBU_SERVICE_PROBE"), *f = getenv("SSBU_SERVICE_FORCE");
    if (!on || strcmp(on, "1")) return;
    if (f && *f) service_force = (int)strtol(f, NULL, 0);
    service_open_original = rt_hook_function(SERVICE_OPEN, rt_native(service_open, "online service open (probe)"));
    fprintf(stderr, "[service] SSBU_SERVICE_PROBE=1: %s%s\n", service_open_original ? "every call of main+0x1797350 is logged" :
            "main+0x1797350 is not the start of a function here: no probe", service_force >= 0 && service_open_original ? " (SSBU_SERVICE_FORCE on)" : "");
}
