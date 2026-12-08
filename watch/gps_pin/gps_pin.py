#!/usr/bin/env python3
"""GPS pin on the watch face (firmware patch, R390XXU0AZA3 only). docs/gps-pin-patch.md.

A 31 x 31 green map pin appears on the watch face, just above the notification dot, while the companion's GPS notice ("GPS transmitting", package dev.fit3.home) is in the band's notice store.
ONE redirect in the stock face window (a single patched stock instruction) plus code and pixels in the free flash (details and evidence: docs/gps-pin-patch.md, "Design: uptime gate + single hook"):

  Hook    0x2c1da7b6  `pop.w {r4-r8,pc}` (bde8f081) -> `b.w pin_update`: the single epilogue of the face update. pin_update first reads the reset-cleared arming flag (RAM ARM_FLAG_ADDR, watch/armflag.h); unless it
          holds exactly ARM_MAGIC it pops at once (no call at all). Armed, it reads the stock ms clock (lv_tick_get); below GATE_MINUTES of uptime it pops and does nothing else. Afterwards it finds the pin among the dot's parent's children (or creates it once, hidden, as the last child) and shows or hides it, then pops the same registers.
  Code    0x2c3aee00.. (free flash, zero in the stock image, checked): pin.S assembled with arm-none-eabi-as/ld, the indexed4 pixels from pin31.bin (mkpin.py).

Use as a module (watch/build_tile_package.py --gps-pin) or stand-alone on an already built package (hub or tile package):

    python3 -I watch/gps_pin/gps_pin.py <package.bin> <out.bin>

Every stock byte is checked before anything is written; the written ranges are whitelisted; the main image CRC is repaired and the result goes through validate_fwd.py.
Nothing is flashed or sent to a device here."""
import os, re, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = 0x2c080000
CODE_BASE = 0x2c3aee00            # inside the stock free flash 0x2c3a0524..0x2c3af920; the hub/tile loader + icon must end before it (checked in the builders)
FREE_START = 0x2c3a0524           # start of the stock free flash (as watch/../build_package.py FREE_START); the hub/tile loader + icon start here
FREE_END = 0x2c3af920
HOOK = (0x2c1da7b6, bytes.fromhex("bde8f081"), "pop.w {r4-r8,pc} (single epilogue of the face update 0x2c1da72c)")
# UPTIME GATE. The one named constant: the pin code does nothing but read the clock until the boot-relative uptime reaches GATE_MINUTES (first version: 20 min; a tighter window can follow once the hook is proven on a band).
# Reason for a gate at all (assumption, unverified: the boot order of the GUI task and the Bluetooth stack was not checked): a fault in the pin code during the first face build could boot-loop a band that nothing but Samsung service can reflash.
GATE_MINUTES = 20
# Clock = the stock lv_tick_get (not patched, but pin.S depends on it): ms = counter * 1000 >> 14, where the counter comes from the veneer at 0x2c2be038 (a jump through a literal into code outside the main image).
# So the unit is milliseconds, GATE_MS = GATE_MINUTES * 60 * 1000 = 1,200,000 (far below the 2^32 wrap); the underlying counter ticks at 16384 Hz (inferred from the *1000 >> 14 conversion, not measured).
TICK_GET_BYTES = bytes.fromhex("08b535f09ff84ff47a73a0fb0323900b40ea834008bd")   # push {r3,lr}; bl 0x2c2be038; mov.w r3,#1000; umull r2,r3,r0,r3; lsrs r0,r2,#14; orr.w r0,r0,r3,lsl #18; pop {r3,pc}
TICK_VENEER = (0x2c2be038, bytes.fromhex("01b40248844601bc604700bf7dca2c00"))   # push {r0}; ldr r0,[pc,#8]; mov ip,r0; pop {r0}; bx ip; nop; .word 0x002cca7d
# ARMING FLAG (docs/arming-flag.md, candidate A): pin_update runs nothing unless the RAM word ARM_FLAG_ADDR holds exactly ARM_MAGIC. Single source of truth: the three "#define NAME 0x..." lines of watch/armflag.h
# (also compiled into the "Flag arm test" app); pin.S gets them through --defsym because arm-none-eabi-as runs no C preprocessor.
ARMFLAG_H = os.path.join(HERE, "..", "armflag.h")
def _armflag(path=ARMFLAG_H):
    txt = open(path).read()
    return {k: int(re.search(r"^#define %s (0x[0-9A-Fa-f]{8})$" % k, txt, re.M).group(1), 16) for k in ("ARM_FLAG_ADDR", "ARM_MAGIC", "ARM_FLAG_FLASH")}
