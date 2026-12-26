#!/usr/bin/env python3
"""Emulator test of the Sets timer's saved sets page inside a tile (watch/sets_timer.c): real touch processing, the Keyboard over the tile, swipe back, and the tile left with the Keyboard open.

    CAPTURE_SCRIPT=watch/capture_sets_tile.py ./scripts/capture-watch

Reuses capture_tile.py's set-up (up to its section 1) and the real-touch set-up of its section 27; that script documents what is modelled. Never flashes a band."""
from pathlib import Path
import struct, zlib
_src = (Path(__file__).resolve().parent / "capture_tile.py").read_text()
_head = _src.split("# ---- 1. stock creation order")[0]
_touch = _src.split("WM, TOUCH_START =")[1].split("# control: Home controls (no tile_swipe_back)")[0]
_old = 's = Tile({HOME_PATH: HOME, TODO_PATH: TODO_APP, "/user/appdata/todo/todo.dat": GOLDEN_DAT})'
assert _old in _head
_B = Path(__file__).resolve().parent.parent / "build/watch"
exec(compile(_head.replace(_old, 's = Tile({"/user/hub/a01.f3x": (Path(%r) / "sets_timer.f3x").read_bytes(), "/user/hub/a05.f3x": (Path(%r) / "kbd_app.f3x").read_bytes()})' % (str(_B), str(_B))), "capture_tile.py", "exec"), globals())
exec(compile("WM, TOUCH_START =" + _touch, "capture_tile.py", "exec"), globals())

SAVED = "/user/appdata/sets/saved.dat"
body = b"TIL1" + bytes([1, 255, 255, 255, 255]); s.virtual["/user/tiles.cfg"] = body + struct.pack("<I", zlib.crc32(body))
s.writable = lambda path: path == SAVED
def _close(em):
    h = s.fd.pop(em.arg(0), None)
    if h and h.writing: s.virtual[h.path] = bytes(s.written[h.path])
    return 0
e.hook(0x2c142c24, _close)
vis = lambda o: not flags(o) & FL_HIDDEN
def tree(o): return [x for c in children(e, o) if vis(c) for x in [c] + tree(c)]
texts = lambda: [e.cstr(e.u32(c + 0x2c)) for c in tree(scr) if e.u32(c) == A["label_class"]]
center = lambda b: ((coords(b)[0] + coords(b)[2]) // 2, (coords(b)[1] + coords(b)[3]) // 2)
def press(text):
    b = [o for o in tree(scr) if len(children(e, o)) == 1 and labels_of(o) == [text] and coords(o)[1] < 402]
    assert len(b) == 1, (text, texts()); assert rtap(*center(b[0])) == [], text; pump(60)
name = lambda: s.virtual[SAVED][12:116].rstrip(b"\0").decode()

base = dict(s.live); wm_idle(); e.write(WM + 0xe8, b"\0")
scr = stock_create(); e.call(A["update_layout"], scr, max_insns=400_000_000); s.show(scr); pump(60)
ok("Set rest" in texts() and "Start" in texts(), "the tile hosts Sets timer: %s" % texts())
kids = children(e, scr); ok(flags(kids[-1]) & FL_HIDDEN and not children(e, kids[-1]), "the glue's sentinel is the screen's last child")
ok(drag(128, 200, 60, 0) == [RIGHT_TO], "a right drag on the first page still slides to the neighbour")
ok(drag(128, 200, -60, 0) == [LEFT_TO], "a left drag too")
fr = frame_of(scr); ypos = lambda: e.call(0x2c27b6c6, fr)
e.write(WM + 0xe8, b"\0"); ok(drag(128, 300, 0, -80) == [], "a vertical drag starts no slide"); pump(600)
ok(ypos() == 382 and "Save current" in texts(), "swipe up: the saved sets page (y %d)" % ypos())
press("Save current"); ok(name() == "Set 1" and "Rename" in texts(), "saved")
pills = [coords(o) for o in tree(scr) if labels_of(o) in (["Use"], ["Back"])]; ok(all(b[3] <= 398 for b in pills), "the bottom buttons end inside the screen: %s" % pills)
shot(scr, "sets-tile-saved.png")
ok(drag(128, 100, 60, 0) == [] and "Rename" not in texts(), "a right drag closes the set, no slide")
row = [o for o in tree(scr) if labels_of(o)[:1] == ["Set 1"] and len(children(e, o)) == 2][0]; rtap(*center(row)); pump(60)
closed = dict(s.live); press("Rename"); surf = [o for o in tree(scr) if coords(o) == (0, 176, 255, 401)]
ok(len(surf) == 1 and len(s.live) > len(closed), "the Keyboard covers the whole screen, keys at their usual place")
for x, y in ((102, 26), (128 - 0, 82)): rtap(x, 176 + y); pump(60)
shot(scr, "sets-tile-keyboard.png")
rtap(222, 176 + 194); pump(60); ok(len(name()) == 2 and name() != "Set 1" and s.live == closed, "two keys and Send: the set is now %r, the Keyboard's blocks freed" % name())
press("Rename"); before = name()
ok(drag(100, 80, 60, 0) == [] and "Rename" in texts() and s.live == closed and name() == before, "a right drag above the keys closes the Keyboard, the name stays")
press("Rename"); e.write(WM + 0xe8, b"\0"); print("NOTE a sideways drag over the keys in a tile:", drag(60, 250, 60, 0), flush=True)
resident = {a: n for a, n in s.live.items() if a not in closed}
stock_leave(scr); pump(500); left = dict(s.live)
ok(not s.double_free and not any(a in left for a in resident), "the tile left with the Keyboard open: its blocks are freed")
scr = stock_create(); pump(60); stock_leave(scr); ok(s.live == left and not s.double_free, "opened and left again: only the resident worker stays (%d blocks)" % len(left))
s.assert_clean("Sets timer tile")
print("Sets tile test passed: %d checks" % len(passed), flush=True)
