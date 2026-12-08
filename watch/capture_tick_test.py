#!/usr/bin/env python3
"""Emulator test of the Tick test app (watch/tick_test.c). The emulator's Screen hooks lv_tick_get and answers with s.tick, a number the test sets: EVERY tick value in this test is fake and says nothing
about a real band. It checks the app's behaviour only (screen text, the log file format, the bounds, the continuation across closing and re-opening). Same harness as capture_gps_pin_test.py.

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
parser.add_argument("--app", choices=("tick_test", "tick_fault"), default="tick_test", help="tick_fault runs the same checks on the Tick fault app and adds the fault-button checks (the emulator cannot show a real fault)")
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
                        "/user/hub/a01.f3x": (ROOT / ("build/watch/%s.f3x" % args.app)).read_bytes()}
        self.store = None; self.writes = []; self.opened = []
        self.fd = {}; self.nextfile = 100; self.opens = []
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, self.file_close)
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
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        if path == "/user/ticktest.txt":
            self.nextfile += 1
            if mode == "w": self.fd[self.nextfile] = [bytearray(), -1, path]; self.opened.append("w"); return self.nextfile
            if mode == "r" and self.store is not None: self.opened.append("r"); self.fd[self.nextfile] = [self.store, 0]; return self.nextfile
            return 0xfffffffe
        if path not in self.virtual or mode != "r": return 0xfffffffe
        self.nextfile += 1; self.fd[self.nextfile] = [self.virtual[path], 0]
        return self.nextfile
    def file_close(self, em):
        entry = self.fd.pop(em.arg(0), None)
        if entry and len(entry) == 3 and entry[1] == -1: self.store = bytes(entry[0]); self.writes.append(self.store)
        return 0
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or entry[1] != -1: return 0xffffffff
        assert em.arg(2) <= 512, "write chunk over 512 bytes"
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
TITLE = "Tick fault" if args.app == "tick_fault" else "Tick test"
assert ["Home controls"] in names and [TITLE] in names, names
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

from PIL import Image
checks = []
def check(ok, what):
    checks.append(bool(ok)); print("%s  %s" % ("ok  " if ok else "FAIL", what), flush=True)
s.linked = 1
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index([TITLE])]
def pump(ms): s.tick += ms; e.call(0x2c28a46c, max_insns=4_000_000_000)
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
def txt(): return bytes(s.store).decode("ascii") if s.store is not None else ""
# FAKE ticks from here on: the values below are set by this script
s.tick = 5000
app = open_app(); text = labels(app); print("screen:", text, flush=True)
check(txt() == "1 5000 - app opened\n", "open writes one 'app opened' line with the (fake) tick: %r" % txt())
check(any(t.startswith("ms 5000") for t in text) and "0:00:05" in text, "screen shows ms and h:mm:ss: %s" % text)
check("line 1 saved" in text and "rtc: not read" in text, "line counter, saved flag, RTC not read")
if args.app == "tick_fault":
    def find0(o, want):
        for c in children(e, o):
            if want in labels(c): return find0(c, want) or c
            r = find0(c, want)
            if r: return r
    b0 = find0(app, "Fault now (reboots band)"); before0 = txt(); s.tick += 300; e.call(A["event_send"], b0, 7, 0)
    check(b0 and txt() == before0 and "FAULT" not in txt(), "a press 300 ms after open is ignored (guard against the opening tap), nothing written: %r" % txt()[-40:])
    s.tick -= 300
shot(app, "ticktest-1-open.png")
n = len(s.writes)
pump(1000); pump(1000); pump(1000)
check(len(s.writes) == n, "no file write between the 10 s lines (%d writes)" % (len(s.writes) - n))
print("labels after 3 s:", labels(app), flush=True)
check(any(t.startswith("ms 8") and t[3:].isdigit() for t in labels(app)) and "0:00:08" in labels(app), "display follows the tick each second")
s.tick = 15000; pump(0)
check(txt() == "1 5000 - app opened\n2 15000 -\n", "a reading is added after 10 s of tick: %r" % txt())
pump(5000); check(txt().count("\n") == 2, "5 s later no new line")
s.tick = 25000; pump(0); check(txt().endswith("3 25000 -\n"), "next line at +10 s")
s.tick = 3600000 + 61000; pump(0); check(txt().endswith("4 3661000 -\n") and "1:01:01" in labels(app), "a tick jump (screen off gap) is logged as seen, h:mm:ss 1:01:01")
s.tick = 4294967295; pump(0); check(txt().endswith("5 4294967295 -\n") and any(t.startswith("ms 4294967295") for t in labels(app)), "raw u32 maximum is shown and written as is")
s.tick = 9999; pump(0); check(txt().endswith("6 9999 -\n"), "u32 wrap: 10 s after 4294967295 is 9999 and the line is still written (unsigned difference)")
# close and re-open ("after a reboot" in the fake): earlier lines kept, counter continues, an open line first
close_app(app); before = txt(); s.tick = 100; reads = s.opened.count("r")
app = open_app()
check(s.opened.count("r") == reads + 1 and txt().startswith(before) and txt().endswith("7 100 - app opened\n"), "re-open reads the file, keeps the old lines, continues the counter: %r" % txt()[-40:])
check(any(t.startswith("line 7") for t in labels(app)), "screen counter 7")
# bounded: many readings keep 60 lines
for i in range(150): s.tick += 10000; pump(0)
lines = txt().split("\n")[:-1]
check(len(lines) == 60 and len(txt()) < 2048, "file bounded: %d lines, %d bytes" % (len(lines), len(txt())))
nums = [int(l.split()[0]) for l in lines]
check(nums == list(range(nums[0], nums[0] + 60)) and nums[0] > 7 and nums[-1] >= 150, "newest 60 kept, counter consecutive: first %r last %r" % (lines[0], lines[-1]))
check(all(len(w) < 2048 for w in s.writes), "every write is under 2 KB (largest %d B)" % max(len(w) for w in s.writes))
check(not s.sent, "the app never sends")
shot(app, "ticktest-2-later.png")
if args.app == "tick_fault":
    # Fault button. NOT a faithful fault: the emulator only shows that the code reaches the undefined instruction; what the real firmware does with it is not tested here.
    def find(o, want):
        for c in children(e, o):
            if want in labels(c) or want in [x for x in labels(c)]: return find(c, want) or c
            r = find(c, want)
            if r: return r
        return None
    before = txt()
    check(any("Fault now (reboots band)" in t for t in labels(app)) and TITLE in labels(app), "the button is labelled and the title is %r: %s" % (TITLE, labels(app)))
    check("FAULT TRIGGERED" not in txt(), "no fault line anywhere in the file after all the earlier steps (opening, 150 readings, re-open): no tap, no fault")
    btn = find(app, "Fault now (reboots band)")
    check(btn, "button object found")
    n = len(s.writes); e.call(A["event_send"], btn, 7, 0)
    check(txt().endswith(" - FAULT TRIGGERED\n") and len(s.writes) == n + 1, "tap writes exactly one '<n> <tick> - FAULT TRIGGERED' line, file closed: %r" % txt()[-40:])
    check("FAULT in 2 s" in labels(app), "screen says the fault is armed")
    n = len(s.writes); e.call(A["event_send"], btn, 7, 0); pump(0)
    check(len(s.writes) == n, "a second tap while armed writes nothing")
    pump(1000); check(True, "1 s after the tap: no fault yet"); n = len(s.writes)
    faulted = None
    try: pump(1000)
    except BaseException as ex: faulted = ex
    check(faulted is not None and len(s.writes) == n, "2 s after the tap the emulator hits the undefined instruction (%s: %s), with no file write in between; emulator evidence only" % (type(faulted).__name__, faulted))
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
