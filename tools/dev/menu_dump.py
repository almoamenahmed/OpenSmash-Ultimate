#!/usr/bin/env python3
"""Dump the menus' Lua scripts and texts from the game's data.arc, to find how a menu decides
something (first use: what makes Online > Tourney say "This service is not active").

Usage:
  python tools/dev/menu_dump.py [--out menu_dump] [--romfs-cfg <romfs.cfg>] [--find <text>]...

Reads data.arc in place (tools/arc.py; the same romfs.cfg the runtime reads) and writes under --out:
  lua/<name>.txt     each menu script found, disassembled (Lua 5.3: every function, its constants
                     and its instructions, the constants written out), and its calls of prg_func.*
  msg/<name>.txt     each text file found (.msbt): label and text, in the region whose text
                     holds the first --find text (English if found), else the first region
  summary.txt        the labels whose text holds a --find text (default: "not active",
                     "tournament", "Tourney"), the scripts that use those labels, and the
                     prg_func.* (and other global tables') names each script reads
The archive keeps only hashes of paths, so files are found by name: a list of the menus' known
scripts and texts, then every name-like string constant of a script found, tried in the menus'
script folders (so the scripts a script loads are found too). Nothing of the game is changed.

Lua 5.3 chunk layout: lua.org/source/5.3/lundump.c and lopcodes.h (the game's: 64-bit integers,
32-bit floats, 8-byte size_t; the same as SSBU Arena's tools/ui/lua_chunk.py reads)."""
import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import arc as arcmod     # noqa: E402  (tools/arc.py)
import msbt as msbtmod   # noqa: E402  (tools/msbt.py)

OPS = ('MOVE LOADK LOADKX LOADBOOL LOADNIL GETUPVAL GETTABUP GETTABLE SETTABUP SETUPVAL SETTABLE '
       'NEWTABLE SELF ADD SUB MUL MOD POW DIV IDIV BAND BOR BXOR SHL SHR UNM BNOT NOT LEN CONCAT JMP EQ '
       'LT LE TEST TESTSET CALL TAILCALL RETURN FORLOOP FORPREP TFORCALL TFORLOOP SETLIST CLOSURE VARARG '
       'EXTRAARG').split()
HEADER = b'\x1bLua\x53\x00\x19\x93\r\n\x1a\n'

SCRIPT_DIRS = ["ui/script/menu/main/", "ui/script/menu/", "ui/script/menu/online/", "ui/script/menu/common/",
               "ui/script/", "ui/script/common/", "ui/script/online/", "ui/script/menu/tournament/"]
SCRIPTS = ["main_menu", "main_menu_common", "main_menu_footer", "main_menu_layer_top", "main_menu_layer_online",
           "main_menu_layer_online_melee", "main_menu_layer_online_tournament", "main_menu_layer_tournament",
           "main_menu_layer_games", "main_menu_layer_vault", "main_menu_layer_spirits", "main_menu_layer_smash",
           "main_menu_online", "online_top", "online_tournament", "tournament", "online_tournament_top",
           "common", "menu_common", "define", "sequence", "ui_common"]
MSG_DIRS = ["ui/message/"]
MSGS = ["msg_menu", "msg_online", "msg_tournament", "msg_common", "msg_news", "msg_title", "msg_melee",
        "msg_online_tournament", "msg_cmn", "msg_system", "msg_error", "msg_net"]
NAME = re.compile(r"^[a-z][a-z0-9_]{2,63}$")


