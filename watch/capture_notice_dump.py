#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and launch our installed app from its Hub.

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
                        "/user/hub/a01.f3x": (ROOT / "build/watch/notice_dump.f3x").read_bytes()}
        self.report = None; self.report_closed = 0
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
        if path == "/user/noticedump.txt" and self.e.cstr(em.arg(1)) == "w":      # the report: keep what the app writes
            self.nextfile += 1; self.fd[self.nextfile] = [bytearray(), -1, path]; self.report = self.fd[self.nextfile][0]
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
assert ["Home controls"] in names and ["Notice dump"] in names, names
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

if args.raw_hub_only:
    # A separate process preserves the untouched renderer state for this evidence.
    shot(hub, "watch-hub-unmodified.png")
    sys.exit(0)
# The upstream screenshot harness has an incomplete rounded-child mask path.
# Apply its square-card workaround BEFORE the first frame. Changing styles after
# rendering the raw Hub leaves stale mask/cache state and can erase row labels.

# The band's store: the companion's notices (one a GPS notice, 0x23), another app's, and non-ASCII / long fields.
s.linked = 1
s.notices = [(1003, 50, "com.whatsapp", "Ana\u00e9 \x01Z", "KITCHEN accepted but private text that goes on and on past forty characters", {"type": 0x20, "key": "m|35|wa1|0x11", "app": "WhatsApp"}),
             (70009, 40, "dev.fit3.home", "Fit3 Home Control", "Control lights", {"type": 0x23, "key": "m|35|tag6a|0x11a", "tag": "tagctl"}),
             (70009, 41, "dev.fit3.home", "GPS transmitting", "Tap to stop", {"type": 0x23, "unread": 0, "key": "m|35|tag6b|0x11b", "tag": "taggps"}),
             (80001, 42, "dev.fit3.home", "Other", "not GPS: the prefix is what counts", {"type": 0x23})]
for item in rows:
    e.call(0x2c27d6f6, item, 0, 0)
shot(hub, "noticedump-hub.png")
row = rows[names.index(["Notice dump"])]
e.call(A["event_send"], row, 1, 0)
e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]

record = 0x200fb4e4 + 0x10 * 0x30
app = e.call(e.u32(record + 0x1c) & ~1, argument)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)

def visible_controls():
    return [o for o in children(e, app) if not Rig.hidden(s, o)]
def visible_text():
    return labels(app)
def pump(ms):
    s.tick += ms; e.call(0x2c28a46c, max_insns=4_000_000_000)
def tap(name):
    hit = [o for o in visible_controls() if name in labels(o)]
    assert len(hit) == 1, (name, visible_text())
    e.call(A["event_send"], hit[0], 7, 0)
text = visible_text(); print("screen:", text, flush=True)
report = bytes(s.report).decode("ascii")
print(report, flush=True)
assert report.startswith("NDUMP1 g=3 n=4 ours=3 pin=1 dropped=0") and report.endswith("END\n"), report
assert "G0 R0 t20 u01 seq=50 grp=3eb\n k=m|35|wa1|0x11\n T=Ana?? ?Z X=KITCHEN accepted but private text that g\n" in report, report
assert "G1 R1 t23 u00 PIN seq=41 grp=11179" in report and "G1 R0 t23 u01 seq=40" in report, report
assert " T=GPS transmitting X=Tap to stop\n P=dev.fit3.home A=App 6=taggps\n" in report, report
assert "G2 R0 t23 u01 seq=42" in report and "PIN" not in report.split("G2 R0")[1], report
assert all(c == "\n" or " " <= c < "\x7f" for c in report), "not printable ASCII"
assert "g3 n4 ours3 pin1" in text and "saved %d B" % len(report) in text, text
shot(app, "noticedump-1.png")
# paging: 4 records fit one page; Next wraps to the first page again
tap("Next"); pump(100); assert "g3 n4 ours3 pin1" in visible_text()
# a new notice, then Scan: the file and the screen follow
s.notices.append((90001, 99, "dev.fit3.home", "GPS again", "x", {"type": 0x23}))
tap("Scan"); pump(100)
report = bytes(s.report).decode("ascii")
assert report.startswith("NDUMP1 g=4 n=5 ours=4 pin=2") and "seq=99" in report, report
shot(app, "noticedump-2.png")
# more records than a page: Next shows the rest
for i in range(8): s.notices.append((90001, 200 + i, "com.x", "Rec %d" % i, "t", {}))
tap("Scan"); pump(100); page1 = [t for t in visible_text() if t[:1].isdigit()]
tap("Next"); pump(100); page2 = [t for t in visible_text() if t[:1].isdigit()]
assert page1 and page2 and page1 != page2, (page1, page2)
shot(app, "noticedump-3-page2.png")
# nothing in the store
s.notices = []
tap("Scan"); pump(100)
assert bytes(s.report).decode("ascii").startswith("NDUMP1 g=0 n=0") and "(no notices)" in visible_text(), visible_text()
assert not s.sent, "the dump must never send"
s.opens.clear()
e.call(A["event_send"], app, 12, 0)
assert s.opens and s.opens[-1][0] == 3, s.opens
print("Notice dump capture passed", flush=True)
