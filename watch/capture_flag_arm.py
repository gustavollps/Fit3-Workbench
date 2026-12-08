#!/usr/bin/env python3
"""Emulator test of the Flag arm test app (watch/flag_arm.c, watch/armflag.h, docs/arming-flag.md section 5). Same harness as capture_flag_probe.py / capture_tick_test.py.

The emulator never runs the reset code, so this script does the reset copy itself (flash 0x2c3a03a4.. -> RAM 0x200e7688..0x200fe2dc, the loop at 0x2c080036) before opening the app. A unicorn
memory-write hook records every store into the whole copied RAM range 0x200e7688..0x200fe2dc with its PC. Checks: opening the app and its refresh timer store nothing there; a press inside the 800 ms
open guard stores nothing; the deliberate tap makes exactly ONE store there, 4 bytes of ARM_MAGIC at 0x200f6be4, from app code (PC outside the main image), and the RAM bytes around it change only at
0x200f6be4..0x200f6be7; a second tap stores nothing; the log lines and the screen text; a script-side "reset copy" brings the flag back to 0. Ticks are fake (s.tick). Emulator evidence only: it says
nothing about what the real band's RAM, MPU or reset do.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
STOCK_HASH = "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--stock", type=Path, default=ROOT / ".research/fit3-flasher/firmware/stock-aza3.bin")
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
parser.add_argument("--package", type=Path, default=ROOT / "build/tile/out-tile.bin", help="flash package to emulate (default: the flashed tile build)")
args = parser.parse_args()
toolkit, stock = args.toolkit.resolve(), args.stock.resolve()
assert subprocess.check_output(["git", "-C", str(toolkit), "rev-parse", "HEAD"], text=True).strip() == PIN
assert hashlib.sha256(stock.read_bytes()).hexdigest() == STOCK_HASH, "Wrong private stock input"
private = ROOT / "build/watch-emulator-private"
private.mkdir(parents=True, exist_ok=True)
for part in ("src/emu", "src/firmware", "src/assets", "src/f3x"):
    sys.path.insert(0, str(toolkit / part))
import fwx
from screenshot import Screen, children
from probe_lvgl import A
from rig import Rig
from unicorn import UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_PC

# the shared constants, read from the header the app is built from (and pin.S is meant to use)
hdr = (ROOT / "watch/armflag.h").read_text()
FLAG = int(re.search(r"^#define ARM_FLAG_ADDR (0x[0-9a-fA-F]+)$", hdr, re.M).group(1), 16)
MAGIC = int(re.search(r"^#define ARM_MAGIC (0x[0-9a-fA-F]+)$", hdr, re.M).group(1), 16)
assert FLAG == 0x200f6be4 and MAGIC not in (0, 0xffffffff), (hex(FLAG), hex(MAGIC))

run = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
package = args.package.resolve()
run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
parts = fwx.components(package)
main = private / "main-flagarm.bin"
main.write_bytes(parts[fwx.MAIN])
fonts = private / "fonts"
fonts.mkdir(exist_ok=True)
import lvlang
import lvfont
lang = lvlang.Lang(parts["/nand/system/font/language_en.res"])
font_sizes = {}
for offset, size, key in lang.fonts:
    data = lang.d[offset:offset + size]
    font = lvfont.Font(data)
    path = fonts / f"language-{font.size}-{key}.bin"
    path.write_bytes(data)
    font_sizes.setdefault(font.size, path)

BASE = 0x2c080000
DELTA = 0x0c2b8d1c
WIN, END = 0x200e7804, 0x200f6c04
SRC, DST, DEND = 0x2c3a03a4, 0x200e7688, 0x200fe2dc        # the reset copy of 0x2c080036
img = parts[fwx.MAIN]
LOG = "/user/flagarm.txt"

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/flag_arm.f3x").read_bytes()}
        self.fd = {}; self.nextfile = 100; self.store = None; self.writes = []; self.chunks = []; self.opens = []
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, self.file_close)
        self.e.hook(0x2c142ee0, self.file_write)
        self.e.hook(0x2c1435e0, lambda em: 0)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
    def file_open(self, em):
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        self.nextfile += 1
        if path == LOG and mode == "w": self.fd[self.nextfile] = [bytearray(), -1]; return self.nextfile
        if path == LOG and mode == "r" and self.store is not None: self.fd[self.nextfile] = [self.store, 0]; return self.nextfile
        if path not in self.virtual or mode != "r": return 0xfffffffe
        self.fd[self.nextfile] = [self.virtual[path], 0]; return self.nextfile
    def file_close(self, em):
        entry = self.fd.pop(em.arg(0), None)
        if entry and entry[1] == -1: self.store = bytes(entry[0]); self.writes.append(self.store)
        return 0
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or entry[1] != -1: return 0xffffffff
        self.chunks.append(em.arg(2)); entry[0].extend(self.e.read(em.arg(1), em.arg(2))); return em.arg(2)
    def file_read(self, em):
        data, offset = self.fd[em.arg(0)]
        chunk = data[offset:offset + em.arg(2)]
        self.e.write(em.arg(1), chunk); self.fd[em.arg(0)][1] += len(chunk)
        return len(chunk)

s = Capture(); e = s.e; s.seed_txt()
loaded = {}
for size, path in font_sizes.items():
    if size not in (20, 24, 32): continue
    ptr = e.call(0x2c288010, e.put_cstr("P:/nand/system/font/" + path.name), max_insns=200_000_000)
    assert ptr, f"Firmware failed to load {path.name}"
    e.w32(ptr + 0x18, 0)
    loaded[size] = ptr
for index, size in enumerate([86, 48, 44, 40, 36, 32, 30, 28, 24, 23, 20]):
    e.w32(0x2010b0e0 + index * 4, loaded[min(loaded, key=lambda n: abs(n - size))])
checks = []
def check(ok, what):
    checks.append(bool(ok)); print("%s  %s" % ("ok  " if ok else "FAIL", what), flush=True)

check(img[0x2c08005c - BASE:0x2c080068 - BASE] == bytes.fromhex("a4033a2c88760e20dce20f20"), "image literals of the copy loop are src 2c3a03a4 dst 200e7688 end 200fe2dc")
flash_word = int.from_bytes(img[FLAG + DELTA - BASE:FLAG + DELTA - BASE + 4], "little")
check(FLAG + DELTA == 0x2c3af900 and flash_word == 0, "flag %08x is the RAM image of flash %08x, which holds %08x in %s" % (FLAG, FLAG + DELTA, flash_word, package.name))
def reset_copy(): e.write(DST, img[SRC - BASE:SRC - BASE + (DEND - DST)])
reset_copy()

# every store into the copied RAM range, with its PC (only while `rec` is on)
stores = []; rec = [False]
def on_write(uc, access, addr, size, value, user):
    if rec[0]: stores.append((uc.reg_read(UC_ARM_REG_PC), addr, size, value & ((1 << (8 * size)) - 1)))
e.uc.hook_add(UC_HOOK_MEM_WRITE, on_write, begin=DST, end=DEND - 1)
in_image = lambda pc: BASE <= pc < BASE + len(img)
def app_stores(): return [x for x in stores if not in_image(x[0])]
def win_stores(): return [x for x in stores if WIN - 0x100 <= x[1] < END + 0x100]
fmt = lambda xs: ", ".join("pc=%08x %08x/%d=%x" % x for x in xs[:8]) or "none"

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
assert ["Flag arm test"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Flag arm test"])]
first = []
def open_app():
    s.opens.clear()
    if not first:
        e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
        assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
        first.append(s.opens[-1][2])
    record = 0x200fb4e4 + 0x10 * 0x30
    a = e.call(e.u32(record + 0x1c) & ~1, first[0]); e.w32(record + 0x10, a); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
    return a
def close_app(a):
    s.opens.clear(); e.call(A["event_send"], a, 12, 0); assert s.opens and s.opens[-1][0] == 3, s.opens
def pump(ms): s.tick += ms; e.call(0x2c28a46c, max_insns=4_000_000_000)
def find(o, want):
    for c in children(e, o):
        if want in labels(c): return find(c, want) or c
        r = find(c, want)
        if r: return r
    return None
def txt(): return s.store.decode("ascii") if s.store is not None else ""
def lastline(): return txt().split("\n")[-2] if txt().count("\n") else ""
word = lambda: e.u32(FLAG)

# 1. open: reads only
snap = e.read(WIN - 0x100, END - WIN + 0x200)
s.tick = 5000; rec[0] = True; stores.clear()
app = open_app()
pump(500); pump(500)
rec[0] = False
print("screen after open:", labels(app), flush=True)
check(not win_stores() and e.read(WIN - 0x100, END - WIN + 0x200) == snap, "open + 2 refreshes: no store in RAM %08x..%08x (byte-identical; any code)" % (WIN - 0x100, END + 0x100))
check(not app_stores(), "open + 2 refreshes: app code stored nothing into the copied range %08x..%08x (%s)" % (DST, DEND, fmt(app_stores())))
check(txt() == "1 5000 app opened flag=00000000 NOT written yet\n", "log: one 'app opened' line with the flag read before any tap: %r" % txt())
L = labels(app)
check("Flag arm test" in L and "flag 00000000" in L and "NOT written yet" in L and "open 00000000" in L and "log saved" in L, "screen: title, flag 00000000, NOT written yet, open value, log saved")
btn = find(app, "Arm flag (writes RAM)")
check(btn is not None, "button 'Arm flag (writes RAM)' found")

# 2. a press inside the open guard (the opening tap releasing on the button) is ignored
s.tick = 5300; n = len(s.writes); rec[0] = True; stores.clear()
e.call(A["event_send"], btn, 7, 0)
rec[0] = False
check(not app_stores() and not win_stores() and word() == 0 and len(s.writes) == n, "a press 300 ms after open stores nothing and logs nothing")

# 3. the deliberate tap
s.tick = 6000; n = len(s.writes); rec[0] = True; stores.clear()
e.call(A["event_send"], btn, 7, 0)
rec[0] = False
after = e.read(WIN - 0x100, END - WIN + 0x200)
changed = [WIN - 0x100 + i for i in range(len(snap)) if snap[i] != after[i]]
print("app-code stores during the tap:", fmt(app_stores()), flush=True)
check(len(app_stores()) == 1 and app_stores()[0][1:] == (FLAG, 4, MAGIC), "the tap: exactly ONE store by app code into the copied range: 4 bytes %08x at %08x" % (MAGIC, FLAG))
check(len(win_stores()) == 1 and win_stores()[0][1:] == (FLAG, 4, MAGIC), "the tap: no other store by any code in RAM %08x..%08x" % (WIN - 0x100, END + 0x100))
check(changed == [FLAG, FLAG + 1, FLAG + 2, FLAG + 3] and e.read(FLAG, 4) == MAGIC.to_bytes(4, "little"), "RAM bytes changed only at %08x..%08x" % (FLAG, FLAG + 3))
check(len(s.writes) == n + 1 and lastline() == "2 6000 arm stored=%08x readback=%08x ARMED" % (MAGIC, MAGIC), "log: one arm line with the read-back: %r" % lastline())
pump(500); L = labels(app)
check("flag %08x" % MAGIC in L and "ARMED" in L and "open 00000000" in L and "tapped, log saved" in L, "screen: flag %08x, ARMED, open value kept, tapped" % MAGIC)

# 4. a second tap in the same open stores nothing
s.tick = 7000; n = len(s.writes); rec[0] = True; stores.clear()
e.call(A["event_send"], btn, 7, 0); pump(500)
rec[0] = False
check(not app_stores() and not win_stores() and len(s.writes) == n, "a second tap stores nothing, logs nothing")
close_app(app)

# 5. re-open without a reset: the flag is still armed, the old lines are kept, nothing stored on open
s.tick = 9000; rec[0] = True; stores.clear()
app = open_app(); pump(500)
rec[0] = False
check(not app_stores() and not win_stores(), "re-open stores nothing")
check(txt().startswith("1 5000 ") and lastline() == "3 9000 app opened flag=%08x ARMED" % MAGIC and "ARMED" in labels(app), "re-open (no reset) logs flag=%08x ARMED, earlier lines kept" % MAGIC)
close_app(app)

# 6. the script restores the Sitronix buffer from flash, i.e. what the band's reset copy is expected to do to that part (NOT tested here; the whole copy would also reset the live hub state
#    of this emulator session, which a real reboot rebuilds). It clears the flag
e.write(WIN, img[WIN + DELTA - BASE:END + DELTA - BASE])
s.tick = 100; rec[0] = True; stores.clear()
app = open_app(); pump(500)
rec[0] = False
check(word() == 0 and lastline() == "4 100 app opened flag=00000000 NOT written yet" and "NOT written yet" in labels(app), "after the simulated reset copy of the buffer: flag 0, NOT written yet")
check(not app_stores() and not win_stores(), "that open stores nothing either")
check(all(c <= 512 for c in s.chunks) and all(len(w) <= 4096 for w in s.writes), "every file write in chunks of at most 512 bytes, files at most 4096 bytes")
close_app(app)
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