class Chunk:
    def __init__(self, data):
        if data[:12] != HEADER:
            raise ValueError("not a Lua 5.3 chunk")
        self.d, self.at = data, 12
        sizes = self.take(5)
        if tuple(sizes) != (4, 8, 4, 8, 4) and tuple(sizes) != (4, 8, 4, 8, 8):
            raise ValueError("Lua chunk sizes %r" % (tuple(sizes),))
        self.take(8 + sizes[4])     # LUAC_INT, LUAC_NUM
        self.num = "<f" if sizes[4] == 4 else "<d"
        self.take(1)                # upvalue count of the main function
        self.root = self.proto()

    def take(self, n):
        b = self.d[self.at:self.at + n]
        if len(b) != n:
            raise ValueError("a truncated Lua chunk")
        self.at += n
        return b

    def u32(self):
        return struct.unpack("<I", self.take(4))[0]

    def string(self):
        n = self.take(1)[0]
        if n == 0xFF:
            n = struct.unpack("<Q", self.take(8))[0]
        return self.take(n - 1).decode("utf-8", "replace") if n else None

    def proto(self):
        p = {"source": self.string()}
        p["line"], p["lastline"] = struct.unpack("<ii", self.take(8))
        p["params"], p["vararg"], p["stack"] = self.take(3)
        p["code"] = [self.u32() for _ in range(self.u32())]
        consts = []
        for _ in range(self.u32()):
            tag = self.take(1)[0]
            if tag == 0:
                consts.append(None)
            elif tag == 1:
                consts.append(bool(self.take(1)[0]))
            elif tag == 3:
                consts.append(struct.unpack(self.num, self.take(struct.calcsize(self.num)))[0])
            elif tag == 19:
                consts.append(struct.unpack("<q", self.take(8))[0])
            elif tag in (4, 20):
                consts.append(self.string() or "")
            else:
                raise ValueError("Lua constant tag %d" % tag)
        p["k"] = consts
        p["upvalues"] = [tuple(self.take(2)) for _ in range(self.u32())]
        p["protos"] = [self.proto() for _ in range(self.u32())]
        p["lines"] = [struct.unpack("<i", self.take(4))[0] for _ in range(self.u32())]
        p["locals"] = []
        for _ in range(self.u32()):
            name = self.string()
            p["locals"].append((name,) + struct.unpack("<ii", self.take(8)))
        p["upnames"] = [self.string() for _ in range(self.u32())]
        return p


def fields(w):
    return OPS[w & 63] if (w & 63) < len(OPS) else "op%d" % (w & 63), w >> 6 & 0xFF, w >> 23 & 0x1FF, w >> 14 & 0x1FF, w >> 14, (w >> 14) - 131071


def show(v):
    if isinstance(v, str):
        return repr(v)
    if isinstance(v, int) and not isinstance(v, bool) and v > 0xFFFF:
        return "%d (%#x)" % (v, v)
    return repr(v)


