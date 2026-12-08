#!/usr/bin/env python3
"""Emulator test of the GPS pin test app (watch/gps_pin_test.c): the app runs from the real Hub against a fake RAM notice list + fake accessors; its assembled predicate (the code the GPS pin patch would flash) runs
in the emulator, the pin object is drawn by the real LVGL. Same harness as capture_notice_dump.py.

Private stock firmware and extracted/patched firmware never leave ignored build/.
Samsung language-pack fonts substitute for unavailable watch-only Roboto files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
STOCK_HASH = "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--stock", type=Path, default=ROOT / ".research/fit3-flasher/firmware/stock-aza3.bin")
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
parser.add_argument("--out", type=Path, default=ROOT / "build/screenshots")
parser.add_argument("--package", type=Path, help="emulate this prebuilt flash package (built from the same stock) instead of the demo Hub build")
parser.add_argument("--install", type=Path, action="append", default=[], help="extra .f3x files presented in slots a01, a02, ... after Home controls in a00")
parser.add_argument("--raw-hub-only", action="store_true", help=argparse.SUPPRESS)
args = parser.parse_args()
toolkit, stock, output = args.toolkit.resolve(), args.stock.resolve(), args.out.resolve()
assert subprocess.check_output(["git", "-C", str(toolkit), "rev-parse", "HEAD"], text=True).strip() == PIN
assert hashlib.sha256(stock.read_bytes()).hexdigest() == STOCK_HASH, "Wrong private stock input"
private = ROOT / "build/watch-emulator-private"
private.mkdir(parents=True, exist_ok=True)
output.mkdir(parents=True, exist_ok=True)
for part in ("src/emu", "src/firmware", "src/assets", "src/f3x"):
    sys.path.insert(0, str(toolkit / part))
import fwx
import lvlang
import lvfont
from screenshot import Screen, children
from probe_lvgl import A
from rig import Rig

run = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
if args.package:
    package = args.package.resolve()
    run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
else:
    package = private / "hub-emulator-only.bin"
    run("python3", "-I", toolkit / "src/build_firmware.py", stock, package, "--hub", "counter,dice", "--no-bluetooth-patches")
parts = fwx.components(package)
main = private / "main-hub.bin"
main.write_bytes(parts[fwx.MAIN])
fonts = private / "fonts"
fonts.mkdir(exist_ok=True)
lang = lvlang.Lang(parts["/nand/system/font/language_en.res"])
font_sizes = {}
for offset, size, key in lang.fonts:
    data = lang.d[offset:offset + size]
    font = lvfont.Font(data)
    path = fonts / f"language-{font.size}-{key}.bin"
    path.write_bytes(data)
    font_sizes.setdefault(font.size, path)
print("Samsung language-pack font sizes:", sorted(font_sizes), flush=True)

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/gps_pin_test.f3x").read_bytes()}
        self.report = None; self.report_closed = 0; self.reports = []
        self.fd = {}; self.nextfile = 100; self.opens = []
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, lambda em: self.fd.pop(em.arg(0), None) and 0 or 0)
        self.e.hook(0x2c142ee0, self.file_write)
        self.e.hook(0x2c1435e0, lambda em: 0)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        # Phone side of the notification-reply transport (watch/notice.h): the link
        # flag, the band's notice store and the reply sender, at the firmware
        # addresses the toolkit's reply keyboard uses on a watch.
        self.linked = 0; self.notices = []; self.sent = []; self.fetches = 0
        self.e.hook(0x2c0e6ef4, lambda em: self.linked)
        self.e.hook(0x2c0ed1f8, self.fetch_notice)
        self.e.hook(0x2c0eb840, self.list_notice)
        self.e.hook(0x2c112f58, lambda em: self.sent.append((em.arg(0), self.e.cstr(em.arg(1), 120)[:em.arg(2)])) or 1)
    def fetch_notice(self, em):
        # (rec, 1, key, index, &count): record `index` of the group with that key (watch/notice.h).
        rec, group, index, count = em.arg(0), em.arg(2), em.arg(3), em.arg(4)
        assert em.arg(1) == 1, em.arg(1)
        self.fetches += 1
        inside = [n for n in self.notices if n[0] == group]
        self.e.write(count, bytes([len(inside)]))
        if index < len(inside):
            self.put_notice(rec, inside[index])
        return 0
    def list_notice(self, em):
        # (rec, 1, 0, 0, ordinal, &groups): head record of the group at list position `ordinal`
        rec, ordinal, count = em.arg(0), em.arg(4), em.arg(5)
        assert (em.arg(1), em.arg(2), em.arg(3)) == (1, 0, 0), (em.arg(1), em.arg(2), em.arg(3))
        keys = list(dict.fromkeys(n[0] for n in self.notices))   # groups in order of first appearance
        self.e.write(count, bytes([len(keys)]))
        if ordinal >= len(keys): return 0
        self.put_notice(rec, next(n for n in self.notices if n[0] == keys[ordinal]))
        return 1
    def put_notice(self, rec, n):
        key, seq, pkg, title, text = n[:5]
        extra = n[5] if len(n) > 5 else {}
        self.e.write(rec, bytes([extra.get("type", 0x20), extra.get("unread", 1)]))
        self.e.w32(rec + 0x118, key); self.e.w32(rec + 0x124, seq)
        for off, value in ((3, extra.get("key", "m|35|tag6|0x11")), (0x128, extra.get("tag", "tag6")), (0x47c, extra.get("app", "App")),
                           (0x1b8, title), (0x25a, text), (0x524, pkg)):
            self.e.write(rec + off, value.encode() + b"\0")
    def file_open(self, em):
        path = self.e.cstr(em.arg(0))
        if path == "/user/gpspin.txt" and self.e.cstr(em.arg(1)) == "w":      # the report: keep every version the app writes
            self.nextfile += 1; self.fd[self.nextfile] = [bytearray(), -1, path]; self.report = self.fd[self.nextfile][0]; self.reports.append(self.report)
            return self.nextfile
        if path not in self.virtual or self.e.cstr(em.arg(1)) != "r": return 0xfffffffe
        self.nextfile += 1; self.fd[self.nextfile] = [self.virtual[path], 0]
        return self.nextfile
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or entry[1] != -1: return 0xffffffff
        entry[0].extend(self.e.read(em.arg(1), em.arg(2))); return em.arg(2)
    def file_read(self, em):
        data, offset = self.fd[em.arg(0)]
        chunk = data[offset:offset + em.arg(2)]
        self.e.write(em.arg(1), chunk); self.fd[em.arg(0)][1] += len(chunk)
        return len(chunk)

s = Capture(); e = s.e; s.seed_txt()
# Real firmware font loader + real Samsung language-pack bitmap fonts.
loaded = {}
for size, path in font_sizes.items():
    if size not in (20, 24, 32): continue
    ptr = e.call(0x2c288010, e.put_cstr("P:/nand/system/font/" + path.name), max_insns=200_000_000)
    assert ptr, f"Firmware failed to load {path.name}"
    e.w32(ptr + 0x18, 0)  # startup is absent; explicitly initialize fallback pointer
    loaded[size] = ptr
print("Emulator LVGL heap after required font loads:", hex(e.heap), flush=True)
assert e.heap < 0x20600000, "LVGL font heap overlaps app heap"
medium_sizes = [86, 48, 44, 40, 36, 32, 30, 28, 24, 23, 20]
for index, size in enumerate(medium_sizes):
    chosen = min(loaded, key=lambda n: abs(n-size))
    e.w32(0x2010b0e0 + index * 4, loaded[chosen])
assert 20 in loaded and 24 in loaded and 32 in loaded
hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
# Reuse the test rig's real label traversal, not a reconstructed UI.
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
assert ["Home controls"] in names and ["GPS pin test"] in names, names
print("Actual AppHub rows:", names, flush=True)

def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    assert s.flushes, "No real framebuffer flush"
    rendered = s.png(str(output / name), scale=1)
    if name in ("watch-hub.png", "watch-hub-return.png"):
        # Memory labels survive renderer failures. Check visible white glyphs in
        # each name region too, excluding the colored icons and heading.
        for top, bottom in ((85, 125), (185, 225), (275, 330))[:len(rows)]:
            white = sum(min(pixel) > 220 for pixel in
                        rendered.crop((84, top, 252, bottom)).getdata())
            assert white > 30, f"Hub row text vanished in {name} at y={top}"
    print("Captured", name, "real RGB565 framebuffer", flush=True)
    return rendered

if args.raw_hub_only:
    # A separate process preserves the untouched renderer state for this evidence.
    shot(hub, "watch-hub-unmodified.png")
    sys.exit(0)
# The upstream screenshot harness has an incomplete rounded-child mask path.
# Apply its square-card workaround BEFORE the first frame. Changing styles after
# rendering the raw Hub leaves stale mask/cache state and can erase row labels.

# ---- the store: fake accessors (s.notices) AND the raw RAM list the patch's assembly walks, built from the same spec
from PIL import Image
checks = []
def check(ok, what):
    checks.append(bool(ok)); print("%s  %s" % ("ok  " if ok else "FAIL", what), flush=True)
locks = []
e.hook(0x2c0eb2c8, lambda em: locks.append("L") or 0); e.hook(0x2c0eb2b4, lambda em: locks.append("U") or 0)
HEAD, NODE = 0x20109d80, 0x568
top = [0x3cd30000]                                                                      # PSRAM, like the real nodes (0x3cd30bf8..)
e.uc.mem_map(0x3cd30000, 0x1f4000)                                                            # PSRAM arena [0x3cd30000, 0x3cf24000): the emulator maps RAM only at 0x20000000
def alloc(n):
    a = top[0]; top[0] += (n + 15) & ~15; e.write(a, bytes(n)); return a
def mkrec(pkg, title, text, typ, unread=1):
    r = alloc(0x600); e.write(r, bytes([typ, unread])); e.write(r + 0x524, pkg.encode() + b"\0"); e.write(r + 0x1b8, title.encode() + b"\0"); e.write(r + 0x25a, text.encode() + b"\0"); return r
def set_store(groups):
    """groups: list of (key, [(seq, pkg, title, text, type)]) -> s.notices (accessors) and the raw list (head record = first member, members each their own record)"""
    s.notices = [(key, seq, pkg, title, text, {"type": typ}) for key, members in groups for (seq, pkg, title, text, typ) in members]
    heads = []
    for key, members in groups:
        h = mkrec(*members[0][1:4], members[0][4]); ms = [mkrec(*m[1:4], m[4]) for m in members]
        e.w32(h + 0x588, len(ms)); e.w32(h + 0x598, ms[0] + NODE if ms else 0)
        for i, m in enumerate(ms): e.w32(m + NODE + 8, ms[(i + 1) % len(ms)] + NODE); e.w32(m + NODE + 0x10, m)
        heads.append(h)
    e.w32(HEAD + 4, len(heads)); e.w32(HEAD + 0x14, heads[0] + NODE if heads else 0)
    for i, h in enumerate(heads): e.w32(h + NODE + 8, heads[(i + 1) % len(heads)] + NODE); e.w32(h + NODE + 0x10, h)
PK = "dev.fit3.home"
HOME = (40, PK, "Fit 3 Link", "", 0x23)
GPS = (41, PK, "GPS transmitting", "GPS transmitting", 0x23)
OTHER = (50, "com.whatsapp", "Ana", "GPS is not ours", 0x20)
JUNK26, JUNK1B = (60, "x.y", "t", "t", 0x26), (61, "x.y", "t", "t", 0x1b)
s.linked = 1
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["GPS pin test"])]
set_store([(1003, [OTHER]), (70009, [HOME, GPS]), (80001, [JUNK26, JUNK1B])])
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
record = 0x200fb4e4 + 0x10 * 0x30
locks.clear()
app = e.call(e.u32(record + 0x1c) & ~1, s.opens[-1][2]); e.w32(record + 0x10, app); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
def visible_controls(): return [o for o in children(e, app) if not Rig.hidden(s, o)]
def pump(ms): s.tick += ms; e.call(0x2c28a46c, max_insns=4_000_000_000)
def tap(name):
    hit = [o for o in visible_controls() if name in labels(o)]
    assert len(hit) == 1, (name, labels(app)); e.call(A["event_send"], hit[0], 7, 0)
def green(img):
    n = 0
    for y in range(150, 190):
        for x in range(0, 40):
            R, G, B = img.getpixel((x, y))
            if G > 150 and R < 160 and B < 80: n += 1
    return n
def pin_obj():
    # the lv_img the app made: the only child of the app root whose class is lv_img
    return [o for o in children(e, app) if e.u32(o) == 0x2c388b94]
def rep(): return bytes(s.reports[-1]).decode("ascii")
print("screen:", labels(app), flush=True); print(rep(), flush=True)
r = rep(); pins = pin_obj()
check(len(pins) == 1, "exactly one lv_img object on the app screen")
stages = [bytes(x).decode("ascii").split("\n")[0] for x in s.reports]
check(stages[:3] == ["GPSPIN1 stage=1", "GPSPIN1 stage=2", "GPSPIN1 stage=3"], "report rewritten at stage 1, 2, 3 (%s)" % stages[:3])
check("pred asm=1 model=1 scan_pins=1\n" in r, "predicate: assembly = C model = firmware-accessor scan = 1 (GPS present)")
check("raw g=3 m=5 bad=0 | nt g=3 n=5 ours=2\n" in r, "raw RAM list counts equal the accessor counts (groups 3, records 5)")
check(" xy=5,158 wh=24,24 src=ok vis=1 force=0\n" in r and "pin made=1 cls=2c388b94 flags=" in r, "pin at 5,158, 24x24, image source is our pixels, visible")
check(locks.count("L") == locks.count("U") and locks.count("L") >= 1, "notice mutex balanced (%d lock / %d unlock)" % (locks.count("L"), locks.count("U")))
img = shot(app, "gpspin-1-gps.png"); check(green(img) > 100, "green pixels around the pin position: %d" % green(img))
# no GPS notice: hidden
set_store([(1003, [OTHER]), (70009, [HOME]), (80001, [JUNK26, JUNK1B])]); locks.clear(); tap("Scan"); pump(100); r = rep()
check("pred asm=0 model=0 scan_pins=0\n" in r and " vis=0 force=0\n" in r, "no GPS notice: predicate 0 everywhere, pin hidden")
check(locks.count("L") == locks.count("U"), "mutex balanced after Scan (%s)" % "".join(locks))
img = shot(app, "gpspin-2-nogps.png"); check(green(img) == 0, "no green pixels: %d" % green(img))
tap("Pin"); pump(100); r = rep(); img = shot(app, "gpspin-3-forced.png")
check(" vis=1 force=1\n" in r and green(img) > 100, "Pin button forces the pin on (green %d)" % green(img))
tap("Pin"); pump(100); check(" vis=0 force=0\n" in rep(), "Pin button off again")
# GPS back, as a member of a group whose head is not GPS; empty store; junk-only store
set_store([(70009, [HOME, GPS])]); tap("Scan"); pump(100); check("pred asm=1 model=1 scan_pins=1\n" in rep(), "GPS as member (head record is Home): found by assembly and model")
set_store([]); tap("Scan"); pump(100); check("pred asm=0 model=0 scan_pins=0\nraw g=0 m=0 bad=0 | nt g=0 n=0 ours=0\n" in rep(), "empty store")
set_store([(1, [JUNK26]), (2, [JUNK1B])]); tap("Scan"); pump(100); check("pred asm=0 model=0 scan_pins=0\n" in rep() and "bad=0" in rep(), "junk types 0x26 / 0x1b only")
# hostile raw list (the accessors stay sane): the assembly and the model must agree on "no pin" and not fault
set_store([(70009, [HOME, GPS])]); e.w32(HEAD + 0x14, 0xdeadbeef); tap("Scan"); pump(100)
check("pred asm=0 model=0" in rep(), "garbage first-node pointer: no pin from both, no fault")
set_store([(70009, [HOME, HOME])]); e.w32(HEAD + 4, 0x7fffffff); e.w32(e.u32(HEAD + 0x14) + 8, e.u32(HEAD + 0x14)); tap("Scan"); pump(100)
check("pred asm=0 model=0" in rep() and rep().startswith("GPSPIN1 stage=3"), "huge group count + self-looping node: bounded, no hang, reaches stage 3")
assert not s.sent, "the test app must never send"
s.opens.clear(); e.call(A["event_send"], app, 12, 0); assert s.opens and s.opens[-1][0] == 3, s.opens
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
