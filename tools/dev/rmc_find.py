#!/usr/bin/env python3
"""Find a NEX protocol's client code in a module and dump it for reading: which reply each method expects.

The game's NEX client classes (ProtocolClient subclasses) are found two ways:
  rtti   classes whose RTTI name matches --rtti (e.g. "Tournament"): their vtables and every slot's function
  id     functions that load the protocol's number into a register (movz wN/xN, #<protocol>)
Then each found function is disassembled (with --depth: what it calls too, breadth first), with the
strings it loads and the vtable slots it reaches through noted where they are plain to see.

Usage: rmc_find.py <nso> [--protocol 201] [--rtti Tournament] [--depth 1] [--max 300] [--vtable HEX] [--func HEX]
                    [--table HEX[:COUNT] [--table-depth 2]] [--rtti-dump] [--out rmc.txt]
       (with --vtable, --func or --table only those are dumped, unless --rtti-dump)
       (--const 201000-201999: the functions that build those numbers, e.g. notification types they compare)
       (--access 138@1700000-1760000: the code there that reads or writes [xN, #0x138], e.g. an object's state)
       (--refs 52b65f0:0x78: the code that reaches that range - e.g. fills a table - and what it registers)
       (e.g. python tools\\dev\\rmc_find.py dump\\exefs\\main --out rmc_201.txt)
"""
import argparse
import bisect
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))   # tools/, which this builds on

RELATIVE = 1027
MAX_FUNC = 0x4000          # (bytes of one function shown at most)


class Funcs:
    """Function extents from .eh_frame_hdr, for 'which function holds this address'."""

    def __init__(self, mod):
        from funcs import eh_frame_functions
        spans = sorted(set(eh_frame_functions(mod)))
        self.starts = [a for a, _ in spans]
        self.sizes = {a: s for a, s in spans}

    def holding(self, addr):
        i = bisect.bisect_right(self.starts, addr) - 1
        if i >= 0 and addr < self.starts[i] + self.sizes[self.starts[i]]:
            return self.starts[i]
        return None

    def size(self, start):
        return self.sizes.get(start)


def rel_map(mod):
    """{where: target} for the module's RELATIVE relocations (the pointers its data holds once loaded)."""
    return {off: add for off, typ, _sym, add in mod.relocs if typ == RELATIVE}


def rtti_names(mod, rels, pattern):
    """(address, text) of the strings in rodata that relocated pointers point at and that match a pattern
    (typeinfo names are reached that way; read from each pointer's target, so where a string sits doesn't matter)."""
    rx = re.compile(pattern)
    out = []
    for t in sorted(set(rels.values())):
        if not (mod.rodata.mem <= t < mod.rodata.end):
            continue
        end = mod.image.find(b"\0", t, min(t + 512, mod.rodata.end))
        if end <= t:
            continue
        b = bytes(mod.image[t:end])
        if all(32 <= c < 127 for c in b) and rx.search(b.decode()):
            out.append((t, b.decode()))
    return out


def classes(mod, rels, pattern):
    """[(name, typeinfo, [vtables])] for RTTI names matching a pattern.

    Itanium C++ ABI: a typeinfo is {vtable of its type_info class, name}; a vtable is
    {offset to top, typeinfo, slot 0, slot 1, ...}, its address point at slot 0."""
    by_target = {}
    for off, add in rels.items():
        by_target.setdefault(add, []).append(off)
    out = []
    for addr, name in rtti_names(mod, rels, pattern):
        if not re.match(r"^(N|St|[0-9])", name):   # (a mangled type name, not other text)
            continue
        for slot in by_target.get(addr, []):
            ti = slot - 8
            # (the places that point at the typeinfo: vtables' typeinfo slots, whose word before - the offset to
            # top - is 0 or a small negative number and whose word after is a pointer into code; and other
            # typeinfos, which name it as a base or a pointee)
            vts = sorted(v + 8 for v in by_target.get(ti, [])
                         if v - 8 not in rels and (mod.u64(v - 8) == 0 or mod.u64(v - 8) >= 1 << 63 and mod.u64(v - 8) > -(1 << 20) % (1 << 64))
                         and mod.text.mem <= rels.get(v + 8, -1) < mod.text.end)
            out.append((name, ti, vts))
    return out