def disassemble(p, path, out, calls, consts_all, upnamed=None):
    """Writes function p (and the functions inside it) to out; calls gets (table, name, function, line) of each
    table.name read from a global table, followed through registers (MOVE), locals and upvalues (`local P =
    prg_func` at file level, then P.f() in a callback: GETUPVAL). upnamed: upvalue index -> global table name."""
    k = p["k"]
    up = p["upnames"]
    upnamed = upnamed or {}
    rk = lambda v: ("K" + show(k[v - 256])) if v >= 256 and v - 256 < len(k) else "r%d" % v
    kstr = lambda v: k[v - 256] if v >= 256 and v - 256 < len(k) and isinstance(k[v - 256], str) else None
    out.append("function %s  (lines %d-%d, %d params%s, %d constants, %d functions inside)" %
               (path, p["line"], p["lastline"], p["params"], ", vararg" if p["vararg"] else "", len(k), len(p["protos"])))
    if p["locals"]:
        out.append("  locals: " + ", ".join(n or "?" for n, _, _ in p["locals"]))
    if up:
        out.append("  upvalues: " + ", ".join((n or "?") + ("=" + upnamed[i] if i in upnamed else "") for i, n in enumerate(up)))
    names = {}      # register -> global table name it holds now
    ever = {}       # register -> the global table name it held when a function was made here (its upvalues)
    made = {}       # function index -> {register: name} at its CLOSURE
    for pc, w in enumerate(p["code"]):
        op, a, b, c, bx, sbx = fields(w)
        line = p["lines"][pc] if pc < len(p["lines"]) else 0
        held = None
        if op == "LOADK":
            d = "K" + show(k[bx]) if bx < len(k) else "K?%d" % bx
        elif op == "GETTABUP":
            u = up[b] if b < len(up) and up[b] else "u%d" % b
            d = "%s[%s]" % (u, rk(c))
            if b in upnamed and kstr(c):
                calls.append((upnamed[b], kstr(c), path, line))
                d += "    ; %s.%s" % (upnamed[b], kstr(c))
            elif u == "_ENV" or not up:   # (a chunk without its debug names: any upvalue's field may be a global)
                held = kstr(c)
        elif op in ("GETTABLE", "SELF"):
            d = "r%d[%s]" % (b, rk(c))
            base, key = names.get(b), kstr(c)
            if base and key:
                calls.append((base, key, path, line))
                d += "    ; %s.%s" % (base, key)
        elif op == "GETUPVAL":
            d = "%s" % (up[b] if b < len(up) and up[b] else "u%d" % b)
            held = upnamed.get(b)
        elif op == "MOVE":
            d = "r%d" % b
            held = names.get(b)
        elif op == "SETTABUP":
            d = "u%d[%s] = %s" % (a, rk(b), rk(c))
        elif op == "SETTABLE":
            d = "r%d[%s] = %s" % (a, rk(b), rk(c))
        elif op in ("EQ", "LT", "LE"):
            d = "%d %s %s" % (a, rk(b), rk(c))
        elif op in ("JMP", "FORLOOP", "FORPREP", "TFORLOOP"):
            d = "%d -> %d" % (a, pc + 1 + sbx)
        elif op == "CLOSURE":
            d = "%s/%d" % (path, bx)
            made[bx] = dict(names)
        elif op in ("ADD", "SUB", "MUL", "MOD", "POW", "DIV", "IDIV", "BAND", "BOR", "BXOR", "SHL", "SHR"):
            d = "%s %s" % (rk(b), rk(c))
        else:
            d = "%d %d" % (b, c)
        writes = op not in ("SETTABUP", "SETTABLE", "SETUPVAL", "SETLIST", "EQ", "LT", "LE", "TEST", "JMP", "RETURN",
                            "FORLOOP", "FORPREP", "TFORCALL", "TFORLOOP")
        if writes:
            if held:
                names[a] = ever[a] = held
            else:
                names.pop(a, None)
        out.append("  %4d [%4d] %-9s r%-3d %s" % (pc, line, op, a, d))
    for v in k:
        if isinstance(v, str):
            consts_all.add(v)
    out.append("")
    for i, child in enumerate(p["protos"]):
        at_make = made.get(i, ever)
        child_named = {}
        for j, (instack, idx) in enumerate(child["upvalues"]):
            name = (at_make.get(idx) or ever.get(idx)) if instack else upnamed.get(idx)
            if name:
                child_named[j] = name
        disassemble(child, "%s/%d" % (path, i), out, calls, consts_all, child_named)


def regional(arc, path):
    """[(region, bytes)] of a file: each region's variant of a regional file, or [(0, bytes)]."""
    data = arc.get(path)
    if data is None:
        return []
    h = arcmod.hash40(path)
    full = None
    start, count = struct.unpack_from("<2I", arc.t, arc.bucket_table + (h % arc.buckets) * 8)
    for i in range(start, start + count):
        v = arc._entry("hash_to_path", i, "<Q")[0]
        if v & arcmod.LOW40 == h:
            full = arc._entry("paths", v >> 40, "<Q")[0]
            break
    if full is None:
        return [(0, data)]
    info = arc._entry("info_indices", full >> 40, "<2I")[1]
    _, _, to_data, flags = arc._entry("infos", info, "<4I")
    if not flags & 0x8000:
        return [(0, data)]
    out = []
    for r in range(arc.regions):
        where = arc._data(to_data + 1 + r)
        if not where:
            continue
        off, stored, size, f = where
        b = arc.read(off, stored)
        if f & 3:
            b = arcmod.unzstd(b, "%s (region %d)" % (path, r))
        if len(b) == size:
            out.append((r, b))
    return out or [(0, data)]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default="menu_dump")
    ap.add_argument("--romfs-cfg")
    ap.add_argument("--find", action="append")
    a = ap.parse_args()
    arc = arcmod.Arc(a.romfs_cfg or os.path.join(arcmod.ROOT, "dump", "modules", "romfs.cfg"))
    run(arc, a.out, a.find or ["not active", "tournament", "Tourney"])


def texts_of(arc, path, finds):
    """(region, Msbt) of a text file: the region whose texts hold finds[0], else English (region 1), else the
    first; None if absent or unreadable."""
    texts = {}
    for r, b in regional(arc, path):
        try:
            m = msbtmod.Msbt(b)
            if any(finds[0].lower() in m.text(l).lower() for l in m.order):
                return r, m
            texts[r] = m
        except Exception as e:   # noqa: BLE001  (one bad variant: the others still count)
            print("  %s (region %d): %s" % (path, r, e))
    if not texts:
        return None
    r = 1 if 1 in texts else min(texts)
    return r, texts[r]


