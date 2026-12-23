#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and drive the Photo app (watch/photo_app.c) from its Hub.

Checks: with no /user/photo.bin it says so; the picture button opens "Load cached" and "Load latest"; "Load latest" and "Shoot" with no phone link, then with no companion notice, show why nothing went out;
with the notice it replies "PHOTO" to it; a status with a new sequence and code OK loads photo.bin (written as android PhotoFrame.kt writes
it) and the screen is exactly the expected view; a tap hides the controls, a drag does not; "+"/"-" zoom 1x/2x/4x and a drag pans,
clamped (small and large-box pictures, pixel-exact against photofile.h's view arithmetic redone here); the timer cycles Off/3/5/10;
Opening Photo sends the stock PROTO_CAM launch when linked, subscribes topic 6, and on the phone's "ready" (fed through the firmware's own decoder
0x2c119f64) says so; Shoot counts down, sends the stock shutter [02] and replies "PHOTO NEW"; cancel, timer off, NOT_NEW, camera closed, launch refused,
phone locked and no answer each show their message; close sends [06] and unsubscribes; error codes, no answer in 90 s and a photo of
another sequence; everything allocated is freed; reopening shows nothing until "Load cached" shows the last photo. Peak app heap with a large picture is printed. Run with CAPTURE_SCRIPT=watch/capture_photo.py
scripts/capture-watch. Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import argparse
import hashlib
import io
from pathlib import Path
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parent.parent
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
STOCK_HASH = "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--stock", type=Path, default=ROOT / ".research/fit3-flasher/firmware/stock-aza3.bin")
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
parser.add_argument("--out", type=Path, default=ROOT / "build/screenshots")
parser.add_argument("--appdata-present", action="store_true", help="start with the app data folder already on the band: no open may call mkdir_p")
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
from screenshot import children, W, H
from emu_harness import Harness
from types import SimpleNamespace
from probe_lvgl import A
from rig import Rig
from PIL import Image

run_cmd = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
for only in ("home_controls", "photo_app"): run_cmd("python3", ROOT / "watch/build.py", "--toolkit", toolkit, "--only", only)   # just the two apps this script opens
package = private / "hub-emulator-only.bin"
run_cmd("python3", "-I", toolkit / "src/build_firmware.py", stock, package, "--hub", "counter,dice", "--no-bluetooth-patches")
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

