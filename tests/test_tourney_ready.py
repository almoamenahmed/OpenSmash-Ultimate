"""(tourney v16) The ready list: the server game's TT_ROSTER each second (hle_online.c roster_send), every game's box at
the top right (gpu_overlay.c tourney_box, both renderers), the start rule (net_nex_core.c t201_room_view, nex_t201_tick)
and the organizer's F12. The wiring is read as text; the rule itself is exercised by the bracket harness."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(encoding='utf-8-sig')


def body(src, head):
    a = src.index(head)
    return src[a:src.index('\n}\n', a)]


class TourneyReady(unittest.TestCase):
    def test_box_in_both_renderers(self):
        ovl = read('runtime/gpu_overlay.c')
        self.assertEqual(ovl.count('int tw = !menu && tourney_wanted();'), 2)
        self.assertEqual(ovl.count('if (tw) tourney_box('), 2)
        self.assertEqual(ovl.count('!fping && !msg && !tw) return'), 2)
        w = body(ovl, 'static int tourney_wanted(void) {')
        self.assertIn('online_tourney_wait_text(tw_text, sizeof tw_text)', w)
        self.assertIn('!game_fight_on()', w)
        self.assertNotIn('display_net_ping', w)
        self.assertIn('ui_text_columns(tw_text)', body(ovl, 'static void tourney_box(float w, float top) {'))
        self.assertIn('int online_tourney_wait_text(char *out, size_t n) { (void)out; (void)n; return 0; }', read('tools/dev/ui_overlay_test.c'))

    def test_roster_sent_and_taken(self):
        on = read('runtime/hle_online.c')
        self.assertIn('TT_DGRAM_BACK, TT_ROSTER };', on)
        members = body(on, 'static void tunnel_members(void) {')
        self.assertLess(members.index('roster_send(nex_srv, m, n);'), members.index('if (n <= 0) return;'))
        pkt = body(on, 'static void tunnel_packet(NexServer *ns, const TunPacket *q, u64 now) {')
        self.assertLess(pkt.index('if (p[1] == TT_ROSTER) {'), pkt.index('tunnel_mode == TUN_MODE_SERVER'))
        take = body(on, 'static void roster_take(const u8 *p, u32 len, int server) {')
        self.assertIn('if (n > ROSTER_MAX || 10 + 5u * (u32)n > len) return;', take)
        # (an older build's tun_on_packet drops it: OPEN .. RESET only)
        self.assertIn("p[1] < TT_OPEN || p[1] > TT_RESET) return 0;", on)
        self.assertIn('#define VK_F12 0x7B', read('runtime/linux/include/windows.h'))

    def test_fill_defaults(self):
        on = read('runtime/hle_online.c')
        d = body(on, 'static void tourney_server_defaults(void) {')
        self.assertIn('{"SSBU_T201_FILL_SECONDS", "600"}', d)
        self.assertLess(d.index('env_default("SSBU_T201_FILL_SECONDS", "60"'), d.index('for (size_t i = 0;'))

    def test_start_rule(self):
        core = read('runtime/net_nex_core.c')
        view = body(core, 'static int t201_room_view(NexServer *s, uint8_t *flags, int *joined) {')
        self.assertIn('p->left || p->detached || p->out || p->gone_at > 0', view)
        self.assertIn('if (s->now - g->room_at > T201_ROOM_STALE)', view)
        tick = body(core, 'void nex_t201_tick(NexServer *s) {')
        self.assertIn('int all = expected >= 2 && joined >= expected', tick)
        self.assertIn('if (t->np < 2) {', tick)


if __name__ == '__main__':
    unittest.main()
