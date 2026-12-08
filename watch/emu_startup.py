"""emu_startup.py: reproduce the RAM initialisation of the Fit3 main image (R390XXU0AZA3) in the toolkit's emulator, without running hardware init.

The regions are read from the image's own start-up code, not from a hand list: the entry stub at image offset 0x10, the reset handler it jumps to,
the functions that reset handler calls (two levels deep, the C library start-up excluded) and the C library start-up (crt0) itself.
Recognised forms (Thumb-2, as GCC emitted them in this image):
  - copy loop:  literal loads of start/end/destination, `cmp rS, rE`, a branch or IT block into a body with `str.w rX, [rD], #4`
                (word source either `ldr.w rX, [rS], #4` or `ldr rX, [r0]` after `mov r0, rS`)
  - zero loop:  the same with the stored register known to hold 0
  - crt0 bss:   `ldr r0, =start; ldr r2, =end; subs r2, r2, r0; bl memset`
  - vectors:    the RAM vector table builder (writes SCB->VTOR): N words, the first K+1 from a flash table, the rest a default handler
Copies read from the emulator's flash (so flash patches written before apply_startup are respected, like on the band, where the boot copies
whatever is flashed). Only regions inside the emulator's RAM (0x20000000, 8 MB) are written; zero regions elsewhere (PSRAM) are left to the
lazy zero-page mapper, which gives the same contents.

    from emu_startup import apply_startup
    e = FwEmu(image); <write any flash patches>; apply_startup(e); <then lv_init / firmware calls>

CLI:  python3 -I watch/emu_startup.py [main.bin]      prints the regions (no unicorn needed)."""
import struct, sys

FLASH, ALIAS, IMG_MAX = 0x2c080000, 0x0c080000, 0x400000
RAM, RAM_SIZE = 0x20000000, 0x800000
SCB_VTOR = 0xe000ed08


class StartupError(Exception): pass


def _canon(a):
    """flash alias 0x0c...... -> 0x2c......"""
    a &= 0xffffffff
    return a + 0x20000000 if ALIAS <= a < ALIAS + IMG_MAX else a


class _Img:
    def __init__(self, read): self.read = read                       # read(addr, n) -> bytes, addr canonical flash
    def h(self, a): return struct.unpack("<H", self.read(_canon(a), 2))[0]
    def w(self, a): return struct.unpack("<I", self.read(_canon(a), 4))[0]


def _sx(v, bits): return v - (1 << bits) if v & (1 << (bits - 1)) else v


def _is32(h): return (h >> 11) in (0b11101, 0b11110, 0b11111)


def _bl(h1, h2, pc):
    """BL / B.W (T4) target; returns (target, is_link) or None"""
    if (h1 & 0xf800) != 0xf000 or (h2 & 0xd000) not in (0xd000, 0x9000): return None
    s = (h1 >> 10) & 1; i1 = 1 - (((h2 >> 13) & 1) ^ s); i2 = 1 - (((h2 >> 11) & 1) ^ s)
    off = _sx((s << 24) | (i1 << 23) | (i2 << 22) | ((h1 & 0x3ff) << 12) | ((h2 & 0x7ff) << 1), 25)
    return (pc + 4 + off) & 0xffffffff, bool(h2 & 0x1000)


class _Insn:
    __slots__ = ("a", "h1", "h2", "size")
    def __init__(self, img, a):
        self.a = a; self.h1 = img.h(a); self.size = 4 if _is32(self.h1) else 2; self.h2 = img.h(a + 2) if self.size == 4 else None


def _lit(img, i):
    """(rt, value) of a PC-relative literal load, else None"""
    h = i.h1
    if i.size == 2 and (h & 0xf800) == 0x4800:
        return (h >> 8) & 7, img.w(((i.a + 4) & ~3) + (h & 0xff) * 4)
    if i.size == 4 and h in (0xf8df, 0xf85f):
        off = i.h2 & 0xfff
        return i.h2 >> 12, img.w(((i.a + 4) & ~3) + (off if h == 0xf8df else -off))
    return None