def run(arc, out_dir, finds):
    os.makedirs(os.path.join(out_dir, "lua"), exist_ok=True)
    os.makedirs(os.path.join(out_dir, "msg"), exist_ok=True)
    summary = []
    msg_queue = [d + m + ".msbt" for d in MSG_DIRS for m in MSGS]

    # scripts first (they name more scripts, and text files)
    tried, found, all_calls = set(), {}, {}
    queue = [d + s + ".lc" for d in SCRIPT_DIRS for s in SCRIPTS]
    while queue:
        path = queue.pop(0)
        if path in tried:
            continue
        tried.add(path)
        try:
            data = arc.get(path)
            if data is None:
                continue
            ch = Chunk(data)
            out, calls, consts = [], [], set()
            name = path.replace("ui/script/", "").replace("/", "__")[:-3]
            disassemble(ch.root, name, out, calls, consts)
        except (Exception, SystemExit) as e:   # noqa: BLE001  (one bad file: skipped, the dump goes on)
            print("  %s: %s" % (path, e))
            continue
        found[path] = consts
        all_calls[path] = calls
        with open(os.path.join(out_dir, "lua", name + ".txt"), "w", encoding="utf-8") as f:
            f.write("# %s (%d bytes)\n\n" % (path, len(data)))
            f.write("\n".join(out))
        print("  %s: %d bytes, %d reads of a global table's field" % (path, len(data), len(calls)))
        for v in sorted(consts):
            if NAME.match(v):
                queue.extend(d + v + ".lc" for d in SCRIPT_DIRS)
                if v.startswith("msg_"):
                    msg_queue.append("ui/message/" + v + ".msbt")

    # texts
    labels_found = {}   # label -> (file, text)
    tried_msg = set()
    for path in msg_queue:
        if path in tried_msg:
            continue
        tried_msg.add(path)
        try:
            got = texts_of(arc, path, finds)
            if not got:
                continue
            r, m = got
            name = path.rsplit("/", 1)[-1]
            rows = []
            for l in m.order:
                try:
                    t = m.text(l)
                except Exception:   # noqa: BLE001
                    t = "(unreadable)"
                rows.append("%s\t%r" % (l, t))
                if any(x.lower() in t.lower() for x in finds) or any(x in l.lower() for x in ("tour", "tnm", "event", "maint")):
                    labels_found[l] = (name, t)
        except (Exception, SystemExit) as e:   # noqa: BLE001
            print("  %s: %s" % (path, e))
            continue
        with open(os.path.join(out_dir, "msg", name + ".txt"), "w", encoding="utf-8") as f:
            f.write("# %s, region %d\n" % (path, r))
            f.write("\n".join(rows) + "\n")
        print("  %s: %d texts (region %d)" % (path, len(m.order), r))

    summary.append("data.arc version %#x; %d scripts found, %d text files tried" % (arc.version, len(found), len(tried_msg)))
    summary.append("")
    summary.append("== labels whose text matches %r, or whose name holds tour/tnm/event/maint" % (finds,))
    for l, (f, t) in sorted(labels_found.items()):
        users = [p for p, consts in found.items() if l in consts]
        summary.append("%s  [%s]  %r\n    used by: %s" % (l, f, t, ", ".join(users) or "(no script found here)"))
    summary.append("")
    summary.append("== global tables' fields each script reads (table.name  count  first function, line); a field read")
    summary.append("   through something this tool does not follow (a table passed as an argument, say) is not listed")
    for p, calls in all_calls.items():
        summary.append(p)
        seen = {}
        for base, key, fn, line in calls:
            seen.setdefault((base, key), [0, fn, line])[0] += 1
        for (base, key), (n, fn, line) in sorted(seen.items()):
            summary.append("  %s.%s  x%d  (%s line %d)" % (base, key, n, fn, line))
    summary.append("")
    summary.append("== scripts found: " + ", ".join(found))
    with open(os.path.join(out_dir, "summary.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(summary) + "\n")
    print("written to %s (summary.txt first)" % os.path.abspath(out_dir))


if __name__ == "__main__":
    main()