def vtable_slots(mod, rels, vt, text, limit=64):
    """The functions a vtable's slots point at, up to the first slot that isn't a pointer into code."""
    out = []
    for i in range(limit):
        t = rels.get(vt + i * 8)
        if t is None or not (text.mem <= t < text.end):
            break
        out.append(t)
    return out


def movz_hits(mod, value):
    """Addresses of movz wN/xN, #value (shift 0) in text."""
    import struct
    want_w = 0x52800000 | (value << 5)
    want_x = 0xD2800000 | (value << 5)
    text = bytes(mod.image[mod.text.mem:mod.text.end])
    hits = []
    for i, (w,) in enumerate(struct.iter_unpack("<I", text[:len(text) // 4 * 4])):
        if w & 0xFFFFFFE0 in (want_w, want_x):
            hits.append(mod.text.mem + i * 4)
    return hits


STORES = {"str", "strb", "strh", "stp", "stur", "sturb", "sturh", "cmp", "cmn", "tst", "ccmp", "ccmn", "fcmp",
          "b", "bl", "br", "blr", "ret", "cbz", "cbnz", "tbz", "tbnz", "nop", "prfm"}


def refs_to(mod, rels, lo, hi):
    """Addresses of the code that reaches [lo, hi): adrp + add/ldr/str within the next few instructions, directly or
    through a relocated pointer (a GOT slot). A quick scan of the encodings, no disassembler: it can miss a form."""
    import struct
    text = bytes(mod.image[mod.text.mem:mod.text.end])
    n = len(text) // 4
    words = struct.unpack_from(f"<{n}I", text)
    hits = []
    for m in re.finditer(rb"[\x90\xb0\xd0\xf0\x10\x30\x50\x70]", text[3::4]):   # (adrp, adr)
        i = m.start()
        w = words[i]
        pc = mod.text.mem + 4 * i
        imm = ((w >> 5) & 0x7FFFF) << 2 | (w >> 29) & 3
        if imm & 0x100000:
            imm -= 0x200000
        page = (pc & ~0xFFF) + (imm << 12) if w & 0x80000000 else pc + imm
        if not w & 0x80000000 and lo <= page < hi:   # (adr straight at it)
            hits.append(pc)
            continue
        rd = w & 31
        for j in range(i + 1, min(i + 8, n)):
            v = words[j]
            rn = (v >> 5) & 31
            if rn != rd:
                continue
            target = None
            if v & 0xFF800000 == 0x91000000:                    # add xd, xn, #imm{, lsl #12}
                target = page + (((v >> 10) & 0xFFF) << (12 if v & 0x400000 else 0))
            elif v & 0xFFC00000 in (0xF9400000, 0xF9000000):    # ldr/str x, [xn, #imm*8]
                target = page + ((v >> 10) & 0xFFF) * 8
                if v & 0xFFC00000 == 0xF9400000 and target in rels and lo <= rels[target] < hi:
                    hits.append(pc)
                    break
            elif v & 0xFFC00000 in (0xB9400000, 0xB9000000):    # ldr/str w, [xn, #imm*4]
                target = page + ((v >> 10) & 0xFFF) * 4
            if target is not None and lo <= target < hi:
                hits.append(pc)
                break
    return hits


def branch_sources(mod):
    """{target: [addresses of the bl / b that reach it]} for every direct call and jump in text."""
    import struct
    text = bytes(mod.image[mod.text.mem:mod.text.end])
    out = {}
    for m in re.finditer(rb"[\x14-\x17\x94-\x97]", text[3::4]):
        off = m.start() * 4
        w = struct.unpack_from("<I", text, off)[0]
        imm = w & 0x3FFFFFF
        if imm & 0x2000000:
            imm -= 0x4000000
        src = mod.text.mem + off
        out.setdefault(src + imm * 4, []).append(src)
    return out


def const_hits(mod, lo, hi):
    """Places that build a 32-bit constant in [lo, hi]: movz + movk (lsl 16) on one register within a few
    instructions; or add/sub #(hi part), lsl #12, as a switch on such numbers begins. [(address, value or text)]"""
    import struct
    text = bytes(mod.image[mod.text.mem:mod.text.end])
    n = len(text) // 4
    words = struct.unpack_from(f"<{n}I", text)
    out = []
    for i, w in enumerate(words):
        op = w & 0x7FE00000
        if op == 0x52800000:   # movz w/x, #imm16 (hw 0)
            rd, low = w & 31, (w >> 5) & 0xFFFF
            for j in range(i + 1, min(i + 5, n)):
                v = words[j]
                if v & 0x7FE00000 == 0x72A00000 and v & 31 == rd:   # movk, lsl #16
                    val = ((v >> 5) & 0xFFFF) << 16 | low
                    if lo <= val <= hi:
                        out.append((mod.text.mem + 4 * i, val))
                    break
        elif op == 0x52A00000:   # movz, lsl #16 alone (a value with no low half)
            val = ((w >> 5) & 0xFFFF) << 16
            if lo <= val <= hi:
                out.append((mod.text.mem + 4 * i, val))
        elif w & 0x7F400000 in (0x11400000, 0x51400000):   # add/sub w/x, #imm12, lsl #12
            part = ((w >> 10) & 0xFFF) << 12
            if part and lo & ~0xFFF <= part <= hi and (hi - lo) < 0x100000:
                out.append((mod.text.mem + 4 * i, f"{'sub' if w & 0x40000000 else 'add'} #{part:#x}"))
    return out


def field_access(mod, off, lo, hi):
    """Loads and stores at [xN, #off] (any base register; stp/ldp: the pair's first word there) in code lo-hi.
    [(address, mnemonic, operands)]"""
    import capstone
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    cs.skipdata = True
    rx = re.compile(r"\[x\d+, #%s\]" % re.escape(hex(off)))
    lo, hi = max(lo, mod.text.mem), min(hi, mod.text.end)
    return [(a, mn, ops) for a, _s, mn, ops in cs.disasm_lite(bytes(mod.image[lo:hi]), lo)
            if mn.startswith(("ld", "st")) and rx.search(ops)]


def disassemble(mod, start, size, rels, names, to_ret=False):
    """Lines of disassembly, and the bl targets. Addresses built with adrp + add/ldr are worked out (strings
    shown; a pointer the module's relocations fill, as vtables' slots, shown with what it holds)."""
    import capstone
    cs = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    cs.skipdata = True
    known = {}     # register -> the address it holds, while that is plain (forgotten where branches join)
    lines, calls, built = [], [], []
    insns = list(cs.disasm_lite(bytes(mod.image[start:start + size]), start))
    if to_ret:   # (no known extent: up to the first ret, indirect jump or trap)
        for i, (_a, _s, mn, _o) in enumerate(insns):
            if mn in ("ret", "br", "udf"):
                insns = insns[:i + 1]
                break
    joins = set()
    for _a, _s, mn, ops in insns:
        if mn in ("b", "cbz", "cbnz", "tbz", "tbnz") or mn.startswith("b."):
            t = re.search(r"#(0x[0-9a-f]+)$", ops)
            if t:
                joins.add(int(t.group(1), 16))
    for addr, _sz, mn, ops in insns:
        if addr in joins:
            known.clear()
        note = ""
        regs = [r.strip() for r in ops.split(",")]
        dests = [r for r in regs[:2 if mn in ("ldp", "ldpsw", "ldnp", "ldxp", "ldaxp") else 1] if re.fullmatch(r"[xw]\d+", r)]
        dst = dests[0] if dests else None
        value = None
        if mn in ("adrp", "adr") and len(regs) >= 2 and regs[1].startswith("#"):
            value = int(regs[1][1:], 0)
            if mn == "adr":
                built.append(value)
        elif mn == "add" and len(regs) >= 3 and regs[1] in known and regs[2].startswith("#"):
            value = known[regs[1]] + (int(regs[2][1:], 0) << (12 if len(regs) > 3 and regs[3] == "lsl #12" else 0))
            note = f"  ; = {value:#x}{' ' + names[value] if value in names else ''}"
            built.append(value)
            if mod.rodata.mem <= value < mod.rodata.end:
                end = mod.image.find(b"\0", value, value + 200)
                s = bytes(mod.image[value:end]) if end > 0 else b""
                if len(s) >= 2 and all(32 <= c < 127 for c in s):
                    note += f' "{s.decode()}"'
        elif mn in ("ldr", "ldur", "str", "stur", "ldrb", "ldrh", "ldrsw", "strb", "strh") and len(regs) >= 2:
            m = re.match(r"\[(x\d+|sp)(?:, #(-?0x[0-9a-f]+|-?\d+))?\]$", ", ".join(regs[1:]))
            if m and m.group(1) in known:
                t = known[m.group(1)] + (int(m.group(2), 0) if m.group(2) else 0)
                note = f"  ; [{t:#x}]"
                if t in rels:
                    note += f" holds {rels[t]:#x}{' ' + names[rels[t]] if rels[t] in names else ''}"
                    if mn == "ldr" and dst and dst.startswith("x"):
                        value = rels[t]
                        built.append(value)
        elif mn == "bl" and regs[0].startswith("#"):
            t = int(regs[0][1:], 16)
            calls.append(t)
            if t in names:
                note = f"  ; {names[t]}"
        if mn == "bl" or mn == "blr":
            for r in list(known):
                if int(r[1:]) <= 18:
                    known.pop(r)   # (what a call may change)
        elif dests and mn not in STORES:
            for i, d in enumerate(dests):
                key = "x" + d[1:]
                if value is None or i:
                    known.pop(key, None)
                else:
                    known[key] = value
        wb = re.search(r"\[(x\d+)[^\]]*\](!|, #)", ops)   # (pre- or post-indexed: the base register changes)
        if wb:
            known.pop(wb.group(1), None)
        lines.append(f"  {addr:08x}  {mn:<8}{ops}{note}")
    return lines, calls, built


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("nso")
    ap.add_argument("--protocol", type=int, default=201)
    ap.add_argument("--rtti", default="Tournament")
    ap.add_argument("--depth", type=int, default=1)
    ap.add_argument("--max", type=int, default=300, help="functions dumped at most")
    ap.add_argument("--vtable", action="append", help="also dump this vtable's slots (hex; repeatable)")
    ap.add_argument("--func", action="append", help="also dump this function (hex; repeatable)")
    ap.add_argument("--table", action="append", help="dump the functions a table of pointers holds: HEX[:COUNT] (repeatable)")
    ap.add_argument("--table-depth", type=int, default=2, help="calls followed from each table entry (default 2)")
    ap.add_argument("--refs", action="append", help="dump the code that reaches a range: HEX[:LENGTH] (repeatable), and the functions it takes the addresses of")
    ap.add_argument("--string", action="append", help="dump the code that reaches a string (exact text, NUL-ended; repeatable), and the code reaching data that points to it")
    ap.add_argument("--follow-vtables", type=int, default=0, help="a dumped function that builds a vtable's address (a data pointer whose slots point at code): its first N slots are listed and dumped too (0: off)")
    ap.add_argument("--callers", action="append", help="list and dump the functions that call this one (hex; repeatable)")
    ap.add_argument("--callers-depth", type=int, default=3, help="levels of callers followed up (default 3)")
    ap.add_argument("--const", action="append", help="list (and dump) the functions that build a number in LO-HI (repeatable)")
    ap.add_argument("--const-dump", type=int, default=40, help="dump --const's functions when at most this many (default 40)")
    ap.add_argument("--access", action="append", help="list the loads and stores at one field offset in a code range, and dump the functions that store it: OFF@LO-HI (hex; repeatable)")
    ap.add_argument("--access-dump", type=int, default=30, help="dump --access's storing functions when at most this many (default 30)")
    ap.add_argument("--rtti-dump", action="store_true", help="dump the RTTI classes' vtable functions too (default: list them)")
    ap.add_argument("--out")
    a = ap.parse_args()
    try:
        import capstone  # noqa: F401
    except ImportError:
        sys.exit("capstone is needed: python -m pip install capstone")
    from nso import Module
    mod = Module(a.nso)
    rels = rel_map(mod)
    fn = Funcs(mod)
    names = {v: n for n, v, _s, info, _x in mod.exports if info & 0xF == 2}
    from funcs import import_stubs
    slot_sym = {off: mod.symbols[sym][0] for off, typ, sym, _a in mod.relocs if typ == 1026 and sym < len(mod.symbols)}
    for stub, slot in import_stubs(mod).items():
        if slot in slot_sym:
            names.setdefault(stub, f"(import) {slot_sym[slot]}")
    out = [f"{a.nso}: build id {mod.build_id}; protocol {a.protocol}, RTTI /{a.rtti}/, depth {a.depth}", ""]

    queue, why = [], {}

    def want(addr, reason, depth, take=False):
        start = fn.holding(addr)
        if start is None:
            start = addr
        if start not in why:
            why[start] = (reason, depth, take)
            queue.append(start)

    found = classes(mod, rels, a.rtti)
    out.append(f"== RTTI names matching /{a.rtti}/: {len(found)}")
    for name, ti, vts in found:
        out.append(f"  {name}: typeinfo {ti:#x}, vtable(s) {', '.join(f'{v:#x}' for v in vts) or 'none found'}")
        for vt in vts:
            names.setdefault(vt, f"vtable of {name}")
            slots = vtable_slots(mod, rels, vt, mod.text)
            out.append(f"    vtable {vt:#x}: {len(slots)} slots")
            for i, t in enumerate(slots):
                out.append(f"      [{i:2}] +{i * 8:#05x} {t:#x}{' ' + names[t] if t in names else ''}")
                names.setdefault(t, f"{name}::slot{i}")
                if a.rtti_dump or not (a.table or a.func or a.vtable or a.refs or a.const or a.callers or a.access or a.string):
                    want(t, f"{name} vtable {vt:#x} slot {i}", 0)
    out.append("")

    hits = movz_hits(mod, a.protocol)
    out.append(f"== movz #{a.protocol} ({a.protocol:#x}): {len(hits)} place(s)")
    holders = {}
    for h in hits:
        holders.setdefault(fn.holding(h), []).append(h)
    for start, hs in sorted(holders.items(), key=lambda kv: (kv[0] is None, kv[0] or 0)):
        sz = fn.size(start) if start is not None else None
        out.append(f"  function {start:#x} (size {sz:#x}): at {', '.join(f'{h:#x}' for h in hs)}" if start is not None
                   else f"  (no function known): at {', '.join(f'{h:#x}' for h in hs)}")
    # A protocol client's constructor stores both its number and its vtable: the holders that also build the
    # address of a vtable (a run of pointers into code, the word before it a typeinfo or nothing) are its classes
    out.append("")
    out.append(f"== vtables built by the functions that load #{a.protocol}")
    seen_vt = set(names)
    for start, hs in sorted((kv for kv in holders.items() if kv[0] is not None), key=lambda kv: kv[0]):
        size = min(fn.size(start) or MAX_FUNC, MAX_FUNC)
        _l, _c, built = disassemble(mod, start, size, rels, names)
        vts = [v for v in dict.fromkeys(built) if mod.data.mem <= v < mod.data.end and len(vtable_slots(mod, rels, v, mod.text, 3)) == 3]
        for vt in vts:
            slots = vtable_slots(mod, rels, vt, mod.text)
            ti = rels.get(vt - 8)
            tname = ""
            if ti is not None and ti + 8 in rels and mod.rodata.mem <= rels[ti + 8] < mod.rodata.end:
                tname = " " + mod.cstr(rels[ti + 8])
            out.append(f"  function {start:#x} builds vtable {vt:#x}{tname}: {len(slots)} slots")
            if vt in seen_vt:
                continue
            seen_vt.add(vt)
            names.setdefault(vt, f"vtable {vt:#x}{tname}")
            for i, t in enumerate(slots):
                out.append(f"      [{i:2}] +{i * 8:#05x} {t:#x}{' ' + names[t] if t in names else ''}")
                names.setdefault(t, f"vtable {vt:#x} slot{i}")
                if len(holders) <= 40 and not (a.table or a.func or a.vtable or a.refs or a.const or a.callers or a.access or a.string):
                    want(t, f"vtable {vt:#x}{tname} slot {i} (built by {start:#x})", 0)
            if len(holders) > 40:
                out.append("      (not dumped: too many functions load the number; rerun with --vtable to dump one)")
    for v in a.vtable or []:
        vt = int(v, 16)
        for i, t in enumerate(vtable_slots(mod, rels, vt, mod.text)):
            want(t, f"vtable {vt:#x} slot {i} (--vtable)", 0)
    # (the holders themselves are dumped only when few, as a common number may be in many)
    if len(holders) <= 40 and not (a.table or a.func or a.vtable or a.refs or a.const or a.callers or a.access or a.string):
        for start, hs in holders.items():
            want(start if start is not None else hs[0], f"loads #{a.protocol}", 0)
    else:
        out.append(f"  ({len(holders)} functions load #{a.protocol}: too many to dump them all)")
    for f in a.func or []:
        want(int(f, 16), "--func", 0)
    if a.callers:   # (who calls these, and who calls those, --callers-depth levels up)
        sources = branch_sources(mod)
        # (and functions whose addresses data holds - vtables, callbacks - noted as such)
        held = {}
        for off, t in rels.items():
            if mod.text.mem <= t < mod.text.end:
                held.setdefault(t, []).append(off)
        level = [int(f, 16) for f in a.callers]
        seen = set(level)
        for depth in range(a.callers_depth):
            out.append(f"== callers, level {depth + 1}")
            nxt = []
            for t in level:
                start = fn.holding(t)
                start = t if start is None else start
                srcs = sources.get(start, [])
                ptrs = held.get(start, [])
                out.append(f"  {start:#x}{' ' + names[start] if start in names else ''}: {len(srcs)} direct call(s)"
                           + (f"; its address is held at {', '.join(f'{p:#x}' for p in ptrs[:8])}" if ptrs else ""))
                for src in srcs[:40]:
                    holder = fn.holding(src)
                    out.append(f"    from {src:#x} in {holder:#x}" if holder is not None else f"    from {src:#x}")
                    if holder is not None and holder not in seen:
                        seen.add(holder)
                        nxt.append(holder)
                        want(holder, f"calls {start:#x} (callers level {depth + 1})", a.depth)
                if len(srcs) > 40:
                    out.append(f"    ({len(srcs) - 40} more not listed)")
            level = nxt
            if not level:
                break
        out.append("")
    for spec in a.const or []:   # (where the code builds numbers in a range: e.g. notification types)
        lo, _, hi = spec.partition("-")
        lo = int(lo, 0)
        hi = int(hi, 0) if hi else lo
        hits = const_hits(mod, lo, hi)
        holders = {}
        for h, val in hits:
            holders.setdefault(fn.holding(h), []).append((h, val))
        out.append(f"== constants {lo}-{hi}: {len(hits)} place(s) in {len(holders)} function(s)")
        for start, hs in sorted(holders.items(), key=lambda kv: (kv[0] is None, kv[0] or 0)):
            what = ", ".join(f"{h:#x}: {val if isinstance(val, str) else val}" for h, val in hs)
            out.append(f"  function {start:#x}: {what}" if start is not None else f"  (no function known): {what}")
        if len(holders) <= a.const_dump:
            for start, hs in holders.items():
                want(start if start is not None else hs[0][0], f"builds a constant in {lo}-{hi}", a.depth)
        else:
            out.append(f"  (more than {a.const_dump} functions: listed, not dumped; --const-dump raises it)")
    for spec in a.access or []:   # (who reads and writes one field of an object: e.g. a state the code waits on)
        off, _, rng = spec.partition("@")
        off = int(off, 16)
        lo, _, hi = rng.partition("-")
        lo, hi = (int(lo, 16), int(hi, 16)) if rng else (mod.text.mem, mod.text.end)
        hits = field_access(mod, off, lo, hi)
        storers = {}
        out.append(f"== loads and stores at #{off:#x} in {lo:#x}-{hi:#x}: {len(hits)}")
        for h, mn, ops in hits:
            start = fn.holding(h)
            kind = "store" if mn.startswith("st") else "load "
            out.append(f"  {kind} {h:#x} in {start:#x}: {mn} {ops}" if start is not None else f"  {kind} {h:#x}: {mn} {ops}")
            if kind == "store":
                storers.setdefault(start if start is not None else h, h)
        if len(storers) <= a.access_dump:
            for start, h in storers.items():
                want(start, f"stores #{off:#x} (at {h:#x})", a.depth)
        else:
            out.append(f"  ({len(storers)} storing functions: listed, not dumped; --access-dump raises it)")
    for spec in a.table or []:   # (a table of function pointers: each entry, followed --table-depth calls deep)
        base, _, count = spec.partition(":")
        base, count = int(base, 16), int(count or "16", 0)
        out.append(f"== table {base:#x}, {count} entries")
        for i in range(count):
            where = base + 8 * i
            t = rels.get(where, mod.u64(where) if where + 8 <= len(mod.image) else 0)
            known_code = t != 0 and mod.text.mem <= t < mod.text.end
            out.append(f"  [{i:2}] {where:#x} -> {t:#x}{'' if known_code else ' (not code)'}{' (relocated)' if where in rels else ''}")
            if known_code:
                names.setdefault(t, f"table {base:#x}[{i}]")
                want(t, f"table {base:#x} entry {i}", a.depth - a.table_depth)
            elif where in rels:   # (a pointer to data: e.g. a class's descriptor - its words, two levels, code followed)
                def show(obj, indent, level):
                    for k in range(8):
                        w = rels.get(obj + 8 * k)
                        raw = mod.u64(obj + 8 * k) if obj + 8 * k + 8 <= len(mod.image) else 0
                        if w is None:
                            out.append(f"{indent}+{8 * k:#x}: {raw:#x}")
                            continue
                        code = mod.text.mem <= w < mod.text.end
                        out.append(f"{indent}+{8 * k:#x}: -> {w:#x}{' (code)' if code else ''}")
                        if code:
                            names.setdefault(w, f"{obj:#x}+{8 * k:#x}")
                            want(w, f"table {base:#x} entry {i}: {obj:#x}+{8 * k:#x}", a.depth - a.table_depth)
                        elif level < 2 and w not in shown:
                            shown.add(w)
                            show(w, indent + "    ", level + 1)
                shown = set()
                show(t, "      ", 1)
        if not any(rels.get(base + 8 * i) for i in range(count)):
            out.append("  (nothing in the file: filled while the game runs; --refs finds the code that fills it)")
    for text_ in a.string or []:   # (a string: where it is, the data pointing at it, and the code reaching either)
        needle = text_.encode() + b"\0"
        img = bytes(mod.image)
        at = [m.start() for m in re.finditer(re.escape(needle), img) if m.start() == 0 or img[m.start() - 1] == 0]
        out.append(f"== string {text_!r}: {len(at)} place(s) {' '.join(hex(x) for x in at)}")
        for s_at in at:
            ptrs = sorted(w for w, t in rels.items() if t == s_at)
            if ptrs:
                out.append(f"  pointed to from data at {' '.join(hex(w) for w in ptrs[:16])}{' ...' if len(ptrs) > 16 else ''}")
            for lo_ in [s_at] + ptrs[:16]:
                for h in refs_to(mod, rels, lo_, lo_ + 1 if lo_ == s_at else lo_ + 8):
                    start = fn.holding(h)
                    out.append(f"  {h:#x} reaches {lo_:#x}" + (f" in function {start:#x}" if start is not None else ""))
                    want(h, f"reaches the string {text_!r} ({lo_:#x}, at {h:#x})", a.depth - 1, take=True)
                # (a pointer's neighbours in a table: the 8 slots around it, code ones listed)
                if lo_ != s_at:
                    near = [(lo_ + d, rels.get(lo_ + d)) for d in range(-0x20, 0x28, 8)]
                    out.append("    slots around it: " + " ".join(f"{w:#x}->{t:#x}" for w, t in near if t))
    for spec in a.refs or []:   # (the code that reaches a range: e.g. what fills a table at run time)
        lo, _, length = spec.partition(":")
        lo = int(lo, 16)
        hi = lo + int(length or "8", 0)
        hits = refs_to(mod, rels, lo, hi)
        out.append(f"== code reaching {lo:#x}-{hi:#x}: {len(hits)} place(s)")
        for h in hits:
            start = fn.holding(h)
            out.append(f"  {h:#x} in function {start:#x}" if start is not None else f"  {h:#x}")
            want(h, f"reaches {lo:#x} (at {h:#x})", a.depth - a.table_depth, take=True)
    out.append("")

    dumped = 0
    seen_vt = set()
    while queue and dumped < a.max:
        start = queue.pop(0)
        reason, depth, take = why[start]
        size = fn.size(start)
        cut = ""
        if size is None or size > MAX_FUNC:
            cut = f" (shown: the first {MAX_FUNC:#x} bytes)" if size else " (extent unknown: to the first ret, br or udf)"
            size = MAX_FUNC
        out.append(f"== {start:#x}{' ' + names[start] if start in names else ''}: {reason}, size {fn.size(start) or 0:#x}{cut}")
        lines, calls, built = disassemble(mod, start, size, rels, names, to_ret=fn.size(start) is None)
        out.extend(lines)
        out.append("")
        dumped += 1
        if a.follow_vtables:   # (vtables this function builds: e.g. a constructor's - the class's methods)
            for v in dict.fromkeys(built):
                if v and not (mod.text.mem <= v < mod.text.end) and v not in seen_vt:
                    slots = vtable_slots(mod, rels, v, mod.text, a.follow_vtables)
                    if len(slots) >= 2:
                        seen_vt.add(v)
                        out.append(f"  (vtable {v:#x} built here: " + " ".join(f"[{i}] {t:#x}" for i, t in enumerate(slots)) + ")")
                        for i, t in enumerate(slots):
                            names.setdefault(t, f"vtable {v:#x}[{i}]")
                            want(t, f"vtable {v:#x} slot {i} (built by {start:#x})", max(depth, a.depth - 1))
        if take:   # (--refs: the functions whose addresses it takes - callbacks it registers - are wanted too)
            for v in dict.fromkeys(built):
                if v and mod.text.mem <= v < mod.text.end:
                    names.setdefault(v, f"taken by {start:#x}")
                    want(v, f"address taken by {start:#x}", depth)
        if depth < a.depth:
            for t in calls:
                want(t, f"called by {start:#x}", depth + 1)
    if queue:
        out.append(f"(stopped at {a.max} functions; {len(queue)} more were queued: --max raises it)")
    text = "\n".join(out) + "\n"
    if a.out:
        open(a.out, "w", encoding="utf-8").write(text)
        print(f"{a.out}: {len(found)} class(es), {len(hits)} #{a.protocol} place(s), {dumped} function(s) dumped")
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
