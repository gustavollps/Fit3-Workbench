#!/usr/bin/env python3
"""Emulator test of the Space probe app (a normal hub app: apps total + two usage bars) (watch/space_probe.c, docs/space-probe.md). Same harness as capture_flag_probe.py.

Three opens of the app in the toolkit emulator (the real AZA3 main image of the package; the emulator never runs the firmware's file-system init):
1. Nothing hooked on the free-space path: the app's guard must pass on the real image, it must call yaffs_freespace/yaffs_totalspace (0x2c29b792 / 0x2c29b858)
   for "/user" and "/nand" and the real firmware code must answer -1 (no yaffs device is registered in the emulator), shown as n/a.
2. Those two functions replaced by fake answers (made-up numbers) and the part byte 0x2010c9fc set to 1: the screen must show the formatted values.
3. One guard word changed in emulated flash: the screen must say "unsupported firmware" and neither function may be called.
Every run: at most one file opened for writing, /user/space.txt (the result file the companion reads; none when the guard fails), no other file, no call of the NAND-querying "remain space" functions 0x2c29895c / 0x2c29897c, the app's screen exists.
Emulator evidence only: the numbers are fake and say nothing about the band's free space.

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
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R1

run = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
package = args.package.resolve()
run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
parts = fwx.components(package)
main = private / "main-spaceprobe.bin"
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

FS_FREE, FS_TOTAL, HAS_USER = 0x2c29b792, 0x2c29b858, 0x2010c9fc
NAND_QUERY = (0x2c29895c, 0x2c29897c)     # firmware "remain space" (query the NAND driver): must never run

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/space_probe.f3x").read_bytes()}
        self.fd = {}; self.nextfile = 100; self.writes = []; self.wopens = []; self.opens = []; self.fs = []; self.nandq = []
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, self.file_close)
        self.e.hook(0x2c142ee0, self.file_write)
        self.saved = []
        self.e.hook(0x2c1435e0, lambda em: 0)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        # observers (they do not replace the code): every entry of the free-space functions and of the NAND-querying ones
        for a in (FS_FREE, FS_TOTAL, *NAND_QUERY):
            for x in (a & ~1, (a & ~1) - 0x20000000):
                self.e.uc.hook_add(UC_HOOK_CODE, self.observe, begin=x, end=x)
        self.fake = None
    def observe(self, uc, addr, size, _):
        a = addr | 0x20000000 if addr < 0x20000000 else addr
        if a in NAND_QUERY: self.nandq.append(a); return
        if a in (FS_FREE, FS_TOTAL) and not self.fake: self.fs.append((a, self.e.cstr(self.e.arg(0))))
    def file_open(self, em):
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        self.nextfile += 1
        if mode == "w" and path == "/user/space.txt": self.wopens.append((path, mode)); self.fd[self.nextfile] = [bytearray(), -1, path]; return self.nextfile
        if mode != "r": self.wopens.append((path, mode)); return 0xfffffffe
        if path not in self.virtual: return 0xfffffffe
        self.fd[self.nextfile] = [self.virtual[path], 0]; return self.nextfile
    def file_close(self, em):
        entry = self.fd.pop(em.arg(0), None)
        if entry and len(entry) == 3: self.saved.append(bytes(entry[0]))
        return 0
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or len(entry) != 3: self.writes.append(em.arg(2)); return 0xffffffff
        self.writes.append(em.arg(2)); entry[0].extend(self.e.read(em.arg(1), em.arg(2))); return em.arg(2)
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

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
assert ["Space probe"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Space probe"])]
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
def clean(what, saved=None):
    check(all(w == ("/user/space.txt", "w") for w in s.wopens) and len(s.wopens) == (0 if saved is None else 1), "%s: only /user/space.txt is opened for writing, and only when expected (%r)" % (what, s.wopens))
    check(s.saved == ([] if saved is None else [saved]), "%s: result file content %r (expected %r)" % (what, s.saved, saved))
    s.wopens.clear(); s.writes.clear(); s.saved.clear()
    check(not s.nandq, "%s: the NAND-querying functions 0x2c29895c/0x2c29897c were not called (%r)" % (what, s.nandq))

# 1. the real firmware path. The emulator never runs the reset copy of .data, so the yaffs device list head 0x200fd89c (literal at 0x2c2998a8, read by the path
# resolver 0x2c299774) holds no list. Give it its .data initial value from the image (flash = RAM + 0x0c2b8d1c), which is the empty list (head points to itself):
# the state before the firmware's file-system init registers the devices.
img = parts[fwx.MAIN]; BASE, DELTA, HEAD = 0x2c080000, 0x0c2b8d1c, 0x200fd89c
init = img[HEAD + DELTA - BASE:HEAD + DELTA - BASE + 8]
check(init == HEAD.to_bytes(4, "little") * 2, "image .data initial value of the yaffs device list head 0x200fd89c is the empty list")
e.write(HEAD, init)
print("part byte 0x2010c9fc in the emulator: %d; yaffs lock 0x20137e40: %#x" % (e.u8(HAS_USER), e.u32(0x20137e40)), flush=True)
APPS_BYTES = sum(len(v) for v in s.virtual.values())
kb = lambda v: "%d.%d KB" % (v >> 10, (v & 1023) * 10 >> 10)
APPS = kb(APPS_BYTES) + ", 2 apps"
app = open_app(); scr = labels(app); print("screen 1:", scr, flush=True)
check(scr and scr[0] == "Storage" and "unsupported firmware" not in scr, "guard passes on the real image; title shown")
check(sorted(s.fs) == sorted([(FS_FREE, "/user"), (FS_TOTAL, "/user"), (FS_FREE, "/nand"), (FS_TOTAL, "/nand")]), "exactly four calls: free/total of /user and /nand (%r)" % [(hex(a), p) for a, p in s.fs])
check(APPS in scr and "not on this band" in scr, "no yaffs device in the emulator: the firmware answers -1, shown as 'not on this band' (%r)" % scr)
clean("real path", b"SP1 %d\nuser -1 -1\nnand -1 -1\n" % e.u8(HAS_USER))
close_app(app)

# 2. fake answers (made-up numbers) on a 256 MB part
nominal = 984 * 64 * 2048
fake = {"/user": (61440000, nominal), "/nand": (20000000, nominal)}
def answer(idx):
    def f(em):
        v = fake[em.cstr(em.arg(0))][idx] & 0xffffffffffffffff
        s.fs.append(((FS_FREE, FS_TOTAL)[idx], em.cstr(em.arg(0)))); em.uc.reg_write(UC_ARM_REG_R1, v >> 32); return v & 0xffffffff
    return f
s.fake = True; s.fs.clear(); keep = e.u8(HAS_USER); e.write(HAS_USER, b"\x01")
e.hook(FS_FREE, answer(0)); e.hook(FS_TOTAL, answer(1))
app = open_app(); scr = labels(app); print("screen 2:", scr, flush=True)
coords = lambda o: tuple(e.i32(o + 0x14 + 4 * k) for k in range(4))
try: s.show(app); s.png(str(ROOT / "build/space-probe.png"), scale=1)
except Exception as ex: print("no screenshot:", ex)
boxes = [(coords(l), s.text(l)) for l in s.labels(app) if s.text(l)]
hs = sorted(set(c[3] - c[1] + 1 for c, _ in boxes[2:] if c[2] - c[0] < 250))
print("label heights:", hs, flush=True)
check(all(h <= 27 for h in hs), "every small text line is a single row (<= 27 px: no wrapping; heights %r)" % hs)
check(all(len(x) <= 27 for x in scr), "every text fits TXT_MAX - 1 characters")
check(scr[0] == "Storage" and APPS in scr, "title and apps total shown (%r)" % scr)
check("58.5 of 123.0 MiB free" in scr and "19.0 of 123.0 MiB free" in scr and "84.4% used" in scr and "52.3% used" in scr, "fake values formatted for both devices (%r)" % scr)
clean("fake values", b"SP1 1\nuser 61440000 128974848\nnand 20000000 128974848\n")
close_app(app)
fake["/user"] = (-1, -1); fake["/nand"] = (0xffffffff, 0x100000000)
app = open_app(); scr = labels(app); print("screen 2b:", scr, flush=True)
check("not on this band" in scr and "4095.9 of 4096.0 MiB free" in scr and "0.0% used" in scr, "-1 is n/a; 64-bit values above 2^32 survive the r0:r1 return (%r)" % scr)
clean("big values", b"SP1 1\nuser -1 -1\nnand 4294967295 4294967296\n")
close_app(app)

# 3. guard mismatch: no call at all
s.fs.clear(); word = e.read(0x2c29b790, 4); e.write(0x2c29b790, b"\0\0\0\0")
app = open_app(); scr = labels(app); print("screen 3:", scr, flush=True)
check("unsupported firmware" in scr and "nothing was called" in scr and not s.fs, "a changed guard word: 'unsupported firmware', no free-space call (%r)" % s.fs)
clean("guard mismatch")
close_app(app)
e.write(0x2c29b790, word); e.write(HAS_USER, bytes([keep]))
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
