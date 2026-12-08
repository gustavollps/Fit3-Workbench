#!/usr/bin/env python3
"""Emulator test of the Flag probe app (watch/flag_probe.c, docs/arming-flag.md). Same harness as capture_tick_test.py.

The emulator never runs the reset code, so this test does the reset copy itself (flash 0x2c3a03a4.. -> RAM 0x200e7688..0x200fe2dc, the loop at 0x2c080036) before opening the app, then checks the report
against the emulated memory: no difference, both hashes equal the hash computed here from the image bytes, candidate words, dump rows; and that the app wrote nothing into the buffer (byte-identical
before/after). A single test poke (by this script, not the app) must then show up as exactly one difference. Emulator evidence only: it says nothing about what the real band's RAM holds.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import argparse
import hashlib
from pathlib import Path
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

run = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
package = args.package.resolve()
run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
parts = fwx.components(package)
main = private / "main-flagprobe.bin"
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
img = parts[fwx.MAIN]

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/flag_probe.f3x").read_bytes()}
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
        if path == "/user/flagprobe.txt" and mode == "w": self.fd[self.nextfile] = [bytearray(), -1]; return self.nextfile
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

before_copy = e.read(WIN, END - WIN)
print("emulator RAM buffer before the simulated reset copy: %d non-zero bytes" % sum(1 for b in before_copy if b), flush=True)
# the reset copy of 0x2c080036 (word loop, src 0x2c3a03a4, dst 0x200e7688 .. 0x200fe2dc)
src, dst, dend = 0x2c3a03a4, 0x200e7688, 0x200fe2dc
check(img[0x2c08005c - BASE:0x2c080068 - BASE] == bytes.fromhex("a4033a2c88760e20dce20f20"), "image literals of the copy loop are src 2c3a03a4 dst 200e7688 end 200fe2dc")
e.write(dst, img[src - BASE:src - BASE + (dend - dst)])
flashwin = img[WIN + DELTA - BASE:END + DELTA - BASE]
check(e.read(WIN + DELTA, END - WIN) == flashwin, "emulated flash at 0x2c3a0520.. holds the package bytes")
h = 0x811c9dc5
for b in flashwin: h = ((h ^ b) * 0x01000193) & 0xffffffff
print("host FNV-1a of flash 0x2c3a0520..0x2c3af920 of %s: %08x" % (package.name, h), flush=True)

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
assert ["Flag probe"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Flag probe"])]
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

snap = e.read(WIN - 0x100, END - WIN + 0x200)
s.tick = 12345
app = open_app()
rep = s.store.decode("ascii") if s.store else ""
print(rep, flush=True)
print("screen:", labels(app), flush=True)
check(e.read(WIN - 0x100, END - WIN + 0x200) == snap, "the app wrote nothing in RAM 0x200e7704..0x200f6d04 (byte-identical before/after)")
check(rep.startswith("FLAGPROBE1 tick=12345 control=") and rep.endswith("END\n"), "report header (fake tick 12345) and END")
check("\nwin diff=0 fnv ram=%08x flash=%08x\n" % (h, h) in rep, "no difference RAM vs flash; both hashes equal the host hash of the package bytes")
check("\ntail 200f6af4..200f6c04 diff=0\n" in rep and "diff@" not in rep, "tail: no difference, no diff lines")
wa = int.from_bytes(flashwin[0x200f6be4 - WIN:0x200f6be4 - WIN + 4], "little"); wb = int.from_bytes(flashwin[0x200f60e0 - WIN:0x200f60e0 - WIN + 4], "little")
check("\ncandA 200f6be4=%08x flash=%08x\n" % (wa, wa) in rep and "\ncandB 200f60e0=%08x flash=%08x\n" % (wb, wb) in rep, "candidate words as in the image: A=%08x B=%08x" % (wa, wb))
row0 = "200e77f0 " + e.read(0x200e77f0, 16).hex()
check("\n" + row0 + " f=same\n" in rep, "dump 0 row 1 equals emulated memory (driver record end): %s" % row0)
check(all(c <= 512 for c in s.chunks) and len(s.writes) == 1 and len(s.store) < 3072, "one file, written in chunks of at most 512 bytes (%r), %d bytes" % (s.chunks, len(s.store)))
check("diff 0 tail 0" in labels(app) and "saved" in labels(app), "screen: diff 0 tail 0, saved")
close_app(app)
# a write by this test script (NOT by the app): the next open must report exactly it
e.write(0x200f6be4, b"\x5a"); s.chunks.clear()
app = open_app(); rep = s.store.decode("ascii")
check("\nwin diff=1 " in rep and "\ntail 200f6af4..200f6c04 diff=1\n" in rep and "\ndiff@200f6be4 r=5a f=%02x\n" % flashwin[0x200f6be4 - WIN] in rep, "a test poke at 0x200f6be4 is reported as the one difference")
check("\ncandA 200f6be4=%08x " % ((wa & ~0xff) | 0x5a) in rep, "candidate A shows the poked value")
close_app(app)
e.write(0x200f6be4, flashwin[0x200f6be4 - WIN:0x200f6be4 - WIN + 1])
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