_af = _armflag(); ARM_FLAG_ADDR, ARM_MAGIC, ARM_FLAG_FLASH = _af["ARM_FLAG_ADDR"], _af["ARM_MAGIC"], _af["ARM_FLAG_FLASH"]
ARM_TAIL = 32                     # flash ARM_FLAG_FLASH .. +32 must stay zero in the output image (the flag's boot value 0, and a margin)
# the image's reset entry copies flash 0x2c3a03a4.. to RAM 0x200e7688..0x200fe2dc on every boot (loop at 0x2c080036, literals at 0x2c08005c/60/64): RAM = flash - BOOT_COPY_DELTA
BOOT_COPY = ((0x2c08005c, 0x2c3a03a4), (0x2c080060, 0x200e7688), (0x2c080064, 0x200fe2dc))
BOOT_COPY_DELTA = 0x0c2b8d1c


def enc_b(src, dst, bl=False):
    off = dst - (src + 4); assert off % 2 == 0 and -(1 << 24) <= off < (1 << 24)
    s = 1 if off < 0 else 0; off &= 0x1FFFFFF; i1, i2 = (off >> 23) & 1, (off >> 22) & 1
    j1, j2 = ~(i1 ^ s) & 1, ~(i2 ^ s) & 1
    return struct.pack("<HH", 0xF000 | (s << 10) | ((off >> 12) & 0x3FF), (0xD000 if bl else 0x9000) | (j1 << 13) | (j2 << 11) | ((off >> 1) & 0x7FF))


def assemble(work=None, base=CODE_BASE, gate_minutes=GATE_MINUTES):
    """-> (code bytes, {symbol: address}); needs arm-none-eabi-as/ld/objcopy/nm (the dev container has them)"""
    work = work or tempfile.mkdtemp(prefix="fit3_pin_")
    o, elf, binf = (os.path.join(work, n) for n in ("pin.o", "pin.elf", "pin.bin"))
    subprocess.check_call(["arm-none-eabi-as", "-mcpu=cortex-m4", "-mthumb", "-I", HERE, "--defsym", "GATE_MINUTES=%d" % gate_minutes,
                           "--defsym", "ARM_FLAG_ADDR=%#x" % ARM_FLAG_ADDR, "--defsym", "ARM_MAGIC=%#x" % ARM_MAGIC, "-o", o, os.path.join(HERE, "pin.S")])
    subprocess.check_call(["arm-none-eabi-ld", "-e", "pin_update", "-Ttext=%#x" % base, "-o", elf, o])
    subprocess.check_call(["arm-none-eabi-objcopy", "-O", "binary", elf, binf])
    nm = subprocess.check_output(["arm-none-eabi-nm", elf], text=True)
    sym = {m.group(2): int(m.group(1), 16) for m in re.finditer(r"^([0-9a-f]{8}) \w (\w+)$", nm, re.M)}
    return open(binf, "rb").read(), sym


def patches(orig, code, sym, base=CODE_BASE):
    """[(vma, stock bytes, new bytes, what)] after checking the stock image `orig` (bytes of the main image)"""
    at = lambda v: v - BASE
    assert base % 4 == 0 and base + len(code) <= FREE_END, "pin code %#x..%#x is outside the free flash" % (base, base + len(code))
    assert base + len(code) <= ARM_FLAG_FLASH, "pin code %#x..%#x reaches the arming flag's flash word %#x" % (base, base + len(code), ARM_FLAG_FLASH)
    assert ARM_FLAG_FLASH % 4 == 0 and ARM_FLAG_ADDR % 4 == 0 and ARM_FLAG_FLASH + ARM_TAIL <= FREE_END, "arming flag word misplaced"
    assert not any(orig[at(ARM_FLAG_FLASH):at(ARM_FLAG_FLASH) + ARM_TAIL]), "stock flash %#x..%#x is not zero" % (ARM_FLAG_FLASH, ARM_FLAG_FLASH + ARM_TAIL)
    assert all(struct.unpack_from("<I", orig, at(a))[0] == v for a, v in BOOT_COPY), "the reset entry's .data copy literals are not the stock ones"
    assert ARM_FLAG_FLASH - ARM_FLAG_ADDR == BOOT_COPY_DELTA == BOOT_COPY[0][1] - BOOT_COPY[1][1], "ARM_FLAG_ADDR %#x is not the RAM copy of flash %#x" % (ARM_FLAG_ADDR, ARM_FLAG_FLASH)
    assert BOOT_COPY[1][1] <= ARM_FLAG_ADDR and ARM_FLAG_ADDR + 4 <= BOOT_COPY[2][1], "ARM_FLAG_ADDR is outside the RAM range the reset entry copies"
    assert ARM_MAGIC not in (0, 0xffffffff), "ARM_MAGIC must be neither the flash value 0 nor erased flash"
    assert not any(orig[at(base):at(base) + len(code)]), "stock flash %#x..%#x is not empty" % (base, base + len(code))
    assert base <= sym["pin_update"] & ~1 < base + len(code), "pin_update is not inside the pin code"
    out = [(base, bytes(len(code)), code, "pin code, pixels and descriptor")]
    assert orig[at(HOOK[0]):at(HOOK[0]) + 4] == HOOK[1], "hook site %#x does not hold %s (another version, or already patched)" % (HOOK[0], HOOK[1].hex())
    assert orig[at(0x2c288ef4):at(0x2c288ef4) + len(TICK_GET_BYTES)] == TICK_GET_BYTES, "lv_tick_get (the uptime gate's clock) is not the stock code at 0x2c288ef4"
    assert orig[at(TICK_VENEER[0]):at(TICK_VENEER[0]) + len(TICK_VENEER[1])] == TICK_VENEER[1], "the tick veneer at %#x is not the stock one" % TICK_VENEER[0]
    assert 0 < GATE_MINUTES * 60 * 1000 < 1 << 31, "gate constant out of range"
    out.append((HOOK[0], HOOK[1], enc_b(HOOK[0], sym["pin_update"] & ~1), "Hook: " + HOOK[2] + " -> b.w pin_update"))
    return out


