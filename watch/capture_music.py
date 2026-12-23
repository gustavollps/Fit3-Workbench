#!/usr/bin/env python3
"""Exercise the foreground Music UI in the firmware/LVGL emulator.

The synthetic tracks exercise list selection and playback mode icons. Bluetooth
callbacks and display hardware are mocked; this does not prove radio playback,
screen-off behavior, physical touch scrolling, or pixel-correct rendering.
Run CAPTURE_SCRIPT=watch/capture_music.py scripts/capture-watch with the private
stock firmware at the normal project path (or pass --stock).
"""
import struct

from emu_harness import Harness, make_parser, prepare, hub_virtual, children
parser = make_parser(__doc__, hub_options=False)
parser.add_argument("--appdata-present", action="store_true", help="start with /user/appdata/music already present (checks that mkdir_p is not called)")
args = parser.parse_args()
args.install = []
env = prepare(args, kind="project-hub")        # the project Hub overlay: the Music image is over the toolkit Hub's 32 KiB limit
output = env.output
from probe_lvgl import A
from rig import Rig


def track(title, artist):
    h = bytearray(80)
    h[:8] = b"F3SB" + bytes([1, 0xbd, 35, 0])
    struct.pack_into("<IH", h, 8, 1, 83)
    h[16:16+len(title)] = title.encode()
    h[48:48+len(artist)] = artist.encode()
    return bytes(h) + bytes(83)

OLD_ROOT = {"/user/musicidx.bin": b"old index", "/user/music000.f3sb": track("Old", "Old artist"), "/user/musicaddr.txt": b"AA:AA:AA:AA:AA:AA\nOld Buds"}

class Capture(Harness):
    def __init__(self):
        virtual = hub_virtual(args, "music_app")
        virtual.update({"/user/appdata/music/addr.txt": b"AA:BB:CC:DD:EE:FF\nTest Buds",
                        "/user/appdata/music/t000.f3sb": track("Alpha", "Artist A"),
                        "/user/appdata/music/t001.f3sb": track("Beta", "Artist B"),
                        "/user/appdata/music/t002.f3sb": track("Gamma", "Artist C")})
        virtual.update(OLD_ROOT)   # files of the old /user root layout: Music opens normally and never touches them (the companion migrates them, docs/music-app.md)
        super().__init__(env, virtual)
        self.posts = []
        self.fileopens = []
        self.e.hook(0x2c2339e8, lambda em: self.posts.append((em.arg(0), em.arg(4))) or 0)
    def file_open(self, em):
        self.fileopens.append(self.e.cstr(em.arg(0)))
        return super().file_open(em)

s = Capture(); e = s.e; loaded = s.boot_fonts()
s.point = (0, 0)
e.hook(0x2c279310, lambda em: e.write(em.arg(1), struct.pack("<ii", *s.point)) or 0)
hub = e.call(0x2c1ecc64, 0, 0, max_insns=400_000_000); e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
rows = children(e, children(e, hub)[1]); labels = lambda o: Rig.alltext(s, o)
names = [labels(row) for row in rows]; assert ["Music"] in names, names
row = rows[names.index(["Music"])]; e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens; argument = s.opens[-1][2]; record = 0x200fb4e4 + 0x10 * 0x30
# App data folder (watch/appdata.h): by default it is missing on this open (emu_harness folder model) and the engine must create it with mkdir_p, exactly once, before
# any write. --appdata-present runs the same capture with the folder already there: then mkdir_p must not be called at all.
appdata_present = args.appdata_present
if not appdata_present: s.absent_dirs.add("/user/appdata/music")
mk_before = len(s.mkdirs)   # the launcher boot already ensures /user/hub; count only what the Music app adds
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
e.w32(record + 0x10, app); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
assert s.mkdirs[mk_before:] == ([] if appdata_present else ["/user/appdata/music"]), s.mkdirs
print("appdata folder", "present: no mkdir_p" if appdata_present else "missing: mkdir_p once", flush=True)
s.show(app); e.call(0x2c2782a8, app); s.tick += 1000; e.call(0x2c28a46c, max_insns=4_000_000_000)
s.settle(12); e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000); s.png(str(output / "music-ui.png"), scale=1)
roots = children(e, app); print("ROOT CHILDREN", len(roots), [labels(o) for o in roots], flush=True)
assert len(roots) == 7          # Now-playing, Browse, toast scrim, toast, Bluetooth, volume and equalizer
assert not [p for p in s.fileopens if p in OLD_ROOT], [p for p in s.fileopens if p in OLD_ROOT]   # old root files present: no gate, never opened
now, browser = roots[0], roots[1]
# The two invisible seek targets extend one button width toward the center.
coords = lambda o: tuple(e.i32(o + 0x14 + 4 * k) for k in range(4))
seek_back, seek_forward = children(e, now)[7:9]
assert coords(seek_back) == (0, 140, 87, 211), coords(seek_back)
assert coords(seek_forward) == (168, 140, 255, 211), coords(seek_forward)
assert all(e.u32(o + 0x24) & (1 << 1) for o in (seek_back, seek_forward))
def hidden(o): return bool(e.u32(o + 0x24) & 1)
def pump(n=1):
    for _ in range(n): s.tick += 25; e.call(0x2c28a46c, max_insns=4_000_000_000)
