#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and drive the Map app (watch/map_app.c) from its Hub.

Places a generated /user/map.bin (watch/mapbin.py, written as the companion's MapBuilder writes it) in the emulated file
system, opens the app, and checks: it loads and draws the map; the buttons change zoom and rotation (the app's state file
/user/mapapp.txt and the heading label show the values); a drag pans; the screen is only redrawn when the view changed;
clicks in the first 800 ms are ignored (Exit then does not leave); Exit leaves after that. Then reopens the app with a
missing, truncated, corrupt, too large and a maximum size file: each shows its message (or the map) and nothing crashes.
The emulator's clock is the harness's own counter, so this checks logic, not timing.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys
import time
import zlib

ROOT = Path(__file__).resolve().parent.parent
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
STOCK_HASH = "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--stock", type=Path, default=ROOT / ".research/fit3-flasher/firmware/stock-aza3.bin")
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
parser.add_argument("--out", type=Path, default=ROOT / "build/screenshots")
parser.add_argument("--reuse-build", action="store_true", help="reuse already built app and emulator firmware")
parser.add_argument("--preview-only", action="store_true", help="capture and check the initial map screen only")
parser.add_argument("--hud-only", action="store_true", help="run the HUD, recenter, GPS hold and pin-arming checks")
parser.add_argument("--alerts-only", action="store_true", help="check the combined alert setting and alert output")
parser.add_argument("--speed-only", action="store_true", help="run only the 120 km/h time-tracking scenario")
parser.add_argument("--pace-only", action="store_true", help="run only the third-row pace scenario")
parser.add_argument("--runui-only", action="store_true", help="capture the run UI proposal screens (docs/map-run-ui-proposal.md)")
parser.add_argument("--slots-only", action="store_true", help="run only the named-slot scenario (switch, corrupt slot, invalidation)")
parser.add_argument("--persist-only", action="store_true", help="run only the no-GPS close/reopen scenario")
parser.add_argument("--worker-only", action="store_true", help="run only the resident alert worker scenario (vibrations while the Map is closed)")
args = parser.parse_args()
toolkit, stock, output = args.toolkit.resolve(), args.stock.resolve(), args.out.resolve()
assert subprocess.check_output(["git", "-C", str(toolkit), "rev-parse", "HEAD"], text=True).strip() == PIN
assert hashlib.sha256(stock.read_bytes()).hexdigest() == STOCK_HASH, "Wrong private stock input"
private = ROOT / "build/watch-emulator-private"
private.mkdir(parents=True, exist_ok=True)
output.mkdir(parents=True, exist_ok=True)
for part in ("src/emu", "src/firmware", "src/assets", "src/f3x"):
    sys.path.insert(0, str(toolkit / part))
sys.path.insert(0, str(ROOT / "watch"))
import fwx
import lvlang
import lvfont
import mapbin
from screenshot import Screen, children, W
from probe_lvgl import A
from rig import Rig

run_cmd = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
package = private / "hub-emulator-only.bin"
if not args.reuse_build:
    run_cmd("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
    run_cmd("python3", ROOT / "watch/build_tile_package.py", stock, package, "--toolkit", toolkit, "--no-bluetooth-patches")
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

roads, route, length = mapbin.sample()
water = [(0, [(-300, 150), (-200, 160), (-100, 140), (0, 150)])]
SAMPLE = mapbin.encode(roads, route, length, 523000000, 134000000, magic=b"MAP2", water=water)
assert mapbin.decode(SAMPLE)["route"] == route
assert mapbin.decode(SAMPLE)["water"] == water
FIX = {}                                                     # the fixtures tests/mapfile_test.c uses, made the same way
for name, data in mapbin.fixtures(ROOT / "build/watch/mapfix").items():
    FIX[name] = data


class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/map_app.f3x").read_bytes(),
                        "/user/map.bin": SAMPLE}
        self.log = bytearray(); self.saves = 0; self.reads = {}
        self.point = (0, 0)
        self.fd = {}; self.nextfile = 100; self.opens = []; self.screen_on = 0; self.screen_off_calls = []
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, lambda em: self.fd.pop(em.arg(0), None) and 0 or 0)
        self.e.hook(0x2c142ee0, self.file_write)
        self.e.hook(0x2c1435e0, lambda em: 0)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        self.motor = []; self.e.hook(0x2c1423f8, lambda em: self.motor.append(em.arg(0)) or 1)
        self.e.hook(0x2c224f2c, lambda em: setattr(self, "screen_on", self.screen_on + 1) or 0)
        self.e.hook(0x2c224d60, lambda em: self.screen_off_calls.append(em.arg(0)) or 0)
        self.e.hook(0x2c279310, lambda em: self.e.write(em.arg(1), struct.pack("<ii", *self.point)) or 0)   # lv_indev_get_point: the test's finger
        self.gesture = 0; self.consumed = 0
        self.e.hook(0x2c279336, lambda em: self.gesture)
        self.e.hook(0x2c224f04, lambda em: setattr(self, "consumed", self.consumed + 1) or 0)
        self.linked = 0; self.notices = []; self.sent = []
        self.e.hook(0x2c0e6ef4, lambda em: self.linked)
        self.e.hook(0x2c0ed1f8, self.fetch_notice)
        self.e.hook(0x2c0eb840, self.list_notice)
        self.e.hook(0x2c112f58, lambda em: self.sent.append((em.arg(0), self.e.cstr(em.arg(1), 120)[:em.arg(2)])) or 1)
    def put_notice(self, rec, n):
        key, seq, pkg, title, text = n
        self.e.w32(rec + 0x118, key); self.e.w32(rec + 0x124, seq)
        for off, value in ((0x1b8, title), (0x25a, text), (0x524, pkg)):
            self.e.write(rec + off, value.encode() + b"\0")
    def fetch_notice(self, em):
        inside = [n for n in self.notices if n[0] == em.arg(2)]
        self.e.write(em.arg(4), bytes([len(inside)]))
        if em.arg(3) < len(inside): self.put_notice(em.arg(0), inside[em.arg(3)])
        return 0
    def list_notice(self, em):
        keys = list(dict.fromkeys(n[0] for n in self.notices))
        self.e.write(em.arg(5), bytes([len(keys)]))
        if em.arg(4) >= len(keys): return 0
        self.put_notice(em.arg(0), next(n for n in self.notices if n[0] == keys[em.arg(4)]))
        return 1
    def file_open(self, em):
        path = self.e.cstr(em.arg(0)); mode = self.e.cstr(em.arg(1))
        if path == "/user/mapapp.txt" and mode == "w":
            self.nextfile += 1; self.fd[self.nextfile] = [bytearray(), -1]; self.saves += 1
            return self.nextfile
        if path in ("/user/mapview.bin", "/user/mapstep.bin", "/user/mapactive.bin", "/user/mapmulti.bin", "/user/mapcfg.bin") and mode == "w":  # kept for the next open
            self.nextfile += 1; self.virtual[path] = bytearray(); self.fd[self.nextfile] = [self.virtual[path], -1]
            return self.nextfile
        data = self.virtual.get(path)
        if data is None or mode != "r": return 0xfffffffe
        self.nextfile += 1; self.fd[self.nextfile] = [data, 0]; self.reads[path] = self.reads.get(path, 0) + 1
        return self.nextfile
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or entry[1] != -1: return 0xffffffff
        entry[0].extend(self.e.read(em.arg(1), em.arg(2)))
        if all(entry[0] is not self.virtual.get(path) for path in ("/user/mapview.bin", "/user/mapstep.bin", "/user/mapactive.bin", "/user/mapmulti.bin")): self.log = entry[0]
        return em.arg(2)
    def file_read(self, em):
        data, offset = self.fd[em.arg(0)]
        chunk = data[offset:offset + min(em.arg(2), 4096)]      # at most 4 KB per call: the app must loop until the end
        self.e.write(em.arg(1), chunk); self.fd[em.arg(0)][1] += len(chunk)
        return len(chunk)

s = Capture(); e = s.e; s.seed_txt()
e.uc.mem_map(0xfffff000, 0x1000); e._pages.add(0xfffff000)     # as capture_mapprobe.py / capture_tile.py ("Harness fault")
loaded = {}
for size, path in font_sizes.items():
    if size not in (20, 24, 32, 48, 86): continue
    ptr = e.call(0x2c288010, e.put_cstr("P:/nand/system/font/" + path.name), max_insns=200_000_000)
    assert ptr, f"Firmware failed to load {path.name}"
    e.w32(ptr + 0x18, 0)
    loaded[size] = ptr
assert e.heap < 0x20600000, "LVGL font heap overlaps app heap"
# The firmware heap reuses freed blocks and may never reach the app heap (see capture_mapprobe.py for why).
fw_size, fw_freed = {}, {}
def fw_alloc(n):
    r = (max(n, 1) + 7) & ~7
    p = fw_freed[r].pop() if fw_freed.get(r) else e.alloc(r)
    assert e.heap <= 0x20600000, "the emulator's firmware heap reached the app heap (%#x)" % e.heap
    e.write(p, bytes([e.poison]) * r); fw_size[p] = r
    return p
def fw_free(p):
    r = fw_size.pop(p, None)
    if r is not None: fw_freed.setdefault(r, []).append(p)
    return 0
def fw_realloc(p, n):
    q = fw_alloc(n)
    if p: e.write(q, e.read(p, min(n, fw_size.get(p, n)))); fw_free(p)
    return q
e.hook(0x2c14a7e4, lambda em: fw_alloc(em.arg(0)))
e.hook(0x2c14a7ec, lambda em: fw_realloc(em.arg(0), em.arg(1)))
e.hook(0x2c14a7fe, lambda em: fw_free(em.arg(0)))
# The app heap: also reuse freed blocks (the app is opened seven times, 230 KB each), filled with a poison byte on reuse.
app_size, app_freed, app_live = {}, {}, {"n": 0, "bytes": 0, "peak": 0}
def app_alloc(em):
    n = (em.arg(0) + 15) & ~15 or 16
    p = app_freed[n].pop() if app_freed.get(n) else None
    if p is None: p = s.heap; s.heap += n
    e.write(p, bytes([0xa5]) * n); app_size[p] = n; app_live["n"] += 1
    app_live["bytes"] += n; app_live["peak"] = max(app_live["peak"], app_live["bytes"])
    return p