# Construct a real JPEG envelope with an RGB444 lookup into a 256-colour palette.
def make_photo(seq, w=256, h=341, pad_to=0):
    src = Image.new("RGB", (400, 300))
    px = src.load()
    for y in range(300):
        for x in range(400): px[x, y] = (x * 255 // 399, y * 255 // 299, 128 if (x // 50 + y // 50) % 2 else 40)
    turned = src.rotate(-90, expand=True).resize((w, h), Image.BILINEAR)
    out = io.BytesIO(); turned.save(out, format="JPEG", quality=75)
    jpeg = out.getvalue()
    if pad_to:
        assert len(jpeg) <= pad_to
        jpeg += bytes(pad_to - len(jpeg))
    pal = [(((i >> 5) * 31 // 7) << 11) | ((((i >> 2) & 7) * 63 // 7) << 5) | ((i & 3) * 31 // 3) for i in range(256)]
    lut = bytes((((i >> 9) & 7) << 5) | (((i >> 5) & 7) << 2) | ((i >> 2) & 3) for i in range(4096))
    body = struct.pack("<256H", *pal) + lut + jpeg
    head = b"PHJ1" + bytes([seq, 1]) + struct.pack("<HHHII", w, h, 0, len(jpeg), zlib.crc32(body))
    return head + body, pal
def status(seq, code, slot=0, count=0): return b"PST1" + bytes([seq, code, slot, count])

# ---- the view, as watch/photofile.h computes it (pf_view_*, pf_draw_view): the expected screens ----
class Pic:
    def __init__(self, w, h, idx, pal): self.w, self.h, self.idx, self.pal = w, h, idx, pal
    def px(self, x, y): return self.pal[self.idx[y * self.w + x]]
def clamp(o, zl, fl):
    if zl <= fl: return -((fl - zl) // 2)
    return max(0, min(o, zl - fl))
class View:
    def __init__(self, pic):
        self.p = pic; self.z = 1; self.s = 2 if pic.w > 256 or pic.h > 402 else 1; self.ox = self.oy = 0; self.clamp()
    def zw(self): return self.p.w * self.z // self.s
    def zh(self): return self.p.h * self.z // self.s
    def clamp(self): self.ox = clamp(self.ox, self.zw(), W); self.oy = clamp(self.oy, self.zh(), H)
    def zoom(self, nz):
        cx, cy = max(0, self.ox + W // 2), max(0, self.oy + H // 2)
        self.ox = cx * nz // self.z - W // 2; self.oy = cy * nz // self.z - H // 2; self.z = nz; self.clamp()
    def pan(self, dx, dy): self.ox -= dx; self.oy -= dy; self.clamp()
    def frame(self):
        p = self.p; zw, zh = self.zw(), self.zh(); k = self.z // self.s if self.z >= self.s else 0
        sh = {4: 2, 2: 1}.get(k, 0); out = [0] * (W * H)
        for y in range(H):
            zy = self.oy + y
            if not 0 <= zy < zh: continue
            for x in range(W):
                zx = self.ox + x
                if not 0 <= zx < zw: continue
                if k: out[y * W + x] = p.px(zx >> sh, zy >> sh); continue
                sx, sy = 2 * zx, 2 * zy; sx1 = sx + 1 if sx + 1 < p.w else sx; sy1 = sy + 1 if sy + 1 < p.h else sy
                c = [p.px(sx, sy), p.px(sx1, sy), p.px(sx, sy1), p.px(sx1, sy1)]
                r = (sum(v >> 11 for v in c) + 2) >> 2; g = (sum((v >> 5) & 63 for v in c) + 2) >> 2; b = (sum(v & 31 for v in c) + 2) >> 2
                out[y * W + x] = (r << 11) | (g << 5) | b
        return out


class Capture(Harness):
    def __init__(self):
        super().__init__(SimpleNamespace(main=main, fonts=fonts, font_sizes=font_sizes), {})
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/photo_app.f3x").read_bytes()}
        self.fd = {}; self.nextfile = 100; self.opens = []; self.wopens = []; self.screen_on = 0
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, lambda em: self.fd.pop(em.arg(0), None) and 0 or 0)
        self.e.hook(0x2c142ee0, lambda em: 0xffffffff)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        self.e.hook(0x2c224f2c, lambda em: setattr(self, "screen_on", self.screen_on + 1) or 0)
        self.linked = 0; self.notices = []; self.sent = []
        self.e.hook(0x2c0e6ef4, lambda em: self.linked)
        self.e.hook(0x2c0ed1f8, self.fetch_notice)
        self.e.hook(0x2c0eb840, self.list_notice)
        self.e.hook(0x2c112f58, lambda em: self.sent.append((em.arg(0), self.e.cstr(em.arg(1), 120)[:em.arg(2)])) or 1)
        # the phone camera (camremote.h): PROTO_CAM payloads the band queues, data-topic subscriptions and publications
        self.cam = []; self.subs = []; self.subcalls = []; self.published = []; self.point = (128, 200)
        self.e.hook(0x2c10cbcc, lambda em: self.cam.append(bytes(self.e.read(em.arg(1), em.arg(2)))) or 0 if em.arg(0) == 0x17 else 0)
        self.e.hook(0x2c0cb698, self.subscribe)
        self.e.hook(0x2c0cb72c, self.unsubscribe)
        self.e.hook(0x2c0cb860, lambda em: self.published.append((em.arg(0), bytes(self.e.read(em.arg(1), em.arg(2))))) or 0)
        self.buzz = []; self.e.hook(0x2c142584, lambda em: self.buzz.append((em.arg(0), em.arg(1))) or 0)   # the stock shutter's vibration
        self.e.hook(0x2c279310, lambda em: self.e.write(em.arg(1), struct.pack("<ii", *self.point)) or 0)   # lv_indev_get_point: the finger
    def subscribe(self, em):
        self.subcalls.append(("sub", em.arg(0), em.arg(1)))
        if (em.arg(0), em.arg(1)) not in self.subs: self.subs.append((em.arg(0), em.arg(1)))
        return 0
    def unsubscribe(self, em):
        self.subcalls.append(("unsub", em.arg(0), em.arg(1)))
        if (em.arg(0), em.arg(1)) in self.subs: self.subs.remove((em.arg(0), em.arg(1)))
        return 0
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
        if mode != "r": self.wopens.append(path); return 0xfffffffe
        data = self.virtual.get(path)
        if data is None: return 0xfffffffe
        self.nextfile += 1; self.fd[self.nextfile] = [data, 0]
        return self.nextfile
    def file_read(self, em):
        data, offset = self.fd[em.arg(0)]
        chunk = data[offset:offset + min(em.arg(2), 4096)]      # at most 4 KB per call: the app must loop until the end
        self.e.write(em.arg(1), chunk); self.fd[em.arg(0)][1] += len(chunk)
        return len(chunk)

s = Capture(); e = s.e; loaded = s.boot_fonts()
app_size, app_freed, app_live = {}, {}, {"bytes": 0, "peak": 0}
def app_alloc(em):
    n = (em.arg(0) + 15) & ~15 or 16
    p = app_freed[n].pop() if app_freed.get(n) else None
    if p is None: p = s.heap; s.heap += n
    e.write(p, bytes([0xa5]) * n); app_size[p] = n
    app_live["bytes"] += n; app_live["peak"] = max(app_live["peak"], app_live["bytes"])
    return p
def app_free(em):
    p = em.arg(0); n = app_size.pop(p, None)
    if n is not None: app_freed.setdefault(n, []).append(p); app_live["bytes"] -= n
    return 0
e.hook(0x2c0eb00c, app_alloc); e.hook(0x2c0eb018, app_free)
def decoded_pic(w, h, palette):
    size = (528 + w * h + 15) & ~15
    matches = [p for p, n in app_size.items() if n == size]
    assert len(matches) == 1, (size, matches)
    return Pic(w, h, bytes(e.read(matches[0] + 528, w * h)), palette)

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
assert ["Photo"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Photo"])]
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
    e.call(0x2c27b164, app, max_insns=400_000_000)
def all_visible(o, out):
    for c in children(e, o):
        if not Rig.hidden(s, c): out.append(c); all_visible(c, out)
    return out
def vtext():
    return [Rig.text(s, o) for o in all_visible(app, []) if e.u32(o) == 0x2c388a94]
def run(ms, step=100):
    for _ in range(ms // step):
        s.tick += step; e.call(0x2c28a46c, max_insns=4_000_000_000)
BTN = {"Timer": 5, "Get photo": 7, "Shoot": 9}             # the icon buttons, by creation order (children of the app root; 0 is the anchor)
def btn_of(t): return children(e, app)[BTN["Timer" if t.startswith("Timer ") and t != "Timer cancelled" else t]]
def press(text):
    if text in BTN or (text.startswith("Timer ") and text != "Timer cancelled"):
        e.call(A["event_send"], btn_of(text), 7, 0, max_insns=400_000_000); return
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert 1 <= len(hits) <= 2, (text, vtext())              # a button is its touch box, then its drawn box inside (same text): the first is the one with the handler
    e.call(A["event_send"], hits[0], 7, 0, max_insns=400_000_000)
def latest():                                              # the picture button opens the two load buttons; "Load latest" requests the newest picture
    press("Get photo"); press("Load latest")
def picture(): return children(e, app)[1]                 # child 0 is the anchor the topic callback finds the app by
def snap(name):
    s.show(app); e.call(0x2c2782a8, app)
    s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1); print("Captured", name, flush=True)
def screen565(): return [s.fb[2 * i] | s.fb[2 * i + 1] << 8 for i in range(W * H)]

def tap(x=128, y=200):
    s.point = (x, y); e.call(A["event_send"], picture(), 1, 0, max_insns=400_000_000); e.call(A["event_send"], picture(), 8, 0, max_insns=400_000_000)
def drag(dx, dy, steps=4):
    x, y = 128, 200; s.point = (x, y); e.call(A["event_send"], picture(), 1, 0, max_insns=400_000_000)
    for i in range(1, steps + 1):
        s.point = (x + dx * i // steps, y + dy * i // steps); e.call(A["event_send"], picture(), 2, 0, max_insns=400_000_000)
    e.call(A["event_send"], picture(), 8, 0, max_insns=400_000_000)
def bubble(): return bool(e.u32(picture() + 0x24) & (1 << 15))
def same(view, what):
    shown = has("Shoot")
    if shown: tap()                                        # the controls hide for the comparison
    s.show(app); e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
    bad = sum(1 for a, b in zip(screen565(), view.frame()) if a != b)
    check(bad == 0, "%s: the screen is exactly the expected view (z %d, ox %d, oy %d; %d pixels differ)" % (what, view.z, view.ox, view.oy, bad))
    if shown: tap()
CAM_BUF = 0x20200000 - 0x100
def phone(*payload):
    """the phone sends a PROTO_CAM payload: the firmware's own decoder (0x2c119f64) publishes on topic 6, then the loop delivers it"""
    s.published.clear()
    e.write(CAM_BUF, bytes(payload)); e.call(0x2c119f64, 0x17, CAM_BUF, max_insns=40_000_000)
    for topic, data in s.published:
        e.write(CAM_BUF + 0x40, data)
        for t, cb in list(s.subs):
            if t == topic: e.call(cb & ~1, CAM_BUF + 0x40, max_insns=400_000_000)
    return [d for t, d in s.published]
def reqs(): return [m for m in s.sent if m[1] not in ("PHOTO OPEN", "PHOTO CLOSE")]       # the picture requests; PHOTO OPEN, its beats and PHOTO CLOSE are the warm link's
def has(t):
    if t in BTN or (t.startswith("Timer ") and t != "Timer cancelled"):
        o = btn_of(t)
        return not Rig.hidden(s, o) and (t in BTN or labels(o) == [t[6:].replace("off", "Off")])
    return any(x == t for x in vtext())
def holds(sub): return any(sub in x for x in vtext())

# 1. no photo yet
base = app_live["bytes"]                                    # the Hub's own block (the loaded app image) before the app opens
# App data folder: missing on the first open unless --appdata-present; the app creates it with exactly one mkdir_p, and no later open calls it again.
APPDATA = "/user/appdata/photo"
if args.appdata_present: s.dirs.add(APPDATA)
else: s.absent_dirs.add(APPDATA)
mk_before = len(s.mkdirs)   # the launcher boot already ensured /user/hub
open_app(); run(1000)
check(s.mkdirs[mk_before:] == ([] if args.appdata_present else [APPDATA]), "app data folder %s: %r" % ("present, no mkdir_p" if args.appdata_present else "missing, one mkdir_p", s.mkdirs[mk_before:]))
snap("photo-empty.png")
check(has("Phone disconnected") and not s.cam and not s.subs, "opening disconnected sends no launch (%r)" % s.cam)
check(holds("No photo yet") and all(has(t) for t in ("Get photo", "Shoot", "-", "+", "Timer 3 s")),
      "no file: 'No photo yet', Get photo, Shoot between - and +, Timer 3 s (%r)" % vtext())
press("+"); check(holds("No photo yet"), "zoom with no picture does nothing")
press("Get photo"); check(has("Load cached") and has("Load latest"), "the picture button opens 'Load cached' and 'Load latest' (%r)" % vtext())
press("Load cached"); check(has("No cached photo") and not has("Load cached"), "no photo file: 'No cached photo', the buttons closed (%r)" % vtext())
press("Get photo"); press("Get photo"); check(not has("Load latest"), "the picture button again closes them")
# 2. no phone link, then no notice
latest(); check(has("Phone disconnected") and not reqs(), "no link: nothing sent (%r)" % vtext())
press("Shoot"); check(has("Phone disconnected") and not s.cam and not s.subs, "no link: Shoot sends nothing to the camera (%r)" % s.cam)
s.linked = 1; latest(); check(has("Restore the link") and not reqs(), "no notice: nothing sent (%r)" % vtext())
# 3. a request, then the answer (a small-box picture, as before)
s.notices = [(7, 500, "dev.fit3.home", "Fit 3 Link", "")]
latest()
check(reqs() == [(500, "PHOTO")], "the reply 'PHOTO' goes to the companion notice (%r)" % s.sent)
check(has("Requesting photo..."), "waiting message (%r)" % vtext())
run(2000)
check(s.screen_on > 0, "the screen is kept on while waiting")
data, small_pal = make_photo(1)
s.virtual["/user/appdata/photo/photo0.bin"] = data; s.virtual["/user/appdata/photo/photost.bin"] = status(1, 0, 0, 1)
run(1500)
check(not holds("Requesting") and not holds("No photo yet"), "answer OK: message and placeholder gone (%r)" % vtext())
tap()
check(not has("Get photo") and not has("Shoot"), "a tap on the picture hides the controls (%r)" % vtext())
snap("photo-shown.png")
small = decoded_pic(256, 341, small_pal)
v = View(small); same(v, "small picture at 1x (centred, black around it)")
check(bubble(), "at 1x the picture passes swipes on (right swipe leaves the app)")
tap(); check(has("Get photo") and has("Shoot"), "a second tap shows them again")
snap("photo-controls.png")  # current visible controls for the companion preview

# ---- touch areas and button positions (photo_app.c HIT_* macros are the one source; docs/photo-app.md "Layout and touch areas") ----
import re
src_c = (ROOT / "watch/photo_app.c").read_text()
consts = {"SCREEN_H": H, "SCREEN_W": W}
for m in re.finditer(r"#define (NAV_Y|HIT_BOT_Y0|HIT_SHOOT_X0|HIT_SHOOT_X1) +(\d+)", src_c): consts[m.group(1)] = int(m.group(2))
def hit_rect(name):
    m = re.search(r"#define %s +([^/\n]+?) *(?:/\*|$)" % name, src_c, re.M)
    return tuple(int(consts.get(v.strip()) if v.strip() in consts else v.strip()) for v in m.group(1).split(","))
ORDER = ["tmr", "res", "btn", "zout", "shoot", "zin", "prev", "next", "scrim", "cache", "new", "title"]   # creation order of the hit boxes (children 5..16 of the app root; the title is only text)
HITS = {"tmr": "HIT_TMR", "res": "HIT_RES", "btn": "HIT_BTN", "zout": "HIT_ZOUT", "zin": "HIT_ZIN", "prev": "HIT_PREV", "next": "HIT_NEXT", "cache": "HIT_CACHE", "new": "HIT_NEW"}
want = {k: hit_rect(v) for k, v in HITS.items()}
want["shoot"] = (consts["HIT_SHOOT_X0"], consts["HIT_BOT_Y0"], consts["HIT_SHOOT_X1"], H)
objs = dict(zip(ORDER, children(e, app)[5:17]))
def rect_off():                                                      # where lv_obj_t keeps its coords: find the tmr box (0, 0, 86, 61) as four int32
    raw = bytes(e.read(objs["tmr"], 0x40))
    for off in range(0, 0x38, 2):
        if struct.unpack_from("<4i", raw, off) == (0, 0, 86, 61): return off
    raise AssertionError("coords not found: %s" % raw.hex())
ROFF = rect_off()
def rect(o):
    x1, y1, x2, y2 = struct.unpack("<4i", bytes(e.read(o + ROFF, 16))); return (x1, y1, x2 + 1, y2 + 1)
for k in HITS:
    check(rect(objs[k]) == want[k], "touch area of %s is %r (%r)" % (k, want[k], rect(objs[k])))
vis = {k: children(e, objs[k])[0] for k in ("tmr", "res", "btn", "zout", "zin", "prev", "next", "cache", "new", "shoot")}
want_vis = {"tmr": (8, 8, 84, 52), "res": (90, 8, 166, 52), "btn": (172, 8, 248, 52), "zout": (24, 340, 72, 388), "shoot": (96, 332, 160, 396), "zin": (184, 340, 232, 388),
            "prev": (8, consts["NAV_Y"], 84, consts["NAV_Y"] + 44), "next": (172, consts["NAV_Y"], 248, consts["NAV_Y"] + 44), "cache": (16, 99, 240, 195), "new": (16, 207, 240, 303)}
for k, r in want_vis.items(): check(rect(vis[k]) == r, "drawn button %s is at %r (%r)" % (k, r, rect(vis[k])))
check(want["prev"][3] - want_vis["prev"][3] == 22 and want["next"][3] - want_vis["next"][3] == 22, "the picture-stepping touch areas reach 50% of the button height (22 px) below it")
for k in ("tmr", "res", "btn", "prev", "next", "zout", "zin", "shoot"):
    hr, vr = want[k], want_vis[k]
    check(hr[0] <= vr[0] and hr[1] <= vr[1] and hr[2] >= vr[2] and hr[3] >= vr[3], "touch area of %s contains its drawn button" % k)
check(all(want[k][0] == 0 for k in ("tmr", "prev", "zout")) and all(want[k][2] == W for k in ("btn", "next", "zin", "cache", "new")) and want["zout"][3] == H,
      "the outer buttons' touch areas reach the screen edges")
def touched(x, y, menu=False):                                       # what a finger at (x, y) reaches: the newest visible hit box containing it, else the picture
    for k in reversed(ORDER):
        o = objs[k]
        if k == "title": continue
        if k in ("scrim", "cache", "new") and not menu: continue
        if k == "next" and menu: continue
        if Rig.hidden(s, o): continue
        r = rect(o) if k != "scrim" else (0, 0, W, H)
        if r[0] <= x < r[2] and r[1] <= y < r[3]: return k
    return "picture"
for (x, y), k in {(0, 0): "tmr", (86, 61): "tmr", (87, 30): "res", (168, 61): "res", (169, 5): "btn", (255, 61): "btn", (0, 62): "prev", (86, 137): "prev", (87, 100): "picture",
                  (3, 138): "picture", (169, 62): "next", (255, 137): "next", (200, 138): "picture", (128, 200): "picture", (0, 323): "picture", (255, 323): "picture",
                  (0, 324): "zout", (83, 401): "zout", (84, 324): "shoot", (171, 401): "shoot", (172, 324): "zin", (255, 401): "zin"}.items():
    check(touched(x, y) == k, "a finger at (%d, %d) reaches %s (%s)" % (x, y, k, touched(x, y)))
# no pixel of the screen between two buttons falls through to the picture, except the open picture area itself
gaps = [(x, y) for y in range(0, 62) for x in range(W) if touched(x, y) == "picture"]
check(not gaps, "the top row has no gap down to the picture (%r)" % gaps[:3])
press("Get photo")
for (x, y), k in {(0, 88): "cache", (255, 201): "cache", (0, 202): "new", (255, 315): "new", (128, 87): "scrim", (128, 316): "scrim", (128, 50): "scrim", (128, 350): "scrim"}.items():
    check(touched(x, y, menu=True) == k, "menu open: a finger at (%d, %d) reaches %s (%s)" % (x, y, k, touched(x, y, menu=True)))
def paint(name, menu):
    snap(name)
    im = Image.open(output / name).convert("RGBA"); lay = Image.new("RGBA", im.size, (0, 0, 0, 0))
    from PIL import ImageDraw
    d = ImageDraw.Draw(lay)
    colors = [(255, 80, 80), (80, 200, 255), (255, 200, 60), (120, 255, 120), (255, 120, 255), (60, 255, 200), (255, 150, 60), (150, 150, 255), (255, 255, 120), (255, 200, 60), (80, 200, 255)]
    for k, c in zip(ORDER, colors):
        if k in ("scrim", "title") or (k in ("cache", "new") and not menu) or (menu and k not in ("cache", "new")): continue
        x0, y0, x1, y1 = rect(objs[k]); d.rectangle([x0, y0, x1 - 1, y1 - 1], fill=c + (46,), outline=c + (255,))
    for k, o in vis.items():
        if (k in ("cache", "new") and not menu) or (menu and k not in ("cache", "new")): continue
        x0, y0, x1, y1 = rect(o); d.rectangle([x0, y0, x1 - 1, y1 - 1], outline=(255, 255, 255, 255))
    return Image.alpha_composite(im, lay).convert("RGB")
shown_menu = paint("photo-areas-menu-src.png", True)
press("Get photo")
shown_plain = paint("photo-areas-src.png", False)
sheet = Image.new("RGB", (2 * (W + 16) + 16, H + 32), (30, 30, 30)); sheet.paste(shown_plain, (16, 16)); sheet.paste(shown_menu, (W + 48, 16))
sheet = sheet.resize((sheet.width * 2, sheet.height * 2), Image.NEAREST); sheet.save(output / "photo-touch-areas.png"); print("Captured photo-touch-areas.png", flush=True)
for f in ("photo-areas-src.png", "photo-areas-menu-src.png"): (output / f).unlink()
check(not s.wopens, "the app writes no file (%r)" % s.wopens)
# zoom and pan on the small picture
press("+"); v.zoom(2); same(v, "small picture, + : 2x around the centre")
check(not bubble(), "zoomed in, the picture keeps its swipes (no exit on a drag)")
press("+"); v.zoom(4); same(v, "small picture, + again: 4x")
press("+"); same(v, "a third + stays at 4x")
drag(40, -30); v.pan(40, -30); run(100); same(v, "a drag pans the 4x picture with the finger")
check(has("Shoot"), "a drag is not a tap: the controls stay (%r)" % vtext())
drag(-5000, 5000, steps=8); v.pan(-5000, 5000); run(100); same(v, "a long drag stops at the picture's edges")
check(v.ox == v.zw() - W and v.oy == 0, "the clamp reached the right and top edge (ox %d, oy %d)" % (v.ox, v.oy))
s.point = (128, 200); e.call(A["event_send"], picture(), 1, 0); s.point = (133, 204); e.call(A["event_send"], picture(), 2, 0); e.call(A["event_send"], picture(), 8, 0)
check(not has("Shoot"), "a release that moved less than the slop is a tap: controls hidden (%r)" % vtext())
tap(); snap("photo-zoom4.png")
press("-"); v.zoom(2); same(v, "- : back to 2x")
press("-"); v.zoom(1); same(v, "- again: 1x, fitted")
check(bubble(), "back at 1x the picture passes swipes on again")
drag(60, 60); same(v, "a drag at 1x does not move the picture")
# 4. an error answer
latest(); s.virtual["/user/appdata/photo/photost.bin"] = status(2, 2); run(1500)
check(has("No camera photo"), "code NO_PHOTO is shown (%r)" % vtext())
snap("photo-error.png")
# 5. no answer
latest(); run(89000, step=500); check(has("Requesting photo..."), "still waiting after 89 s")
run(1500, step=500)
check(has("No reply from phone"), "no answer in 90 s (%r)" % vtext())
# 6. an OK status whose photo carries another sequence is refused
latest(); s.virtual["/user/appdata/photo/photost.bin"] = status(3, 0); run(1500)
check(has("Transfer damaged"), "OK status but photo.bin of another sequence: refused (%r)" % vtext())
run(7000)

# 7. the shutter: the timer choices, launch, ready, countdown, take, then PHOTO NEW
for want in ("Timer 5 s", "Timer 10 s", "Timer off", "Timer 3 s"):
    press("Timer"); check(has(want), "Timer cycles to '%s'" % want)
s.sent.clear(); s.cam.clear()
press("Shoot")
check(s.cam == [b"\x01"] and len(s.subs) == 1 and s.subs[0][0] == 6, "first Shoot: PROTO_CAM launch [01] and a topic-6 subscription (%r %r)" % (s.cam, s.subs))
check(has("Opening camera..."), "waiting for the phone camera (%r)" % vtext())
run(3000); check(s.cam == [b"\x01"], "nothing more while the phone has not answered")
snap("photo-opening.png")
got = phone(0x01, 0x03, 0x01)
check(got == [bytes([0x08, 0x00])], "the firmware decodes the phone's 'camera ready' into topic-6 bytes 08 00 (%r)" % got)
run(100)
check(has("Camera ready") and not has("3") and s.cam == [b"\x01"], "ready: only 'Camera ready', no countdown, no shutter yet (%r %r)" % (vtext(), s.cam))
run(4000); check(s.cam == [b"\x01"] and not has("3"), "the first tap never takes the picture by itself")
press("Shoot"); run(100)
check(has("3") and s.cam == [b"\x01"], "second Shoot: the countdown shows 3 and no shutter yet (%r %r)" % (vtext(), s.cam))
snap("photo-countdown.png")
run(1000); check(has("2"), "one second later: 2 (%r)" % vtext())
run(1000); check(has("1"), "then 1 (%r)" % vtext())
run(1100)
check(s.cam == [b"\x01", b"\x02"], "after 3 s: the stock shutter message [02] (%r)" % s.cam)
check(s.buzz == [(1, 0)], "with the stock shutter's vibration call (%r)" % s.buzz)
check(reqs() == [(500, "PHOTO NEW")], "then the reply 'PHOTO NEW' to the companion notice (%r)" % s.sent)
check(has("Shutter sent") and not has("1"), "waiting for the new photo, countdown gone (%r)" % vtext())
# the answer: a large-box picture (512 x 804) read in 4 KB chunks
data, big_pal = make_photo(4, 512, 804, pad_to=196608)
check(len(data) == 20 + 512 + 4096 + 196608, "maximum-size JPEG envelope (%d bytes)" % len(data))
s.virtual["/user/appdata/photo/photo1.bin"] = data; s.virtual["/user/appdata/photo/photost.bin"] = status(4, 0, 1, 2); app_live["peak"] = app_live["bytes"]
run(1500)
check(not holds("Shutter sent") and not holds("Transfer"), "the large picture is accepted (%r)" % vtext())
peak_big = app_live["peak"]
big = decoded_pic(512, 804, big_pal)
tap(); vb = View(big); same(vb, "large picture at 1x: 2x2 average fitted to the screen"); snap("photo-big-1x.png")
tap(); press("+"); vb.zoom(2); same(vb, "large picture at 2x: its own pixels")
drag(-70, 90); vb.pan(-70, 90); same(vb, "large picture at 2x panned")
press("+"); vb.zoom(4); same(vb, "large picture at 4x: each pixel doubled"); tap(); snap("photo-big-4x.png"); tap()
press("-"); press("-"); vb.zoom(2); vb.zoom(1); same(vb, "back to 1x")
print("live app heap with the large picture shown: %d bytes, peak while loading it %d" % (app_live["bytes"] - base, peak_big - base), flush=True)
check(peak_big - base < 900 * 1024, "the peak with a large picture stays under 900 KiB (%d bytes)" % (peak_big - base))
# a second shot: the camera is ready, no new launch; a tap during the countdown cancels it
s.cam.clear(); s.sent.clear()
press("Shoot"); run(100); check(s.cam == [] and has("3"), "camera ready: Shoot starts the countdown at once, no new launch (%r)" % s.cam)
press("Shoot"); run(4000); check(s.cam == [] and has("Timer cancelled") and not reqs(), "Shoot during the countdown cancels it (%r)" % s.cam)
run(7000)
press("Timer 3 s"); press("Timer 5 s"); press("Timer 10 s"); check(has("Timer off"), "timer off")
press("Shoot"); run(100); check(s.cam == [b"\x02"] and reqs() == [(500, "PHOTO NEW")], "timer off: the shutter at once (%r %r)" % (s.cam, s.sent))
s.virtual["/user/appdata/photo/photost.bin"] = status(5, 7, 1, 2); run(1500)
check(has("No new photo"), "code NOT_NEW is shown (%r)" % vtext())
run(7000)
# the phone closes its camera, refuses, is locked, or does not answer
phone(0x03, 0x02, 0x00); run(100); check(has("Camera closed"), "the phone's 'camera closed' (%r)" % vtext())
run(7000); s.cam.clear(); press("Shoot"); check(s.cam == [b"\x01"], "after a close, Shoot launches again (%r)" % s.cam)
phone(0x01, 0x03, 0x00); run(100); check(has("Can't open camera") and s.cam == [b"\x01"], "launch refused: message, no shutter (%r)" % vtext())
run(7000); s.cam.clear(); press("Shoot")
got = phone(0x0a, 0x0b, 0x01); run(100)
check(has("Unlock your phone") and s.cam[-1] == bytes([0x4a, 0x0b, 0x01]), "phone locked: message; the firmware answered [4a 0b 01] (%r %r)" % (vtext(), s.cam))
run(7000); s.cam.clear(); press("Shoot"); run(15500, step=500)
check(has("No camera answer") and s.cam == [b"\x01"], "no answer to the launch in 15 s (%r)" % vtext())
snap("photo-noanswer.png")
cb = s.subs[0][1] if s.subs else None
close_app()
check(s.cam[-1:] == [b"\x06"] and not s.subs and ("unsub", 6, cb) in s.subcalls, "close: the stock 'close' [06] and the topic-6 callback unsubscribed (%r %r)" % (s.cam[-2:], s.subcalls[-1:]))
check(sum(1 for c in s.subcalls if c[0] == "sub") == 1, "one subscription for the app's whole life (%r)" % s.subcalls)
check(app_live["bytes"] == base, "everything the app allocated is freed at close (%d bytes left beyond the Hub's %d)" % (app_live["bytes"] - base, base))
# 8. reopen while linked: launch automatically; cached photos remain available
s.cam.clear(); s.sent.clear()
open_app(); check(s.sent == [(500, "PHOTO OPEN")], "opening while linked tells the companion to warm the band link: PHOTO OPEN (%r)" % s.sent)
run(1000)
check(holds("No photo yet") and not reqs(), "reopened: nothing loaded, no photo request (%r)" % vtext())
check(s.cam == [b"\x01"] and len(s.subs) == 1 and has("Opening camera..."), "reopened while linked: launch and subscribe immediately (%r %r)" % (s.cam, s.subs))
phone(0x01, 0x03, 0x01); run(100)
check(has("Camera ready") and s.cam == [b"\x01"], "automatic launch becomes ready without a shutter (%r)" % s.cam)
press("Get photo"); press("Load cached"); run(100)
check(not holds("No photo yet") and not holds("No cached photo") and not reqs(), "Load cached: the photo shows, nothing requested (%r)" % vtext())
tap(); vb = View(big); same(vb, "Load cached: the last (large) photo, fitted"); snap("photo-reopen.png")
s.sent.clear(); run(30000, step=500); check(not s.sent, "no beat before a minute is up (%r)" % s.sent)
run(32000, step=500); check(s.sent == [(500, "PHOTO OPEN")], "one minute after the last notice: the beat PHOTO OPEN again, once (%r)" % s.sent)
s.sent.clear(); close_app()
check(s.sent == [(500, "PHOTO CLOSE")], "closing tells the companion to drop it: PHOTO CLOSE (%r)" % s.sent)
check(s.cam == [b"\x01", b"\x06"] and not s.subs, "automatic launch is closed and unsubscribed (%r)" % s.cam)
check(app_live["bytes"] == base, "freed again at close")
print("peak app heap: %d bytes (with the Hub's %d)" % (app_live["peak"], base))
check(s.mkdirs[mk_before:] == ([] if args.appdata_present else [APPDATA]), "no later open created the folder again (%r)" % s.mkdirs[mk_before:])
s.assert_clean("Photo")
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