def apply(raw, orig, changed_elsewhere=(), base=CODE_BASE, work=None):
    """raw: bytearray of the main image about to be written (modified in place); orig: the stock main image. changed_elsewhere: byte offsets (image offsets) that other patches already changed.
    Returns the patch list. Refuses overlaps with other patches."""
    code, sym = assemble(work, base)
    pl = patches(orig, code, sym, base)
    for vma, old, new, what in pl:
        lo = vma - BASE; hi = lo + len(old)
        assert bytes(raw[lo:hi]) == old, "%#x already changed by another patch (%s)" % (vma, what)
        assert not any(lo <= i < hi for i in changed_elsewhere), "%#x overlaps another patch" % vma
        assert len(new) == len(old)
        raw[lo:hi] = new
    assert not any(raw[ARM_FLAG_FLASH - BASE:ARM_FLAG_FLASH - BASE + ARM_TAIL]), "output flash %#x..%#x (arming flag boot value) is not zero" % (ARM_FLAG_FLASH, ARM_FLAG_FLASH + ARM_TAIL)
    return pl, sym, code


def describe(pl, sym):
    lines = ["GPS pin: %s" % ", ".join("%s %#x" % (k, sym[k] & ~1) for k in ("pin_make", "pin_update", "gps_notice_present", "is_gps_record", "pin_dsc", "pin_pixels") if k in sym)]
    for vma, old, new, what in pl: lines.append("  %#x..%#x %s -> %s  (%s)" % (vma, vma + len(old), old.hex() if len(old) <= 8 else "%d zero bytes" % len(old), new.hex() if len(new) <= 8 else "%d bytes" % len(new), what))
    return "\n".join(lines)


def main():
    import argparse
    ap = argparse.ArgumentParser(description="adds the GPS pin patch to a built package"); ap.add_argument("package"); ap.add_argument("out")
    ap.add_argument("--toolkit", default=os.environ.get("FIT3_TOOLKIT", "/opt/fit3-toolkit")); a = ap.parse_args()
    for d in ("firmware",): sys.path.insert(0, os.path.join(a.toolkit, "src", d))
    import fwd
    p = fwd.Package.load(a.package); raw = bytearray(p.raw(fwd.MAIN)); orig = bytes(raw)
    assert len(orig) == 3371348 and fwd.main_image_crc(orig) == fwd.u32(orig, 0x1008), "not an AZA3 main image of the expected size/CRC"
    used = [i for i in range(FREE_START - BASE, FREE_END - BASE) if raw[i]]       # same condition as the build_tile_package.py --gps-pin route: loader + icon must end below the pin code
    assert used and BASE + used[-1] < CODE_BASE, "loader + icon end at %#x, not below the GPS pin code at %#x (or the package has no loader)" % (BASE + (used[-1] if used else 0), CODE_BASE)
    pl, sym, code = apply(raw, orig)
    p.set_raw(fwd.MAIN, fwd.fix_main_crc(bytes(raw))); p.save(a.out)
    r = subprocess.run([sys.executable, "-I", os.path.join(a.toolkit, "src/firmware/validate_fwd.py"), a.out], capture_output=True, text=True)
    print(r.stdout.rstrip()); print(describe(pl, sym))
    if r.returncode: sys.exit("validate_fwd.py FAILED:\n" + r.stdout + r.stderr)
    print("done:", a.out)


if __name__ == "__main__": main()