def app_free(em):
    p = em.arg(0); n = app_size.pop(p, None)
    if n is not None: app_freed.setdefault(n, []).append(p); app_live["n"] -= 1; app_live["bytes"] -= n
    return 0
e.hook(0x2c0eb00c, app_alloc); e.hook(0x2c0eb018, app_free)
medium_sizes = [86, 48, 44, 40, 36, 32, 30, 28, 24, 23, 20]
for index, size in enumerate(medium_sizes):
    chosen = min(loaded, key=lambda n: abs(n-size))
    e.w32(0x2010b0e0 + index * 4, loaded[chosen])

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
print("Actual AppHub rows:", names, flush=True)
assert ["Home controls"] in names and ["Map"] in names, names
for item in rows:
    e.call(0x2c27d6f6, item, 0, 0)
s.show(hub); e.call(0x2c2782a8, hub); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
s.png(str(output / "mapapp-hub.png"), scale=1)
row = rows[names.index(["Map"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
app = None
def open_app():
    global app
    app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
    e.w32(record + 0x10, app)
    e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
def close_app():
    e.call(0x2c27b164, app, max_insns=400_000_000)            # lv_obj_del of the window: the Hub's host calls the app's destroy
def visible(o):
    return not Rig.hidden(s, o)
def all_visible(o, out):
    for c in children(e, o):
        if visible(c):
            out.append(c); all_visible(c, out)
    return out
def vtext():
    return [Rig.text(s, o) for o in all_visible(app, []) if e.u32(o) == 0x2c388a94]
def pill(text):          # the error screen's Exit pill (the map screen has no pills: its controls are drawn into the picture)
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) == 1, (text, [labels(o) for o in hits], vtext())
    e.call(A["event_send"], hits[0], 7, 0, max_insns=400_000_000)
def run(ms, step=50):
    for _ in range(ms // step):
        s.tick += step; e.call(0x2c28a46c, max_insns=4_000_000_000)
IMG_Y = 0
ZONES = {"Z+": (123, 358), "Z-": (43, 358), "gear": (32, 38), "Exit": (224, 38),     # closed header
         "L": (35, 358), "Fit": (97, 358), "N": (159, 358), "R": (221, 358)}           # the open menu
ui = {"menu": False, "t": 0}
def picture():           # the first child (then the labels, the dot and the text below)
    return children(e, app)[0]
def touch(x, y):         # a tap on the picture: press and release without moving
    s.point = (x, IMG_Y + y); e.call(A["event_send"], picture(), 1, 0, max_insns=400_000_000); e.call(A["event_send"], picture(), 8, 0, max_insns=400_000_000)
def hold(x, y, ms):
    s.point = (x, IMG_Y + y)
    e.call(A["event_send"], picture(), 1, 0, max_insns=400_000_000)
    run(ms)
    e.call(A["event_send"], picture(), 8, 0, max_insns=400_000_000)
    run(300)
def longpress(x, y):
    s.point = (x, IMG_Y + y)
    for code in (1, 5, 8):
        e.call(A["event_send"], picture(), code, 0, max_insns=400_000_000)
    run(300)

def tap(name):
    if name in ("L", "Fit", "N", "R") and not ui["menu"]:
        touch(*ZONES["gear"]); ui["menu"] = True
    if name in ("Exit", "Z+", "Z-") and ui["menu"]:
        touch(150, 300); ui["menu"] = False                                           # close the menu before using X
    touch(*ZONES[name]); ui["t"] = s.tick
    if name == "gear": ui["menu"] = True
def snap(name):          # a whole new frame (the harness's framebuffer otherwise keeps pixels of areas not redrawn since the Hub)
    s.show(app); e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1); print("Captured", name, flush=True)
def logtext():
    return bytes(s.log).decode("latin-1")
def state():
    t = logtext()
    v = re.search(r"zoom (\d+) sh \d+ ang (\d+) x (-?\d+) y (-?\d+)", t); f = re.search(r"made (\d+) drawn (\d+) segs (\d+) drags (\d+)", t)
    assert v and f, t
    return dict(zoom=int(v[1]), angle=int(v[2]), x=int(v[3]), y=int(v[4]), made=int(f[1]), drawn=int(f[2]), segs=int(f[3]), drags=int(f[4]),
                early=int(re.search(r"early (\d+)", t)[1]))
def mapfb():
    return bytes(s.fb[IMG_Y * W * 2:(IMG_Y + 402) * W * 2])

def check_high_speed():
    # Drive the real Map app from the wire-format config. Five seconds at
    # 120 km/h advances about 167 m, or 13.9% of this 1,200 m route.
    s.virtual["/user/map.bin"] = SAMPLE
    s.virtual.pop("/user/mappos.bin", None); s.virtual.pop("/user/mapgps.bin", None)
    s.virtual.pop("/user/mapview.bin", None)
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HH", 0, 1200)
    open_app(); run(1000); ui["menu"] = False
    tap("gear"); touch(128, 82); touch(97, 358); run(5000); touch(97, 358); run(300)
    touch(150, 300); ui["menu"] = False; run(300)
    touch(128, 50); run(300); touch(128, 50); run(300)
    assert any(x in vtext() for x in ("13%", "14%", "15%")), ("120 km/h progress", vtext())
    snap("mapapp-120kmh.png")
    longpress(209, 358)  # paused dock button: stop clears the estimate without releasing as a tap
    assert bytes(s.virtual["/user/mapstep.bin"])[:4] != b"MST2", "held play/pause kept the checkpoint"
    touch(209, 358); run(1000)
    assert bytes(s.virtual["/user/mapstep.bin"])[:4] == b"MST2", "play did not restart the estimate"
    longpress(209, 358)
    assert bytes(s.virtual["/user/mapstep.bin"])[:4] != b"MST2", "held playing button kept the checkpoint"
    close_app(); s.virtual.pop("/user/mapcfg.bin", None)
    print("Map 120 km/h progress passed", flush=True)

def check_alert_switch():
    s.virtual["/user/map.bin"] = SAMPLE
    for k in ("/user/mappos.bin", "/user/mapgps.bin", "/user/mapview.bin", "/user/mapstep.bin"):
        s.virtual.pop(k, None)
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<8H", 0, 1200, 0, 75, 1, 1, 1, 3)
    open_app(); run(1000); ui["menu"] = False
    def settings():
        touch(32, 38); touch(220, 30); run(300)
        assert "Run alerts" in vtext(), vtext()
    def close_settings():
        touch(30, 30); touch(30, 30); run(300)
    def strip_on():
        pix = mapfb(); cy = struct.pack("<H", 0x05df)
        return all(pix[(101 * W + x) * 2:(101 * W + x) * 2 + 2] == cy for x in (1, 2, 3, 250, 252))
    settings(); assert "On" in vtext(), vtext()
    snap("mapapp-settings-alerts-on.png")
    touch(100, 330); run(300)
    assert "Off" in vtext() and struct.unpack_from("<H", s.virtual["/user/mapcfg.bin"], 18)[0] == 2
    snap("mapapp-settings-alerts-off.png")
    close_settings(); touch(209, 358); run(300); m0 = len(s.motor)
    for _ in range(16):
        run(250); assert not strip_on(), "muted alert strip appeared"
    assert len(s.motor) == m0, "muted alert vibrated"
    settings(); touch(100, 330); run(300)
    assert "On" in vtext() and struct.unpack_from("<H", s.virtual["/user/mapcfg.bin"], 18)[0] == 3
    close_settings(); m0 = len(s.motor)
    for _ in range(16):
        run(250)
        if strip_on() and len(s.motor) > m0: break
    else: raise AssertionError("enabled alert did not show and vibrate")
    close_app(); s.virtual.pop("/user/mapcfg.bin", None)
    print("Map combined alert setting passed", flush=True)

def check_pace_row():
    # Pace tab while there is no GPS: tracking mode, slower / faster, and the pace shown.
    s.virtual["/user/map.bin"] = SAMPLE
    for k in ("/user/mappos.bin", "/user/mapgps.bin", "/user/mapview.bin", "/user/mapcfg.bin", "/user/mapstep.bin"): s.virtual.pop(k, None)
    open_app(); run(1000); ui["menu"] = False
    tap("gear"); run(300)
    assert "Controls" in vtext() and "View" in vtext(), vtext()
    snap("mapapp-controls-view.png")
    touch(35, 358); run(700); assert state()["angle"] == 15
    touch(128, 82); run(300); snap("mapapp-controls-track.png")
    touch(150, 200); run(300); assert "Controls" not in vtext(), vtext()
    tap("gear"); touch(210, 82); run(300)
    assert "4.5" in vtext(), vtext()
    snap("mapapp-pace-speed.png")
    touch(68, 300); run(300); assert "4.0" in vtext(), vtext()
    touch(188, 300); run(300); touch(188, 300); run(300); assert "5.0" in vtext(), vtext()
    touch(128, 130); run(300); assert "12:00" in vtext(), vtext()
    snap("mapapp-pace-pace.png")
    touch(188, 300); run(300); assert "10:55" in vtext(), vtext()
    touch(68, 300); run(300); touch(68, 300); run(300); assert "13:20" in vtext(), vtext()
    touch(128, 130); run(300); assert "75" in vtext(), vtext()
    snap("mapapp-pace-steps.png")
    touch(188, 300); run(300); assert "80" in vtext(), vtext()
    touch(128, 130); run(300); assert "4.5" in vtext(), vtext()
    # the band's own choice stands: the phone's settings file no longer overrides speed, mode or stride
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HHHH", 0, 1200, 1, 150); run(4000)
    assert "4.5" in vtext(), vtext()
    s.virtual.pop("/user/mapcfg.bin", None)
    # Holding changes repeatedly, and releasing does not add another tap.
    hold(188, 300, 2500)
    fast = float(next(t for t in vtext() if t.replace(".", "", 1).isdigit()))
    assert fast > 9.0, ("held speed did not accelerate", vtext())
    touch(68, 300); run(300)
    assert str(round(fast - 0.5, 1)) in vtext(), vtext()
    touch(45, 82); run(300)
    before = state()["angle"]
    hold(35, 358, 1200); run(500)
    after = state()["angle"]
    assert (after - before) % 360 >= 45, (before, after)
    touch(128, 82); run(300)
    hold(221, 358, 1500)
    forward = step_state()["dist"]
    assert forward > 0, forward
    hold(35, 358, 1000)
    assert step_state()["dist"] < forward, (forward, step_state())
    touch(210, 82); touch(128, 130); touch(128, 130); run(300)
    stride = step_state()["stride"]
    hold(188, 300, 1000)
    assert step_state()["stride"] > stride, (stride, step_state())
    touch(25, 34); run(300); assert "Controls" not in vtext(), vtext()
    close_app()
    # The band uses the same fine/coarse progression as the companion slider, up to 120 km/h.
    s.virtual.pop("/user/mapstep.bin", None)
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HHHH", 0, 400, 0, 75)
    open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(210, 82); run(300)
    assert "40.0" in vtext(), vtext()
    touch(188, 300); run(300); assert "44.0" in vtext(), vtext()
    hold(188, 300, 10000); run(300); assert "120.0" in vtext(), vtext()
    touch(188, 300); run(300); assert "120.0" in vtext(), vtext()
    touch(128, 130); run(300); assert "0:30" in vtext(), vtext()
    touch(68, 300); run(300); assert "0:31" in vtext(), vtext()
    touch(128, 130); touch(128, 130); run(300); assert "116.0" in vtext(), vtext()
    close_app(); s.virtual.pop("/user/mapcfg.bin", None)
    print("Map control pages and held controls passed", flush=True)

MS = struct.Struct("<4s16I")      # mapstepstate.h: magic, key, distance16, time rem, playing, valid, last, step rem, stride, mode, speed, pace_s, pace_local, pace_view, tick, lap, checksum
def step_state():
    data = bytes(s.virtual["/user/mapstep.bin"])
    assert len(data) == MS.size and data[:4] == b"MST2", data
    v = MS.unpack(data)
    return dict(dist=v[2], playing=v[4], valid=v[5], last=v[6], stride=v[8], mode=v[9], speed=v[10], pace_s=v[11], local=v[12], view=v[13], tick=v[14], lap=v[15])

def check_persist():
    # No GPS, time mode: the estimate survives a close, and the time closed counts (the uptime tick runs on).
    s.virtual["/user/map.bin"] = SAMPLE
    for k in ("/user/mappos.bin", "/user/mapgps.bin", "/user/mapview.bin", "/user/mapstep.bin"): s.virtual.pop(k, None)
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HH", 0, 120)       # 12 km/h: 200 m a minute
    open_app(); run(1000); ui["menu"] = False
    tap("gear"); touch(128, 82); touch(97, 358); run(1000); close_app()
    st = step_state(); assert st["playing"] == 1 and st["mode"] == 0 and st["speed"] == 120 and st["tick"] == s.tick, (st, s.tick)
    d0 = st["dist"]; s.tick += 60000                                                 # closed for a minute
    open_app(); run(500); close_app()
    st = step_state(); assert d0 + 3200 <= st["dist"] <= d0 + 3200 + 16 * 4, ("a minute closed at 12 km/h is 200 m", d0, st)
    open_app(); run(1000); ui["menu"] = False
    touch(128, 50); run(300); touch(128, 50); run(300)
    assert any(x in vtext() for x in ("17%", "18%")), ("reopened progress", vtext())
    snap("mapapp-persist-reopened.png")
    # paused stays paused: the time closed is not counted
    tap("gear"); touch(128, 82); touch(97, 358); run(300); close_app()
    st = step_state(); d1 = st["dist"]; assert st["playing"] == 0, st
    s.tick += 60000; open_app(); run(500); close_app(); assert step_state()["dist"] == d1, step_state()
    # the band's own Pace tab choice is kept with the estimate; the phone's settings do not replace it at reopen
    open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(210, 82); touch(128, 130); run(300)
    assert "5:00" in vtext(), vtext()
    close_app(); st = step_state(); assert st["local"] == 0 and st["view"] == 1 and st["pace_s"] == 300, st   # the edit is now in the shared settings file:
    c = bytes(s.virtual["/user/mapcfg.bin"])
    assert len(c) == 22 and struct.unpack_from("<H", c, 6)[0] == 120 and struct.unpack_from("<H", c, 18)[0] & 4, c   # 12 km/h, Pace view (MC_F_PACE)
    open_app(); run(4000); ui["menu"] = False; tap("gear"); touch(210, 82); run(300)
    assert "5:00" in vtext(), ("band pace kept", vtext())
    snap("mapapp-persist-pace.png")
    touch(128, 82); touch(160, 358); run(300); close_app()                            # stop clears the checkpoint ...
    assert bytes(s.virtual["/user/mapstep.bin"])[:4] != b"MST2", "stop kept a checkpoint"
    open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(210, 82); run(300)
    assert "5:00" in vtext(), ("... but the next run starts at the last pace", vtext()); close_app()
    s.virtual["/user/mapcfg.bin"] = c[:6] + struct.pack("<H", 100) + c[8:]          # a later phone edit (10 km/h) replaces it
    open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(210, 82); run(300)
    assert "6:00" in vtext(), ("a later phone pace wins", vtext()); close_app()
    s.virtual.pop("/user/mapcfg.bin", None)
    print("Map no-GPS persistence passed", flush=True)

t0 = time.time()
def check_slots():
    global slot2, emptyrefs
    # Named slots, stale GPS isolation, and interrupted replacement.
    slot2 = mapbin.encode([], [], 0, 480000000, 110000000, magic=b"MAP2", water=[(0,[(-10,0),(10,0)])])
    emptyrefs = bytes(464)
    def entry(data, name):
        return struct.pack("<III", zlib.crc32(data), len(data), zlib.crc32(emptyrefs)) + name.encode().ljust(24, b"\0")
    s.virtual["/user/map.bin"] = SAMPLE; s.virtual["/user/map2.bin"] = slot2
    s.virtual["/user/maprefs.bin"] = s.virtual["/user/maprefs2.bin"] = s.virtual["/user/maprefs4.bin"] = emptyrefs
    s.virtual["/user/map4.bin"] = b"damaged"
    s.virtual["/user/mapslots.bin"] = b"MSL1" + entry(SAMPLE,"Home") + entry(slot2,"Park") + bytes(36) + entry(SAMPLE,"Hill")
    s.virtual.pop("/user/mapactive.bin", None); s.virtual.pop("/user/mappos.bin", None)
    open_app(); run(1000); ui["menu"] = False
    assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II",0,zlib.crc32(SAMPLE))
    tap("gear"); s.point=ZONES["N"]; e.call(A["event_send"],picture(),1,0, max_insns=400_000_000); e.call(A["event_send"],picture(),5,0, max_insns=400_000_000); e.call(A["event_send"],picture(),8,0, max_insns=400_000_000)
    assert "Home" in vtext() and "Park" in vtext(), vtext()
    snap("mapapp-map-selector.png")
    # A swipe starting on a card closes just the overlay, never the app.
    card = next(o for o in all_visible(app, []) if labels(o) == ["Home"] and len(children(e, o)) == 1)
    s.opens.clear(); s.gesture = 2
    e.call(A["event_send"], card, 12, 0, max_insns=400_000_000); s.gesture = 0; run(100)
    assert "Home" not in vtext() and s.consumed == 1 and not any(o[0] == 3 for o in s.opens), (vtext(), s.consumed, s.opens)
    s.point=ZONES["N"]; e.call(A["event_send"],picture(),1,0, max_insns=400_000_000); e.call(A["event_send"],picture(),5,0, max_insns=400_000_000); e.call(A["event_send"],picture(),8,0, max_insns=400_000_000)
    assert "Park" in vtext(), vtext()
    pill("Park"); run(1000)
    assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II",1,zlib.crc32(slot2))
    def pos3(seq, crc): return b"POS3" + pos_rec(seq,0,0,0xffff,0xffffffff)[4:] + struct.pack("<I",crc)
    s.virtual["/user/mappos.bin"] = pos3(1,zlib.crc32(SAMPLE)); run(500)
    s.virtual["/user/mappos.bin"] = pos3(2,zlib.crc32(SAMPLE)); run(500)
    assert "pos 0 seq" in logtext(), logtext()
    s.virtual["/user/mappos.bin"] = pos3(3,zlib.crc32(slot2)); run(500)
    s.virtual["/user/mappos.bin"] = pos3(4,zlib.crc32(slot2)); run(500)
    assert "pos 1 seq" in logtext(), logtext()
    # A corrupt fourth map must not replace the active second map.
    tap("gear"); s.point=ZONES["N"]; e.call(A["event_send"],picture(),1,0, max_insns=400_000_000); e.call(A["event_send"],picture(),5,0, max_insns=400_000_000); e.call(A["event_send"],picture(),8,0, max_insns=400_000_000)
    pill("Hill"); run(500)
    assert "Slot unavailable" in vtext(), vtext()
    assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II",1,zlib.crc32(slot2))
    s.virtual["/user/map4.bin"] = SAMPLE
    pill("Hill"); run(500)
    assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II",3,zlib.crc32(SAMPLE))
    s.virtual["/user/mapslots.bin"] = b"MSL1" + entry(SAMPLE,"Home") + bytes(108)
    run(1500); assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II",0xffffffff,0)
    close_app()
    assert bytes(s.virtual["/user/mapmulti.bin"]) == b"MMU1"
    s.virtual.pop("/user/mapslots.bin")
    open_app(); run(1000)
    assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II",0xffffffff,0), "missing index revived legacy map"
    close_app()
    for p in ("/user/mapslots.bin","/user/mapactive.bin","/user/map2.bin","/user/maprefs.bin","/user/maprefs2.bin","/user/maprefs4.bin","/user/map4.bin","/user/mapmulti.bin","/user/mappos.bin","/user/mapview.bin"): s.virtual.pop(p,None)
    print("Map slots passed", flush=True)
def check_hud_follow_pin():
    # Stock and known patched firmware must differ only in the guarded arming write.
    addr, magic = 0x200f6be4, 0xf17a5eed
    signature = {0x2c1da7b4: 0xf1d40000, 0x2c1da7b8: 0x0000bbfb,
                 0x2c3aefb0: 0x681b4b85, 0x2c3aefb4: 0x42934a85,
                 0x2c3af1c8: addr, 0x2c3af1cc: magic, 0x2c3af900: 0,
                 0x2c08005c: 0x2c3a03a4, 0x2c080060: 0x200e7688, 0x2c080064: 0x200fe2dc}
    e.w32(addr, 0); open_app(); assert e.u32(addr) == 0, "stock firmware was armed"; close_app()
    saved = {key: e.u32(key) for key in signature}
    try:
        for key, val in signature.items(): e.w32(key, val)
        open_app(); assert e.u32(addr) == magic, "known patch was not armed"; close_app()
    finally:
        for key, val in saved.items(): e.w32(key, val)
    s.virtual["/user/map.bin"] = SAMPLE
    for key in ("/user/mappos.bin", "/user/mapview.bin", "/user/mapgps.bin"):
        s.virtual.pop(key, None)
    open_app(); run(1000); ui["menu"] = False
    tap("gear"); longpress(*ZONES["Fit"])
    assert "Enable GPS?" in vtext(), ("hold without fix", vtext())
    assert all(t in vtext() for t in ("Controls", "View", "Track", "Pace")), ("header labels hidden by GPS popup", vtext())
    pill("No"); run(300)
    assert "Controls" in vtext() and "View" in vtext(), ("controls did not return", vtext())
    touch(128, 30); ui["menu"] = False; run(300)
    assert "Controls" not in vtext(), "full-width header did not close"
    def pos(seq, x, y):
        return b"POS2" + struct.pack("<IiiHHI", seq, x * 16, y * 16, 42, 0, 800)
    s.virtual["/user/mappos.bin"] = pos(1, 100, 100); run(1200)
    s.virtual["/user/mappos.bin"] = pos(2, 100, 100); run(1500)
    assert "pos 1 seq" in logtext(), logtext()
    tap("Fit"); run(600); map_zoom = state()["zoom"]
    tap("Fit"); run(600); route_zoom = state()["zoom"]
    assert route_zoom > map_zoom, (map_zoom, route_zoom)
    tap("Fit"); run(600)  # follow animates, so the logged view can still describe the prior fit
    s.show(app); e.call(0x2c2782a8, app); run(100)
    def blue_in_locate():
        pix = mapfb()
        return sum(pix[(y * W + x) * 2:(y * W + x) * 2 + 2] == struct.pack("<H", 0x039f)
                   for y in range(330, 390) for x in range(70, 124))
    assert blue_in_locate() > 10, "follow indicator not blue"
    s.virtual["/user/mappos.bin"] = pos(3, 160, 130); run(2500)
    s.show(app); e.call(0x2c2782a8, app); run(100)
    pix = mapfb(); dot = [(x, y) for y in range(110, 300) for x in range(50, 200)
                          if pix[(y * W + x) * 2:(y * W + x) * 2 + 2] == struct.pack("<H", 0x039f)]
    assert dot, "position dot missing"
    dx = sum(x for x, y in dot) / len(dot); dy = sum(y for x, y in dot) / len(dot)
    assert abs(dx - 128) <= 3 and abs(dy - 201) <= 3, ("follow did not center moved fix", dx, dy)
    longpress(*ZONES["Fit"])
    assert "Disable GPS?" in vtext(), ("hold with fix", vtext())
    pill("No"); run(300)
    tap("Fit"); run(600)
    s.show(app); e.call(0x2c2782a8, app); run(100)
    assert blue_in_locate() == 0, "fourth tap did not leave follow"
    touch(220, 30); run(300)
    assert "Settings" in vtext() and "Music playing" in vtext(), vtext()
    snap("mapapp-settings.png")
    touch(100, 110); run(300)
    assert "30 seconds" in vtext(), vtext()
    touch(100, 260); run(300)
    assert "30 seconds" in vtext() and struct.unpack_from("<H", s.virtual["/user/mapcfg.bin"], 4)[0] == 30, vtext()
    touch(100, 230); run(300)
    assert "Full map" in vtext(), vtext()
    touch(100, 90); run(300)
    assert "Full map" in vtext() and struct.unpack_from("<H", s.virtual["/user/mapcfg.bin"], 12)[0] == 0, vtext()
    s.virtual.pop("/user/mapcfg.bin", None)
    close_app()
    print("HUD, follow cycle, GPS long press, and GPS pin arming passed", flush=True)

def check_run_ui():
    # The run UI proposal: dock with play, thick bar, lap tag, big percentage, alert and lap alert, taller controls.
    s.virtual["/user/map.bin"] = SAMPLE
    for k in ("/user/mappos.bin", "/user/mapgps.bin", "/user/mapview.bin", "/user/mapstep.bin"): s.virtual.pop(k, None)
    rec = lambda seq, pct: b"POS2" + struct.pack("<IiiHHI", seq, 100 * 16, 100 * 16, pct, 0, 700)
    s.virtual["/user/mappos.bin"] = rec(5, 30); open_app(); run(1200)               # with a GPS position: the old zoom column, no play button
    s.virtual["/user/mappos.bin"] = rec(6, 42); run(1500); snap("runui-0-gps.png")
    close_app(); s.virtual.pop("/user/mappos.bin", None)
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HH", 0, 1200)       # 120 km/h: a lap of the 1,200 m route in 36 s
    open_app(); run(1000); ui["menu"] = False
    snap("runui-1-idle.png")
    touch(209, 358); run(700)                                                       # the dock's play: starts the estimate and follows
    snap("runui-2-running.png")
    def strip_on():                                                                 # the alert strip is drawn into the picture: cyan edge rows at the left and right edge
        pix = mapfb(); cy = struct.pack("<H", 0x05df)
        return all(pix[(101 * W + x) * 2:(101 * W + x) * 2 + 2] == cy for x in (1, 2, 3, 250, 252))
    m0 = len(s.motor)
    for _ in range(120):
        run(250)
        if strip_on(): break
    else: raise AssertionError("no 25% alert")
    # Native text must be visible above the bitmap, and both parts must fit
    # the original alert strip. The 86 px slot may be a substitute in this rig.
    def number_bounds(text, x0, y0, x1, y1):
        for o in all_visible(app, []):
            if e.u32(o) != 0x2c388a94 or Rig.text(s, o) != text: continue
            a, b, c, d = struct.unpack("<iiii", e.read(o + 0x14, 16))
            if x0 <= a <= c < x1 and y0 <= b <= d < y1: return
        raise AssertionError(("native number missing/out of bounds", text, vtext()))
    number_bounds("25", 10, 103, 246, 209)
    number_bounds("%", 10, 103, 246, 209)
    snap("runui-3-alert.png")
    assert len(s.motor) == m0 + 1, s.motor                                         # one vibration at the alert
    run(3500); assert not strip_on()
    assert "%" not in vtext(), "alert unit remained visible"
    longpress(128, 50); run(300)
    number_bounds("1.2km", 65, 18, 191, 90)
    snap("runui-4-big.png")
    touch(128, 50); run(300)                                                        # a tap on the enlarged top button shrinks it
    for m in (1, 2):                                                                # the other two data modes (distance done, percentage), enlarged in place
        touch(128, 50); run(300); longpress(128, 50); run(300); snap("runui-4-big-mode%d.png" % m)
        touch(128, 50); run(300)
    touch(128, 50); run(300)                                                        # back to the first mode (the route length)
    n = 0
    for _ in range(400):                                                            # every further alert (50%, 75%, 100%, the lap) is one edge; the pictures are named by order
        run(250)
        if strip_on():
            n += 1; run(150); snap("runui-5-edge%d.png" % n); run(3600)
            if n >= 5: break
    assert n >= 4, n
    touch(209, 358); run(300); snap("runui-7-paused.png")                           # pause
    tap("gear"); run(300); snap("runui-8-view.png")
    touch(128, 82); run(300); snap("runui-9-track.png")
    # the settings record: alert every 50 %, 1 s long, vibrate and laps; one 36 s lap = 50% (1 vibration) + the lap (2 vibrations)
    close_app(); s.virtual.pop("/user/mapstep.bin", None)
    cfg = lambda pct, secs, flags: b"MCF1" + struct.pack("<HHHHHHHH", 0, 1200, 0, 75, 1, pct, secs, flags)
    s.virtual["/user/mapcfg.bin"] = cfg(50, 1, 3)
    open_app(); run(1000); ui["menu"] = False
    snap("runui-10-cfg-open.png"); touch(209, 358); run(700); snap("runui-10-cfg-run.png"); m1 = len(s.motor); on = 0; edges = []
    for i in range(170):                                                            # 42 s in 250 ms steps
        run(250); now_on = strip_on()
        if now_on and not on: edges.append(i)
        if on and not now_on: assert i - edges[-1] <= 8, "strip longer than 1 s"
        on = now_on
    snap("runui-11-lap2.png")                                                       # the lap tag leads the top box text on one line
    assert len(edges) == 2, edges                                                   # 50% and the lap, not 25% or 75%
    assert len(s.motor) - m1 == 3, s.motor[m1:]                                     # 1 + the lap's double vibration
    s.virtual["/user/mapcfg.bin"] = cfg(50, 1, 2); run(4000); m2 = len(s.motor)     # vibrate off: read within the 3 s poll
    for _ in range(160):
        run(250); assert not strip_on(), "alert strip appeared with alerts off"
    assert len(s.motor) == m2, "vibrated with alerts off"
    s.virtual["/user/mapcfg.bin"] = cfg(0, 3, 3); run(4000); e = 0                  # alerts off, laps on: a lap still shows
    for _ in range(200):
        run(250)
        if strip_on(): e += 1
    assert e, "no lap alert with laps on"
    print("Run UI captures done", flush=True)

def check_worker():
    # The resident alert worker (docs/map-app.md "Background alerts"): armed while the run goes on, it vibrates at the alerts while the
    # Map is closed, never wakes the screen or opens the app; a reopen takes its estimate back without re-announcing; Exit disarms it.
    import fw_emu
    from unicorn.arm_const import UC_ARM_REG_LR
    e.uc.mem_map(0x3c000000, 0x400000)                                               # the band's app heap is PSRAM: the worker refuses other memory
    s.heap = 0x3c000000; app_freed.clear()
    worker, delays, wakes = [], [], []
    def thread_new(em):
        assert not worker, "created a second alert worker"
        worker.append((em.arg(0), em.arg(1))); return 0x3c3ff000
    def thread_delay(em):                                                            # one loop iteration per call: osDelay returns to the caller's trap
        delays.append(em.arg(0)); em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1); return 0
    e.hook(0x2c2bde08, thread_new); e.hook(0x2c2be068, thread_delay)
    e.hook(0x2c0c4ff8, lambda em: wakes.append(em.arg(0)) or 0)
    def pump(ms, step=1000):                                                         # the app is closed: only the worker runs
        for _ in range(ms // step):
            s.tick += step; e.call(*worker[0], max_insns=20_000_000)
    s.virtual["/user/map.bin"] = SAMPLE
    for k in ("/user/mappos.bin", "/user/mapgps.bin", "/user/mapview.bin", "/user/mapstep.bin"): s.virtual.pop(k, None)
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<8H", 0, 1200, 0, 75, 1, 25, 1, 3)   # 120 km/h: a 36 s lap; every 25 %, 1 s
    open_app(); run(1000); ui["menu"] = False
    assert worker, "the alert worker did not start"
    touch(209, 358); run(700)                                                        # play
    m0 = len(s.motor); opens0 = len(s.opens); on0 = s.screen_on
    close_app()                                                                      # closed without Exit (as the Hub closes it on screen off or another app)
    pump(40000)                                                                      # 40 s: 25, 50, 75 % and the lap (two vibrations)
    got = s.motor[m0:]
    assert got == [4] * 5, ("worker vibrations while closed", got)
    assert delays[0] == 1000, ("active worker's first delay", delays[0])
    assert len(s.opens) == opens0 and s.screen_on == on0 and not wakes, ("the worker woke or opened", s.opens[opens0:], s.screen_on - on0, wakes)
    print("worker vibrated %d times while closed; delays asked %s" % (len(got), delays[:3]), flush=True)
    m1 = len(s.motor)
    open_app(); run(1500); ui["menu"] = False                                        # reopen: no re-announcement of what the worker announced
    assert len(s.motor) == m1, ("reopen re-announced", s.motor[m1:])
    snap("mapapp-worker-reopened.png")
    for _ in range(60):                                                              # the app goes on from the worker's estimate: the next step (25 % of lap 2)
        run(250)
        if len(s.motor) > m1: break
    assert len(s.motor) == m1 + 1, ("the app's next alert", s.motor[m1:])
    pump(4000); assert len(s.motor) == m1 + 1, "the worker alerted while the app runs"   # the app's tick is fresh: the worker stays quiet (run() moved it on)
    # The recovered lap survives pause/close, but Stop must clear it even with a resident worker.
    run(500); close_app(); assert step_state()["lap"] == 2, step_state()
    open_app(); run(1000); ui["menu"] = False
    touch(209, 358); run(300)  # pause
    longpress(209, 358); run(300)  # stop via the dock
    assert bytes(s.virtual["/user/mapstep.bin"])[:4] != b"MST2", "stop kept checkpoint"
    close_app(); open_app(); run(1000); ui["menu"] = False
    touch(209, 358); run(700)
    assert step_state()["lap"] == 1, ("resident restored stopped lap", step_state())
    for _ in range(150): run(250)  # complete another circuit
    close_app(); assert step_state()["lap"] == 2, step_state()
    # A successful slot selection also ends the run, even when both slots have identical route data.
    empty = bytes(464)
    entry = struct.pack("<III", zlib.crc32(SAMPLE), len(SAMPLE), zlib.crc32(empty))
    s.virtual["/user/mapslots.bin"] = b"MSL1" + entry + b"Home".ljust(24, b"\0") + entry + b"Park".ljust(24, b"\0") + bytes(72)
    s.virtual["/user/map2.bin"] = SAMPLE
    s.virtual["/user/maprefs.bin"] = s.virtual["/user/maprefs2.bin"] = empty
    open_app(); run(1000); ui["menu"] = False
    tap("gear"); longpress(*ZONES["N"]); run(300); pill("Park"); run(1000)
    assert bytes(s.virtual["/user/mapstep.bin"])[:4] != b"MST2", "map selection kept checkpoint"
    close_app(); open_app(); run(1000); ui["menu"] = False
    touch(209, 358); run(700)
    assert step_state()["lap"] == 1, ("map selection kept lap", step_state())
    run(500); tap("Exit"); run(300); close_app()                                      # Exit disarms
    m2 = len(s.motor); pump(60000)
    assert len(s.motor) == m2, ("vibrated after Exit", s.motor[m2:])
    open_app(); run(1500); assert len(s.motor) == m2 and len(worker) == 1; close_app()   # a later open reuses the one worker
    s.virtual.pop("/user/mapcfg.bin", None)
    for k in ("/user/mapslots.bin", "/user/mapactive.bin", "/user/map2.bin", "/user/maprefs.bin", "/user/maprefs2.bin", "/user/mapmulti.bin", "/user/mapstep.bin"): s.virtual.pop(k, None)
    # Restore a confirmed calculated route, ignoring phone progress from the saved map.
    crc = zlib.crc32(SAMPLE)
    s.virtual["/user/maproute.bin"] = struct.pack("<4sIIBBHI", b"RTE1", 9, crc, 1, 0, 5, 800) + struct.pack("<10h", 0,0,100,0,200,0,300,0,400,0)
    s.virtual["/user/maproutest.bin"] = b"RRS1" + bytes((9, 10, 0, 0))
    s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<8H", 0, 45, 0, 75, 1, 25, 3, 1)
    def overlay_fix(seq, x):
        s.virtual["/user/mappos.bin"] = b"POS3" + struct.pack("<IiiHHII", seq, x*16, 0, 0xffff, 5, 0xffffffff, crc)
    overlay_fix(100, 0); open_app(); run(1000); ui["menu"] = False
    assert struct.pack("<H", 0xf81f) in mapfb(), "restored route not drawn"
    overlay_fix(101, 0); run(1000); m0 = len(s.motor)
    overlay_fix(102, 100); run(1000)
    assert len(s.motor) == m0+1, "calculated route foreground alert missing"
    tap("Exit"); run(300); close_app()
    overlay_fix(103, 200); pump(4000)
    assert len(s.motor) == m0+2, "calculated route background alert missing"
    open_app(); run(1000); ui["menu"] = False
    assert struct.pack("<H", 0xf81f) in mapfb() and len(s.motor)==m0+2, "route lost or crossing repeated on reopen"
    overlay_fix(104, 300); run(1000)
    assert len(s.motor)==m0+3, "next crossing missing after reopen"
    tap("gear"); longpress(*ZONES["N"]); pill("Current map"); run(1000)
    assert bytes(s.virtual["/user/maproute.bin"]) == b"RTE0", "reload did not clear saved route"
    assert struct.pack("<H", 0xf81f) not in mapfb(), "reload retained calculated route"
    close_app(); open_app(); run(1000)
    assert struct.pack("<H", 0xf81f) not in mapfb(), "cleared route returned on reopen"
    close_app()
    for k in ("/user/maproute.bin", "/user/maproutest.bin", "/user/mappos.bin", "/user/mapcfg.bin"): s.virtual.pop(k, None)
    print("Map alert worker passed", flush=True)

if args.worker_only:
    check_worker()
    sys.exit(0)
if args.runui_only:
    check_run_ui()
    sys.exit(0)
if args.hud_only:
    check_hud_follow_pin()
    sys.exit(0)
if args.persist_only:
    check_persist()
    sys.exit(0)
if args.alerts_only:
    check_alert_switch()
    sys.exit(0)
if args.speed_only:
    check_high_speed()
    sys.exit(0)
if args.pace_only:
    check_pace_row()
    sys.exit(0)
# ---- open with the sample map: the first picture fits the route, north up ----
open_app()
st = state(); print(logtext(), flush=True)
assert "ok roads 22 route 13 len 1200 m, %d B" % len(SAMPLE) in logtext(), logtext()
assert (st["zoom"], st["angle"], st["x"], st["y"], st["made"]) == (64, 0, -50, -50, 1), st      # 700 m of route in 232 px: 64/256 px per m
# ---- clicks in the first 800 ms are ignored: the tap that opened the app releases on a button there ----
s.opens.clear()
tap("Z+"); tap("Exit")
assert not any(o[0] == 3 for o in s.opens), ("Exit left during the guard", s.opens)
st = state(); assert st["early"] == 2 and st["zoom"] == 64, st
run(1000)
assert s.screen_off_calls == [1] and s.screen_on > 10, (s.screen_off_calls, s.screen_on)
assert "200 m" in vtext(), vtext()
snap("mapapp-1-fit.png"); fb_fit = mapfb()
assert len(set(fb_fit[i:i + 2] for i in range(0, len(fb_fit), 2))) >= 4, "the map shows fewer than 4 colours"
assert struct.pack("<H", 0xfd20) in fb_fit, "no route colour on screen"
assert struct.pack("<H", 0x4dff) in fb_fit, "no waterway colour on screen"
assert all(s.fb[((IMG_Y + 302) * W + x) * 2:((IMG_Y + 302) * W + x) * 2 + 2] == b"\xff\xff" for x in range(186, 230)), "no scale bar (200 m = 50 px above the open dock; mapui.h MU_SCALE_Y_DOCK)"
assert "1.2km" in vtext(), vtext()          # the route length inside the ring
if args.preview_only:
    close_app()
    print("Map preview checks passed", flush=True)
    sys.exit(0)
# ---- buttons: each changes the view once; nothing is redrawn while idle ----
tap("Z+"); st = state(); assert (st["zoom"], st["made"]) == (91, 1), st     # the state is saved at the tap, before the redraw
run(300); fb = mapfb(); assert fb != fb_fit, "zoom did not change the picture"
snap("mapapp-2-zoom.png")
run(1000)
tap("Z-"); st = state(); assert (st["zoom"], st["made"]) == (64, 2), st     # one redraw for Z+, none in the idle second
run(300); assert mapfb() == fb_fit, "zoom back did not restore the picture"
tap("L"); st = state(); assert st["angle"] == 15, st
run(300); fb15 = mapfb(); assert fb15 != fb_fit
snap("mapapp-3-rotated.png")
tap("R"); tap("R"); st = state(); assert st["angle"] == 345, st
run(300)
tap("N"); st = state(); assert st["angle"] == 0, st
run(300); touch(150, 300); ui["menu"] = False; run(300); assert mapfb() == fb_fit
# ---- the menu stays open until a tap on the map; the ring's label hides meanwhile ----
assert "1.2km" in vtext(), vtext()
tap("gear"); run(300); fb_menu = mapfb(); assert fb_menu != fb_fit  # (the harness cannot tell a hidden label: checked in the screenshot)
snap("mapapp-3b-menu.png")
run(6100); assert mapfb() == fb_menu, "the menu closed by itself"
touch(35, 358); assert state()["angle"] == 15, "left control did not rotate"
touch(221, 358); assert state()["angle"] == 0, "right control did not rotate"
touch(128, 30); ui["menu"] = False; run(300)
assert "Controls" not in vtext(), "the whole header should close the menu"
assert mapfb() == fb_fit and "1.2km" in vtext(), "a tap on the map did not close the menu"
for _ in range(20): tap("Z+")
st = state(); assert st["zoom"] == 1024, st                                  # the highest level, then it stays
run(300); snap("mapapp-4b-max-zoom.png")
tap("Z-"); tap("Z-"); tap("Z-"); run(300); snap("mapapp-4c-zoom362.png")
for _ in range(20): tap("Z-")
st = state(); assert st["zoom"] == 32, st      # zoom-out stops at the level that fits the whole map (mf_zmin)
run(300); snap("mapapp-4-zoomed-out.png")
tap("Fit"); run(600); st = state(); assert (st["zoom"], st["angle"], st["x"], st["y"]) == (45, 0, 0, 0), st  # fit map
tap("Fit"); run(600); st = state(); assert (st["zoom"], st["angle"], st["x"], st["y"]) == (64, 0, -50, -50), st  # fit route
touch(150, 300); ui["menu"] = False; run(300); assert mapfb() == fb_fit
# ---- drag: the map follows the finger (60 px right = 240 m at 1/4 px per m, 10 px down = 40 m) ----
pic = picture()                                                              # the picture is the first child
assert not labels(pic) and not children(e, pic) and visible(pic), "the first child should be the picture"
assert not ui["menu"]                                                        # a drag there would otherwise be a tap on a menu icon
made0 = state()["made"]
s.point = (100, 140); e.call(A["event_send"], pic, 1, 0)
s.point = (130, 140); e.call(A["event_send"], pic, 2, 0)
s.point = (160, 150); e.call(A["event_send"], pic, 2, 0)
e.call(A["event_send"], pic, 8, 0)
st = state(); assert (st["x"], st["y"], st["drags"]) == (-290, -10, 2), st
run(300); fb_drag = mapfb(); assert fb_drag != fb_fit, "the drag did not move the picture"
snap("mapapp-5-dragged.png")
tap("Fit"); run(600); st = state(); assert st["made"] >= made0 + 1, st
run(300)
tap("Z+"); tap("R"); run(300); before = state(); assert before["angle"] == 345, before
# ---- Exit after the guard leaves through the Hub's back ----
s.opens.clear(); tap("Exit")
assert s.opens and s.opens[-1][0] == 3 and s.opens[-1][3] == 0x14, ("Exit should leave", s.opens)
st = state(); print(logtext(), flush=True)
assert st["drawn"] > 0 and st["made"] >= 8 and st["segs"] > 50, st
# ---- close: destroy restores the screen-off setting and frees every block ----
live = app_live["n"]
close_app()
assert s.screen_off_calls == [1, 0], s.screen_off_calls
print("app blocks live before close %d, after %d" % (live, app_live["n"]), flush=True)

# ---- the view was saved: reopening shows the same zoom, rotation and centre ----
assert len(s.virtual.get("/user/mapview.bin", b"")) == 20, "no saved view"
open_app(); run(500); after = state()
assert all(after[k] == before[k] for k in ("zoom", "angle", "x", "y")), (before, after)
snap("mapapp-5b-restored.png"); close_app()

# ---- An area without a route loads, fits its actual geometry and stays usable. ----
s.virtual["/user/map.bin"] = mapbin.encode(roads, [], 0, 523000000, 134000000, magic=b"MAP2", water=water)
s.virtual.pop("/user/mapview.bin", None)
s.virtual.pop("/user/mappos.bin", None)
s.virtual.pop("/user/mapgps.bin", None)
open_app(); run(1000); ui["menu"] = False
assert "ok roads 22 route 0 len 0 m" in logtext(), logtext()
assert (state()["x"], state()["y"]) == (0, 0), state()  # geometry box is -600..600, -480..480
assert "Map" in vtext() and "0 m" not in vtext(), vtext()
snap("mapapp-area.png")
area_frame = mapfb()
assert struct.pack("<H", 0x4dff) in area_frame, "area waterway was not rendered"
assert struct.pack("<H", 0xfd20) not in area_frame, "area unexpectedly rendered a route"
tap("Z+"); run(300); tap("Fit"); run(600)
assert (state()["x"], state()["y"]) == (0, 0), state()
close_app(); s.virtual.pop("/user/mapview.bin", None)

# ---- reopen with bad files: a message, the buttons do nothing, nothing crashes ----
CASES = [("missing", None, "No map: send one from the phone"),
         ("truncated", FIX["truncated.bin"], "Map file truncated: send it again"),
         ("header only", FIX["header_only.bin"], "Map file truncated: send it again"),
         ("bad magic", FIX["bad_magic.bin"], "Not a map file: send it again"),
         ("bad class", FIX["bad_class.bin"], "Map file corrupt: send it again"),
         ("roads overrun", FIX["roads_overrun.bin"], None),
         ("long segment", FIX["long_segment.bin"], "Map file corrupt: send it again"),
         ("trailing", FIX["trailing.bin"], "Map file corrupt: send it again"),
         ("empty", b"", "Map file truncated: send it again"),
         ("too big", FIX["too_big.bin"], "Map file too large")]
for k, (name, data, message) in enumerate(CASES):
    if data is None: s.virtual.pop("/user/map.bin", None)
    else: s.virtual["/user/map.bin"] = data
    open_app(); run(1000)
    texts = vtext()
    assert "No valid map\nHold compass to select" in texts, (name, texts)
    assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II", 0xffffffff, 0)
    s.opens.clear(); tap("Exit"); assert s.opens and s.opens[-1][0] == 3, (name, s.opens)
    if k in (0, 4): snap("mapapp-6-%s.png" % name.replace(" ", "-"))
    print("%-14s -> chooser remains available" % name, flush=True)
    close_app()
# ---- the largest file the builder may send: loads and draws ----
s.virtual["/user/map.bin"] = FIX["full.bin"]
s.virtual["/user/maprefs.bin"] = bytes(464)
s.virtual["/user/mapslots.bin"] = b"MSL1" + struct.pack("<III", zlib.crc32(FIX["full.bin"]), len(FIX["full.bin"]), zlib.crc32(bytes(464))) + b"Large map".ljust(24, b"\0") + bytes(108)
open_app(); run(500)
assert "ok roads" in logtext() and "%d B" % len(FIX["full.bin"]) in logtext(), logtext()
tap("Z-"); tap("Z-"); run(300); tap("L"); run(300)
snap("mapapp-7-full-file.png"); print(logtext(), flush=True)
close_app()
# A switch between two full-size slots never holds both maps: two would exceed the band's ~1.1 MiB heap ceiling,
# which resets the band instead of returning NULL (docs/band-hardware.md, "Heap ceiling").
big = FIX["full.bin"]; bigentry = struct.pack("<III", zlib.crc32(big), len(big), zlib.crc32(bytes(464)))
s.virtual["/user/map2.bin"] = big; s.virtual["/user/maprefs2.bin"] = bytes(464)
s.virtual["/user/mapslots.bin"] = b"MSL1" + bigentry + b"Large A".ljust(24, b"\0") + bigentry + b"Large B".ljust(24, b"\0") + bytes(72)
open_app(); run(1000); ui["menu"] = False
tap("gear"); s.point=ZONES["N"]; e.call(A["event_send"],picture(),1,0, max_insns=400_000_000); e.call(A["event_send"],picture(),5,0, max_insns=400_000_000); e.call(A["event_send"],picture(),8,0, max_insns=400_000_000)
assert "Large B" in vtext(), vtext()
before = app_live["bytes"]; app_live["peak"] = before
pill("Large B"); run(1000)
assert bytes(s.virtual["/user/mapactive.bin"]) == b"MAS1" + struct.pack("<II", 1, zlib.crc32(big))
print("slot switch: live %d KiB before, peak %d KiB during" % (before >> 10, app_live["peak"] >> 10), flush=True)
assert app_live["peak"] - before < len(big) // 4, ("a slot switch held two maps", before, app_live["peak"])
close_app()
s.virtual.pop("/user/map2.bin", None); s.virtual.pop("/user/maprefs2.bin", None)
s.virtual.pop("/user/mapslots.bin", None); s.virtual.pop("/user/maprefs.bin", None); s.virtual.pop("/user/mapmulti.bin", None); s.virtual.pop("/user/mapactive.bin", None)
# ---- live position (mappos.h): /user/mappos.bin read once a second; the first read is only a baseline; short reads are ignored ----
def fbfull():            # a whole new frame (the harness keeps stale pixels of areas LVGL did not redraw)
    s.show(app); e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000); return mapfb()
def pos_rec(seq, x, y, pct, rem):
    return b"POS2" + struct.pack("<IiiHHI", seq, x * 16, y * 16, pct, 0, rem)      # x, y given in metres, sent in sixteenths
if args.slots_only:
    check_slots(); sys.exit(0)
s.virtual["/user/map.bin"] = SAMPLE; open_app(); run(1000)
ring = children(e, app)[1]; DOTC = struct.pack("<H", 0x039f)
assert DOTC not in fbfull(), "dot visible before any fix"
s.virtual["/user/mappos.bin"] = pos_rec(5, 100, 100, 30, 800)       # left by an earlier session: baseline only
run(1200); assert DOTC not in fbfull(), "a file left from an earlier session was shown"
s.virtual["/user/mappos.bin"] = b""; run(1200); assert DOTC not in fbfull(), "an empty read was taken for a fix"
s.virtual["/user/mappos.bin"] = pos_rec(5, 100, 100, 30, 800)[:23]; run(1200); assert DOTC not in fbfull(), "a short read was taken for a fix"
s.virtual["/user/mappos.bin"] = pos_rec(6, 100, 100, 42, 3100); run(1200)
assert not any("km left" in t for t in vtext()), "the debug progress line is back"
assert DOTC in fbfull(), ("no dot", logtext())
assert "42%" not in " ".join(vtext()), vtext()
def ringtap():
    s.point = (128, 50); e.call(A["event_send"], picture(), 1, 0); e.call(A["event_send"], picture(), 8, 0); run(300)
ringtap(); assert any(t.endswith("km") or t.endswith(" m") for t in vtext()) and "42%" not in vtext(), ("distance done", vtext())
d1 = [t for t in vtext() if t.endswith("km") or t.endswith(" m")]
ringtap(); assert "42%" in vtext(), ("share done", vtext())
ringtap(); assert "42%" not in vtext(), ("back to the total", vtext())
snap("mapapp-1b-fix.png"); run(500); snap("mapapp-1c-fix.png")
made_fix = state()["made"]; assert "pos 1 seq" in logtext(), logtext()
def dotpos(fb):
    xs = ys = n = 0
    for i in range(0, len(fb), 2):
        if fb[i:i + 2] == DOTC: xs += (i // 2) % W; ys += (i // 2) // W; n += 1
    assert n, "no dot"
    return xs / n, ys / n
d0 = dotpos(fbfull())
s.virtual["/user/mappos.bin"] = pos_rec(7, 300, 220, 43, 3000); run(500); d1 = dotpos(fbfull()); run(1500); d2 = dotpos(fbfull())
assert d0[0] < d1[0] < d2[0] and d1[1] < d0[1] and d2[1] < d1[1], ("the dot did not glide between fixes", d0, d1, d2)      # right and up: partway at 0.5 s, there at 2 s       # same ring text only in tenths of km: the map is not redrawn
ringtap(); ringtap(); assert "43%" in vtext(), vtext(); ringtap()
# ---- follow: the locate button turns it on, the map then keeps the dot in the middle; a drag ends it ----
run(900); ui["menu"] = False
tap("Fit"); run(600); fit_state = state()  # map
tap("Fit"); run(600)  # route
tap("Fit"); run(600)  # follow
assert struct.pack("<H", 0x039f) in mapfb(), "follow button should turn blue"
touch(150, 300); ui["menu"] = False; run(300)
dc = dotpos(fbfull()); assert abs(dc[0] - 128) <= 2 and abs(dc[1] - 201) <= 2, ("the dot is not centred after follow", dc)
s.virtual["/user/mappos.bin"] = pos_rec(8, 160, 130, 0xFFFF, 0xFFFFFFFF); run(2500)
dc = dotpos(fbfull()); assert abs(dc[0] - 128) <= 2 and abs(dc[1] - 201) <= 2, ("the map did not follow the moved dot", dc)
snap("mapapp-1d-follow.png")
tap("Fit"); run(600); assert state()["zoom"] < 256, "fourth tap must return to fit map"
touch(150, 300); ui["menu"] = False; run(300)
s.point = (100, 140); e.call(A["event_send"], picture(), 1, 0); s.point = (140, 150); e.call(A["event_send"], picture(), 2, 0); s.point = (160, 150); e.call(A["event_send"], picture(), 2, 0); e.call(A["event_send"], picture(), 8, 0)
s.virtual["/user/mappos.bin"] = pos_rec(9, 160, 130, 0xFFFF, 0xFFFFFFFF); run(1500)
dc = dotpos(fbfull()); assert abs(dc[0] - 128) > 10 or abs(dc[1] - 201) > 10, ("a drag did not end follow", dc)
assert DOTC in fbfull() and "43%" not in vtext(), "ring text should be the total when the phone sends none"
s.virtual["/user/mappos.bin"] = b""; run(21000)
assert DOTC not in fbfull(), "the dot should hide after 20 s without a new fix"
del s.virtual["/user/mappos.bin"]; run(1200)
close_app()
# ---- turns are animated: eased, and the longer the turn the longer it takes; the heading stays when the route is fitted ----
s.virtual["/user/map.bin"] = SAMPLE; s.virtual.pop("/user/mapview.bin", None); open_app(); run(1000); ui["menu"] = False     # north up: following above saved a route-up view
tap("gear"); run(300); f0 = fbfull()
m0 = state()["made"]; tap("L"); assert state()["angle"] == 15, state()           # the saved view is the goal
run(600); m1 = state()["made"]; assert 2 <= m1 - m0 <= 5, ("a 15 degree turn is a few frames (235 ms)", m1 - m0)
f1 = fbfull(); run(300); assert fbfull() == f1 and f1 != f0, "a 15 degree turn should be over within 600 ms"
for _ in range(10): tap("L"); run(60)
run(1500); assert state()["angle"] == 165, state()
m2 = state()["made"]; tap("N"); assert state()["angle"] == 0, state()
run(2000); m3 = state()["made"]; assert 8 <= m3 - m2 <= 13, ("a 165 degree turn is about a second (985 ms) of frames", m3 - m2)
snap("mapapp-1e-north.png")
tap("L"); run(500); tap("Fit"); run(500)                                          # no fix: the route is fitted, the heading stays
assert state()["angle"] == 15, state()
# ---- the locate button with no position: the first tap fitted the map, the second asks "Enable GPS?" (a panel over the map); the map ignores touches meanwhile ----
n_children = len(children(e, app)); longpress(*ZONES["Fit"])
assert len(children(e, app)) == n_children + 1, "the second locate tap should open the Enable GPS? panel"
snap("mapapp-5-gps-popup.png")
def gps_rec(seq, state, reason): return b"GPS1" + struct.pack("<IBBH", seq, state, reason, 0)
s.linked = 1; s.notices = []
pill("Yes"); run(300)
assert "Restore the link" in vtext() and "through companion app" in vtext(), vtext()
assert "No notification" not in vtext(), vtext()
snap("mapapp-5a-gps-link-error.png")
run(4000); longpress(*ZONES["Fit"])
s.notices = [(77, 42, "dev.fit3.home", "Fit 3 Link", "")]
pill("Yes"); run(300)
assert "Requested GPS..." in vtext() and "Controls" in vtext(), ("GPS status must appear over Controls", vtext())
assert s.sent[-1] == (42, "GPS ON"), s.sent
assert "Requested GPS..." in vtext() and "Sent to the phone" not in vtext(), vtext()
assert "Enable GPS?" not in vtext(), vtext()
snap("mapapp-5b-gps-requested.png")
s.virtual["/user/mapgps.bin"] = gps_rec(1, 1, 0); run(1000)
assert "Acquiring GPS..." in vtext() and "Requested GPS..." not in vtext(), vtext()
snap("mapapp-5c-gps-acquiring.png")
s.virtual.pop("/user/mapgps.bin", None)
close_app()
# ---- screen timeout from /user/mapcfg.bin: held while touched, released after the timeout, a touch holds it again, 0 = always on, junk = unchanged ----
def cfg(sec, magic=b"MCF1"): return magic + struct.pack("<HH", sec, 0)
s.virtual["/user/map.bin"] = SAMPLE; s.virtual["/user/mapcfg.bin"] = cfg(5); s.screen_off_calls.clear(); open_app(); run(1500)
assert s.screen_off_calls == [1], s.screen_off_calls
on0 = s.screen_on; run(2500); assert s.screen_on > on0 and s.screen_off_calls == [1], "held within the timeout"
run(5000); assert s.screen_off_calls == [1, 0], ("released after the timeout", s.screen_off_calls)
on1 = s.screen_on; run(1500); assert s.screen_on == on1, "keep_screen_on must stop once released"
run(2000); touch(150, 150); run(300)
assert s.screen_off_calls == [1, 0, 1], ("a touch holds the screen again", s.screen_off_calls)
run(7000); assert s.screen_off_calls == [1, 0, 1, 0], s.screen_off_calls
s.virtual["/user/mapcfg.bin"] = cfg(3601); run(4000); assert s.screen_off_calls == [1, 0, 1, 0], "an out of range file must be ignored"
s.virtual["/user/mapcfg.bin"] = cfg(7, b"XXXX"); run(4000); assert s.screen_off_calls == [1, 0, 1, 0], "a foreign file must be ignored"
s.virtual["/user/mapcfg.bin"] = cfg(0); run(4000); assert s.screen_off_calls == [1, 0, 1, 0, 1], ("0 = always on", s.screen_off_calls)
close_app(); assert s.screen_off_calls[-1] == 0, s.screen_off_calls
del s.virtual["/user/mapcfg.bin"]
# ---- approximate fix: changing only accuracy redraws a true-scale blue halo;
# missing progress clears the former percentage. Status failures also override an old dot. ----
s.virtual["/user/map.bin"] = SAMPLE
s.virtual.pop("/user/mapview.bin", None)
open_app(); run(1000)
s.virtual["/user/mappos.bin"] = pos_rec(100, 160, 130, 43, 3000); run(500)
s.virtual["/user/mappos.bin"] = pos_rec(101, 160, 130, 43, 3000); run(1500)
plain = fbfull()
s.virtual["/user/mappos.bin"] = b"POS2" + struct.pack("<IiiHHI", 102, 160 * 16, 130 * 16, 43, 500, 3000)
run(1500); halo = fbfull()
assert sum(plain[i:i + 2] != halo[i:i + 2] for i in range(0, len(plain), 2)) > 1000, "accuracy-only update failed to draw halo"
s.virtual["/user/mappos.bin"] = b"POS2" + struct.pack("<IiiHHI", 103, 160 * 16, 130 * 16, 0xffff, 500, 0xffffffff)
run(1000)
assert "43%" not in vtext(), "approximate fix retained old precise route progress"
snap("mapapp-6-approximate.png")
s.virtual["/user/mapgps.bin"] = gps_rec(500, 2, 1); run(1000)
assert "GPS unavailable" in vtext(), ("failure hidden by old dot", vtext())
assert "Location permission\ndenied" in vtext(), vtext()
snap("mapapp-7-permission-failure.png")
card_frame = fbfull()
assert card_frame[(108 * W + 128) * 2:(108 * W + 128) * 2 + 2] == struct.pack("<H", 0x2124), "GPS card background is corrupted"
run(31000); assert "GPS unavailable" in vtext(), "one-off failure vanished"
touch(128, 160); run(1000)
assert "GPS unavailable" not in vtext(), "tapping the status card did not dismiss it"
s.virtual["/user/mapgps.bin"] = gps_rec(501, 2, 1); run(1000)
assert "GPS unavailable" not in vtext(), "an identical heartbeat revived a dismissed status"
s.virtual["/user/mapgps.bin"] = gps_rec(502, 2, 6); run(1000)
assert "Open phone app\nto start GPS" in vtext(), vtext()
snap("mapapp-8-start-required.png")
touch(200, 300); run(1000)
assert "GPS unavailable" not in vtext(), "tapping the map did not dismiss the status"
s.virtual["/user/mapgps.bin"] = gps_rec(503, 2, 1); run(1000)
assert "GPS unavailable" in vtext(), "a new failure did not restore the status"
s.virtual["/user/mappos.bin"] = pos_rec(104, 160, 130, 0xffff, 0xffffffff); run(1000)
assert "GPS unavailable" not in vtext(), "new fix failed to clear old failure"
close_app(); open_app(); run(1000)
assert "GPS unavailable" not in vtext(), "new MAP session showed old failure"
close_app()
# ---- Offline route tracking: row, correction, play/pause, stop and GPS takeover. ----
s.virtual["/user/map.bin"] = SAMPLE
s.virtual.pop("/user/mappos.bin", None); s.virtual.pop("/user/mapgps.bin", None); s.virtual.pop("/user/mapview.bin", None)
s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HH", 0, 120)  # 12 km/h
open_app(); run(1000); ui["menu"] = False
tap("gear"); touch(128, 82); run(300)
for _ in range(3): touch(221, 358)    # advance 1.5% with no GPS
run(1500); offline_frame = fbfull()
assert struct.pack("<H", 0x07e0) in offline_frame, "offline position should be green"
snap("mapapp-offline-controls.png")
touch(150, 300); ui["menu"] = False; run(300)
ringtap(); ringtap(); assert "1%" in vtext(), ("three corrections should advance 1.5%", vtext())
tap("gear"); touch(128, 82); touch(35, 358); touch(35, 358); run(500)  # return to 0.5%
touch(150, 300); ui["menu"] = False; run(300)
assert "0%" in vtext(), ("two reverse corrections should leave 0.5%", vtext())
tap("gear"); touch(128, 82); touch(97, 358); run(5000); touch(97, 358); run(500)  # play then pause
snap("mapapp-offline-paused.png")
touch(150, 300); ui["menu"] = False; run(300)
assert "1%" in vtext() or "2%" in vtext(), ("elapsed time should advance estimated progress", vtext())
tap("gear"); touch(128, 82); touch(159, 358); run(500)  # stop clears the estimate
touch(150, 300); ui["menu"] = False; run(300)
assert "1.2km" in vtext(), ("stop must clear estimated progress", vtext())
assert struct.pack("<H", 0x07e0) not in fbfull(), "stop must remove the green estimate"
tap("Fit"); run(500); longpress(*ZONES["Fit"])
assert "Enable GPS?" in vtext(), "center must offer GPS again after stopping estimate"
pill("No"); run(500)
touch(150, 300); ui["menu"] = False; run(300)  # expose the progress label after dismissing the GPS popup
s.virtual["/user/mappos.bin"] = pos_rec(200, 160, 130, 43, 700); run(500)
s.virtual["/user/mappos.bin"] = pos_rec(201, 160, 130, 43, 700); run(1500)
assert "43%" in vtext() and DOTC in fbfull(), "a new GPS fix must replace the offline estimate"
close_app(); s.virtual.pop("/user/mapcfg.bin", None); s.virtual.pop("/user/mappos.bin", None)
check_high_speed()
check_persist()
# ---- Synthetic step counter: play, close, reopen, pause and GPS takeover. ----
e.uc.mem_map(0x3ce00000, 0x100000); e._pages.add(0x3ce00000)
e.w32(0x200f7bc0, 0x3ce7d1ec); e.w32(0x3ce7d1f0, 1000)
s.virtual["/user/mapcfg.bin"] = b"MCF1" + struct.pack("<HHHH", 0, 45, 1, 75)
s.virtual.pop("/user/mapstep.bin", None)
open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(128, 82); touch(97, 358); run(300)
assert (step_state()["playing"], step_state()["valid"], step_state()["last"]) == (1, 1, 1000), step_state()
e.w32(0x3ce7d1f0, 1010); run(300); close_app()
assert step_state()["dist"] == 120 and step_state()["last"] == 1010, step_state()
e.w32(0x3ce7d1f0, 1030); open_app(); run(1000); close_app()
assert step_state()["dist"] == 360 and step_state()["last"] == 1030, step_state()
open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(128, 82); touch(97, 358); run(300); close_app()
assert step_state()["playing"] == 0, step_state()
e.w32(0x3ce7d1f0, 1050); open_app(); run(1000); ui["menu"] = False; tap("gear"); touch(128, 82); touch(97, 358); run(300)
e.w32(0x3ce7d1f0, 1055); run(300); close_app()
assert step_state()["dist"] == 420 and step_state()["last"] == 1055, step_state()
open_app(); run(1000); s.virtual["/user/mappos.bin"] = pos_rec(300, 160, 130, 43, 700); run(500)
s.virtual["/user/mappos.bin"] = pos_rec(301, 160, 130, 43, 700); run(1000)
assert s.virtual["/user/mapstep.bin"][:4] != b"MST2", "GPS takeover retained a step checkpoint"
close_app(); s.virtual.pop("/user/mapcfg.bin", None); s.virtual.pop("/user/mappos.bin", None)
# ---- Reference pins: file labels reach the real LVGL objects, and the pin
# geometry is independent of zoom. Two vertically separated pins avoid label
# collisions and stay clear of the map's controls. ----
def refs_file():
    entries = [(-50, 0, b"North"), (-50, -100, b"South")]
    records = b"".join(struct.pack("<ii", x, y) + name.ljust(20, b"\0") for x, y, name in entries)
    return b"REF1" + struct.pack("<iiI", 523000000, 134000000, len(entries)) + records.ljust(16 * 28, b"\0")
def red_near(fb, cx, cy):
    red = struct.pack("<H", 0xf800)
    return sum(fb[(y * W + x) * 2:(y * W + x) * 2 + 2] == red
               for y in range(cy - 30, cy + 8) for x in range(cx - 16, cx + 17))
s.virtual["/user/map.bin"] = SAMPLE
s.virtual["/user/maprefs.bin"] = refs_file()
s.virtual.pop("/user/mapview.bin", None)
open_app(); run(1000); ui["menu"] = False
for _ in range(4): tap("Z+")  # fit 64 -> 91 -> 128 -> 181 -> 256
run(300); assert state()["zoom"] == 256, state()
assert "North" not in vtext() and "South" not in vtext(), vtext()
frame256 = fbfull()
counts256 = [red_near(frame256, 128, y) for y in (151, 251)]
assert all(n > 10 for n in counts256), ("missing red pins at 256", counts256)
tap("Z+"); run(300); assert state()["zoom"] == 362, state()
assert "North" in vtext() and "South" in vtext(), ("pin names at 362", vtext())
frame362 = fbfull()
counts362 = [red_near(frame362, 128, y) for y in (130, 272)]
assert counts362 == counts256, ("pin size changed with zoom", counts256, counts362)
snap("mapapp-reference-pins.png")
tap("Z-"); run(300)
assert "North" not in vtext() and "South" not in vtext(), ("pin names persisted below 362", vtext())
close_app(); s.virtual.pop("/user/maprefs.bin", None); s.virtual.pop("/user/mapview.bin", None)
check_slots()
# ---- MAP autoarms only a compatible GPS-pin patch, without touching a stock flag.
# Inject just the signature while opening MAP (no face update is run), then restore flash.
ARM_ADDR, ARM_MAGIC = 0x200f6be4, 0xf17a5eed
e.w32(ARM_ADDR, 0); open_app(); assert e.u32(ARM_ADDR) == 0, "stock firmware was armed"; close_app()
signature = {0x2c1da7b4: 0xf1d40000, 0x2c1da7b8: 0x0000bbfb,
             0x2c3aefb0: 0x681b4b85, 0x2c3aefb4: 0x42934a85,
             0x2c3af1c8: ARM_ADDR, 0x2c3af1cc: ARM_MAGIC, 0x2c3af900: 0,
             0x2c08005c: 0x2c3a03a4, 0x2c080060: 0x200e7688, 0x2c080064: 0x200fe2dc}
saved_flash = {addr: e.u32(addr) for addr in signature}
try:
    for addr, value in signature.items(): e.w32(addr, value)
    open_app(); assert e.u32(ARM_ADDR) == ARM_MAGIC, "opening MAP did not arm compatible pin patch"
finally:
    for addr, value in saved_flash.items(): e.w32(addr, value)
close_app()
print("Map app capture passed in %.0f s of host time" % (time.time() - t0), flush=True)