def click(o): e.call(A["event_send"], o, 7, 0, max_insns=400_000_000); pump(2)
def rows(): return children(e, children(e, children(e, browser)[1])[0])     # browser -> scroll -> list -> rows
def now_text(): return [Rig.text(s, o) for o in children(e, now)[3:5]]     # title, artist labels
bt, volume, equalizer = roots[4], roots[5], roots[6]
click(children(e, now)[0]); assert not hidden(bt)
assert "Bluetooth" in labels(bt) and "Disconnect" in labels(bt) and "Rescan" in labels(bt) and "Test Buds" in labels(bt)   # the saved headphones are listed before any scan result
e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000); s.png(str(output / "music-bt-popup.png"), scale=1)
click(bt); assert hidden(bt)
def eq_shot(path):   # a whole new frame (the drawing is invalidated first, as the toolkit's screenshots do); the emulator draws noise under transparent touch layers, so they are hidden for the picture
    kids = children(e, equalizer); layers = [kids[1], kids[5], kids[-2]]
    for o in layers: e.w32(o + 0x24, e.u32(o + 0x24) | 1)
    e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000); s.png(str(path), scale=1)
    for o in layers: e.w32(o + 0x24, e.u32(o + 0x24) & ~1)
click(children(e, now)[1]); assert not hidden(volume)
eq_button = [o for o in children(e, volume) if labels(o) == ["EQ"]]; assert len(eq_button) == 1
click(children(e, volume)[-1]); assert not hidden(equalizer)   # the transparent hit box over the button
assert all(text in labels(equalizer) for text in ["Equalizer", "31", "250", "1k", "4k", "16k"])
eq_children = children(e, equalizer)
slider = eq_children[-2]  # the graph's transparent touch layer (the last child is the footnote)
s.point = (20, 96)
e.call(A["event_send"], slider, 1, 0, max_insns=400_000_000); e.call(A["event_send"], slider, 8, 0, max_insns=400_000_000); pump(8)   # a tap: press, release
assert "+6" in labels(equalizer), labels(equalizer)
s.point = (130, 275)   # a press on the middle band latches it
e.call(A["event_send"], slider, 1, 0, max_insns=400_000_000); e.call(A["event_send"], slider, 8, 0, max_insns=400_000_000); pump(8)
assert "-3" in labels(equalizer), labels(equalizer)
eq_shot(output / "music-eq-on.png")
toggle = eq_children[5]; e.call(A["event_send"], toggle, 1, 0, max_insns=400_000_000); pump(8); eq_shot(output / "music-eq-off.png")
e.call(A["event_send"], toggle, 1, 0, max_insns=400_000_000); pump(8)
s.point = (240, 360); e.call(A["event_send"], slider, 1, 0, max_insns=400_000_000)   # a drag below the graph scrolls it sideways
s.point = (10, 360); e.call(A["event_send"], slider, 2, 0, max_insns=400_000_000); e.call(A["event_send"], slider, 8, 0, max_insns=400_000_000); pump(8)
assert "16k" in labels(equalizer)
eq_shot(output / "music-eq-scrolled.png")
click(eq_children[1]); assert hidden(equalizer) and not hidden(volume)
click(volume); assert hidden(volume)
assert now_text() == ["Alpha", "Artist A"], now_text()
# Browse -> All songs: the three synthetic tracks, listed in slot order.
browse = [o for o in children(e, now) if labels(o) == ["Browse", ">"]]; assert browse, [labels(o) for o in children(e, now)]
click(browse[0]); assert not hidden(browser) and hidden(now)
assert [labels(r) for r in rows()] == [["All songs", ">"], ["Artists", ">"], ["Playlists", ">"]]
click(rows()[0]); tracks = rows(); assert len(tracks) == 3, [labels(t) for t in tracks]
assert [labels(t) for t in tracks] == [["Alpha", "Artist A"], ["Beta", "Artist B"], ["Gamma", "Artist C"]]
# Direct LVGL click events: selecting Beta while idle loads it without starting a connection.
posts_before = len(s.posts)
e.call(A["event_send"], tracks[1], 7, 0, max_insns=400_000_000); pump(4)
assert s.fileopens.count("/user/appdata/music/t001.f3sb") >= 2, s.fileopens
assert len(s.posts) == posts_before, s.posts
# Back to the now-playing page: Beta is the current track and the three mode icons cycle on each click.
click(children(e, browser)[0]); click(children(e, browser)[0]); assert hidden(browser) and not hidden(now)   # back: list -> menu -> now playing
assert now_text() == ["Beta", "Artist B"], now_text()
e.call(0x2c2782a8, app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000); s.png(str(output / "music-ui-after-select.png"), scale=1)
mode = children(e, now)[2]; icons = children(e, children(e, mode)[0]); assert len(icons) == 3
assert [hidden(x) for x in icons] == [False, True, True]
click(mode); assert [hidden(x) for x in icons] == [True, False, True]
click(mode); assert [hidden(x) for x in icons] == [True, True, False]
assert not [p for p in s.fileopens if p in OLD_ROOT] and all(OLD_ROOT[p] == s.virtual[p] for p in OLD_ROOT), "the old root files were never opened (no on-band migration)"
s.assert_clean("Music")
print("Music UI: track selection and mode icons passed (old root files present, untouched)", flush=True)