def _post4(i, base_op):
    """ldr.w / str.w rt, [rn], #4 (post-index); base_op 0xf850 ldr, 0xf840 str -> (rt, rn)"""
    if i.size == 4 and (i.h1 & 0xfff0) == base_op and (i.h2 & 0x0fff) == 0x0b04: return i.h2 >> 12, i.h1 & 0xf
    return None


def _loop_body(img, cmp_end, h):
    """address where the loop body starts after `cmp` (the next instruction is a conditional branch or an IT block), else None"""
    a = cmp_end
    for _ in range(3):                                              # allow a `mov r0, rS` between cmp and branch
        i = _Insn(img, a)
        if i.size == 2 and (i.h1 & 0xf000) == 0xd000 and ((i.h1 >> 8) & 0xf) < 0xe:
            return (a + 4 + _sx(i.h1 & 0xff, 8) * 2) & 0xffffffff
        if i.size == 2 and (i.h1 & 0xff00) == 0xbf00 and i.h1 & 0xf: return a + 2
        a += i.size
    return None


def _scan_loop(img, regs, rn, rm, body, at):
    """classify the loop whose bounds are regs[rn]..regs[rm]; returns a region dict or None"""
    if body is None or rn not in regs or rm not in regs: return None
    a, ldr_base, mov_src, deref = body, None, {}, False
    for _ in range(10):
        i = _Insn(img, a)
        if i.size == 2 and (i.h1 & 0xff00) == 0x4600: mov_src[(i.h1 & 7) | ((i.h1 >> 4) & 8)] = (i.h1 >> 3) & 0xf
        if i.size == 2 and (i.h1 & 0xffc0) == 0x6800: deref = True     # ldr rX, [rY] (word source through the cursor)
        l = _post4(i, 0xf850)
        if l: ldr_base = l[1]
        s = _post4(i, 0xf840)
        if s:
            rt, rd = s; start, end = regs[rn], regs[rm]
            if regs.get(rt) == 0 and ldr_base is None and not deref:
                if rd != rn: return None
                return dict(kind="zero", src=None, dst=start, size=max(end - start, 0), at=at)
            if rd == rn:                                            # bounds are destination bounds, source is the ldr base
                if ldr_base is None or ldr_base not in regs: return None
                return dict(kind="copy", src=_canon(regs[ldr_base]), dst=start, size=max(end - start, 0), at=at)
            if rd not in regs: return None                          # bounds are source bounds, destination is the str base
            return dict(kind="copy", src=_canon(start), dst=regs[rd], size=max(end - start, 0), at=at)
        if i.size == 2 and (i.h1 == 0x4770 or (i.h1 & 0xff00) == 0xbd00): return None
        a += i.size
    return None


def _vectors(img, fn, lits, cmps):
    """the RAM vector table builder: literals {dst in RAM, src table (even flash), default handler (odd flash)}, `cmp rN, #k` and `cmp rN, #n`"""
    ram = [v for v in lits if RAM <= v < RAM + RAM_SIZE]
    tab = [v for v in lits if ALIAS <= v < ALIAS + IMG_MAX or FLASH <= v < FLASH + IMG_MAX]
    src = [v for v in tab if not v & 1]; dflt = [v for v in tab if v & 1]
    if len(ram) != 1 or len(src) != 1 or len(dflt) != 1 or len(cmps) < 2: return None       # touches the SCB but builds no table
    k, n = sorted(cmps)[:2]
    return dict(kind="vectors", src=_canon(src[0]), dst=ram[0], size=4 * n, split=k + 1, default=dflt[0], at=fn)


def _scan_fn(img, fn, depth, out, seen, crt0=False, limit=400):
    """walk a function linearly from fn; append regions to out in execution order; follow calls to depth"""
    if fn in seen: return
    seen.add(fn)
    regs, a, lits, cmps, vtor = {}, fn, [], [], False
    calls = []
    for _ in range(limit):
        i = _Insn(img, a); h = i.h1
        l = _lit(img, i)
        if l:
            regs[l[0]] = l[1]; lits.append(l[1]); vtor |= l[1] == SCB_VTOR - 8
        elif i.size == 2 and (h & 0xf800) == 0x2000: regs[(h >> 8) & 7] = h & 0xff                    # movs rd, #imm
        elif i.size == 2 and (h & 0xff00) == 0x4600:                                                   # mov rd, rm
            rd, rm = (h & 7) | ((h >> 4) & 8), (h >> 3) & 0xf
            if rm in regs: regs[rd] = regs[rm]
            else: regs.pop(rd, None)
        elif i.size == 2 and (h & 0xf800) == 0x2800: cmps.append(h & 0xff)                            # cmp rn, #imm
        elif i.size == 2 and (h & 0xffc0) == 0x4280:                                                   # cmp rn, rm
            r = _scan_loop(img, regs, h & 7, (h >> 3) & 7, _loop_body(img, a + 2, h), a)
            if r: out.append(r)
        elif i.size == 2 and (h & 0xfe00) == 0x1a00:                                                   # subs rd, rn, rm (crt0: end - start)
            rd, rn, rm = h & 7, (h >> 3) & 7, (h >> 6) & 7
            nxt = _Insn(img, a + 2)
            if crt0 and rd == 2 and rn == 2 and rm == 0 and 0 in regs and 2 in regs and nxt.size == 4 and _bl(nxt.h1, nxt.h2, a + 2):
                out.append(dict(kind="zero", src=None, dst=regs[0], size=max(regs[2] - regs[0], 0), at=a, via="memset %#x" % (_bl(nxt.h1, nxt.h2, a + 2)[0] | 1)))
        elif i.size == 4 and _bl(h, i.h2, a):
            t, link = _bl(h, i.h2, a)
            calls.append(t)
            if not crt0 and depth > 0 and (ALIAS <= t < ALIAS + IMG_MAX or FLASH <= t < FLASH + IMG_MAX):
                _scan_fn(img, t, depth - 1, out, seen)
            if not link: break                                                                          # tail call
        if i.size == 2 and (h == 0x4770 or (h & 0xff00) == 0xbd00): break                             # bx lr / pop {.., pc}
        if i.size == 2 and (h & 0xf800) == 0xe000 and _sx(h & 0x7ff, 11) >= 0: break                  # forward unconditional branch: end of the straight line
        a += i.size
    v = _vectors(img, fn, lits, cmps) if vtor else None
    if v: out.append(v)
    return calls


def find_startup(read):
    """read(addr, n) over the canonical flash image -> dict(entry, crt0, regions[...], ctors[...], hooks{...})"""
    img = _Img(read)
    stub = _Insn(img, FLASH + 0x10); l = _lit(img, stub)                     # image offset 0x10: ldr r0, =entry; bx r0
    if not l or img.h(FLASH + 0x12) != 0x4700 + (l[0] << 3): raise StartupError("no `ldr rX, =entry; bx rX` at image offset 0x10")
    entry = l[1] & ~1
    out, seen = [], set()
    # reset handler: everything up to its last call (the C library start-up), callees scanned two levels deep
    calls = _scan_fn(img, entry, 0, [], set())
    if not calls: raise StartupError("reset handler at %#x makes no calls" % entry)
    crt0 = calls[-1]
    seen.add(crt0)
    _scan_fn(img, entry, 2, out, seen)
    # the reset handler's own copy loop ran before its last call, crt0 regions come after it: scanning crt0 last keeps execution order
    out2 = []
    calls0 = _scan_fn(img, crt0, 0, out2, set(), crt0=True, limit=48)
    out += out2
    # newlib __libc_init_array among crt0's calls: two literal pairs (preinit, init array bounds) and `blx r3` calls. Reported, not run.
    ctors, hooks = [], {}
    inflash = lambda v: FLASH <= _canon(v) < FLASH + IMG_MAX
    for t in calls0:
        if not inflash(t): continue
        ls, blx, a = [], False, t
        for _ in range(24):
            i = _Insn(img, a); x = _lit(img, i)
            if x: ls.append(_canon(x[1]))
            blx |= i.size == 2 and (i.h1 & 0xff87) == 0x4780
            a += i.size
        if blx and len(ls) >= 4 and all(inflash(v) for v in ls[:4]):
            p0, p1 = sorted(ls[:2]); i0, i1 = sorted(ls[2:4])
            if (p1 - p0) % 4 == 0 and (i1 - i0) % 4 == 0 and i1 - i0 < 0x400:
                ctors = [img.w(x) for x in range(i0, i1, 4)]
                hooks.update(__libc_init_array=t, __preinit_array=(p0, p1), __init_array=(i0, i1))
                break
    return dict(entry=entry, crt0=crt0, main=calls0[-2] if len(calls0) >= 2 else None, regions=out, ctors=ctors, hooks=hooks)


def _in_ram(a, n): return RAM <= a and a + n <= RAM + RAM_SIZE


def apply_startup(emu, verbose=False):
    """write the boot-time RAM contents into a fw_emu.FwEmu: the regions in the order the firmware creates them. Returns the region list
    (each with `applied` True/False). Call once after construction and after any flash patches, before lv_init or any firmware call."""
    rd = lambda a, n: emu.read(a, n)
    info = find_startup(rd)
    for r in info["regions"]:
        r["applied"] = False
        if r["size"] <= 0 or not _in_ram(r["dst"], r["size"]): continue
        if r["kind"] == "zero": emu.write(r["dst"], bytes(r["size"]))
        elif r["kind"] == "copy": emu.write(r["dst"], rd(r["src"], r["size"]))
        elif r["kind"] == "vectors":
            words = [emu.u32(r["src"] + 4 * k) if k < r["split"] else r["default"] for k in range(r["size"] // 4)]
            emu.write(r["dst"], struct.pack("<%dI" % len(words), *words))
        r["applied"] = True
        if verbose: print("startup %-7s %s -> %#010x  %#x" % (r["kind"], "%#010x" % r["src"] if r["src"] else "-", r["dst"], r["size"]))
    emu.uc.ctl_flush_tb()                                                          # RAM now holds code (the copied RAM text): drop stale translations
    emu.startup = info
    return info["regions"]


def _main(argv):
    import os
    path = argv[1] if len(argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".research", "fit3-toolkit", "local", "main.bin")
    img = open(path, "rb").read()
    def rd(a, n):
        o = a - FLASH
        if not (0 <= o and o + n <= len(img)): raise StartupError("read %#x outside the image" % a)
        return img[o:o + n]
    info = find_startup(rd)
    hdr = struct.unpack_from("<I", img, 0xc)[0]
    print("image %s (%d bytes)  entry %#010x  crt0 %#010x  main %s  header+0xc %#010x" % (path, len(img), info["entry"] | 1, info["crt0"] | 1,
          "%#010x" % (info["main"] | 1) if info["main"] else "?", hdr))
    print("%-8s %-10s %-10s %-10s %-9s %s" % ("kind", "src", "dst", "dst_end", "size", "found at / note"))
    for r in info["regions"]:
        note = "%#010x" % r["at"]
        if r.get("via"): note += " " + r["via"]
        if r["kind"] == "vectors": note += " (%d words from table, rest default handler %#010x)" % (r["split"], r["default"])
        if r["size"] <= 0: note += " EMPTY (end <= start, loop does not run)"
        elif not _in_ram(r["dst"], r["size"]): note += " outside emulator RAM (not written; lazy zero pages match a zero fill)" if r["kind"] == "zero" else " outside emulator RAM"
        print("%-8s %-10s %#010x %#010x %#09x %s" % (r["kind"], "%#010x" % r["src"] if r["src"] else "-", r["dst"], r["dst"] + max(r["size"], 0), max(r["size"], 0), note))
    if info["ctors"]:
        print("init_array %#010x..%#010x (not run by apply_startup): %s" % (info["hooks"]["__init_array"] + (" ".join("%#010x" % c for c in info["ctors"]),)))


if __name__ == "__main__":
    _main(sys.argv)
