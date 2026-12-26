#!/usr/bin/env python3
"""Emulator test of the Sets timer's saved sets page (watch/sets_timer.c, setssaved.h) in the Hub, with the real Keyboard app opened for a name.

    CAPTURE_SCRIPT=watch/capture_sets_saved.py ./scripts/capture-watch

Runs capture_sets.py up to its marker (firmware, Hub, app open on the setup page), then: save, use, rename without and with the Keyboard installed, back gestures, delete, a full list, a damaged
file, a write that fails, leaving with the Keyboard open. Files the app writes are read back as the band's file system would show them. Not modelled: the touch screen, real file speed. Never flashes a band."""
from pathlib import Path
import struct, zlib
_src = (Path(__file__).resolve().parent / "capture_sets.py").read_text()
_mark = "# ---- the saved sets page between the two"
assert _src.count(_mark) == 1
exec(compile(_src.split(_mark)[0], "capture_sets.py", "exec"), globals())

SAVED, KBD_SLOT = "/user/appdata/sets/saved.dat", "/user/hub/a05.f3x"
KBD = (ROOT / "build/watch/kbd_app.f3x").read_bytes()
s.live = {}; s.peak = 0; s.fail = False
def _alloc(em):
    a = s.app_heap.alloc(em.arg(0))
    if a: s.live[a] = em.arg(0); s.peak = max(s.peak, sum(s.live.values()))
    return a
e.hook(0x2c0eb00c, _alloc); e.hook(0x2c0eb018, lambda em: (s.live.pop(em.arg(0), None), s.app_heap.free(em.arg(0))) and 0)
s.writable = lambda path: path == SAVED and not s.fail
def _close(em):
    h = s.fd.pop(em.arg(0), None)
    if h and h.writing: s.virtual[h.path] = bytes(s.written[h.path])
    return 0
e.hook(0x2c142c24, _close)
s.point = (0, 0); e.hook(0x2c279310, lambda em: em.write(em.arg(1), struct.pack("<ii", *s.point)) or 0)   # lv_indev_get_point
BIG = 400_000_000
send = lambda o, code=7: e.call(A["event_send"], o, code, 0, max_insns=BIG)
def press(text, index=0):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) > index, (text, vtext()); send(hits[index]); s.pump(60)
def row(name):
    hits = [o for o in all_visible(app, []) if labels(o)[:1] == [name] and len(children(e, o)) == 2 and len(labels(o)) == 2]
    assert len(hits) == 1, (name, vtext()); send(hits[0]); s.pump(60)
def back(): s.opens.clear(); send(app, 12); s.pump(60); return bool(s.opens)          # True when the app was left
def names():
    f = s.virtual[SAVED]; magic, crc, n = struct.unpack_from("<4sII", f)
    assert len(f) == 632 and magic == b"SSV1" and crc == zlib.crc32(f[8:]); return [f[12 + 124 * i:][:104].rstrip(b"\0").decode() for i in range(n)]
def values(i): return struct.unpack_from("<5I", s.virtual[SAVED], 12 + 124 * i + 104)
def saved_file(*sets):
    b = struct.pack("<I", len(sets)) + b"".join(n.encode().ljust(104, b"\0") + struct.pack("<5I", *v) for n, v in sets)
    b = b.ljust(624, b"\0"); return b"SSV1" + struct.pack("<I", zlib.crc32(b)) + b
def surf():
    hits = [o for o in all_visible(app, []) if [e.i32(o + 0x14 + 4 * k) for k in range(4)] == [0, 176, 255, 401]]
    return hits[0] if hits else 0
def key(x, y):
    o = surf(); s.point = (x, 176 + y); send(o, 1); send(o, 8); s.pump(120)
def typed(word):
    for c in word:
        r = [k for k in ("qwertyuiop", "asdfghjkl", "zxcvbnm") if c in k]
        if c == " ": key(115, 194); continue
        keys = r[0]; i = ("qwertyuiop", "asdfghjkl", "zxcvbnm").index(keys); lo, hi = ((0, 256), (13, 243), (38, 218))[i]
        key(lo + (hi - lo) * (2 * keys.index(c) + 1) // (2 * len(keys)), i * 56 + 26)
SEND = (222, 194)
drag_ = lambda to: (e.call(0x2c27be64, app, to, 0, max_insns=BIG), send(app, 10), s.pump(500))
y = lambda: e.call(0x2c27b6c6, app)
def reopen():
    global app
    app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=BIG); e.w32(record + 0x10, app)
    e.call(e.u32(record + 0x24) & ~1, 0, 0, 0); s.pump()

# ---- save: a default name, then the values changed on the first page and saved again
drag_(40); assert y() == 402; has("Saved sets", "No saved sets", "Save current"); shot(app, "sets-saved-empty.png")
press("Save current"); has("Set 1", "3", "2:00", "Off", "Rename", "Delete", "Use", "Back"); shot(app, "sets-saved-new.png")
assert names() == ["Set 1"] and values(0) == (3, 120, 0, 0, 0) and s.mkdirs[-1] == "/user/appdata/sets", (names(), s.mkdirs)
press("Back"); has("Set 1", "3 sets, rest 2:00", "Save current")
drag_(0); plus = [o for o in all_visible(app, []) if labels(o) == ["+"]]; assert len(plus) == 5
for i in (0, 2, 2, 3, 4): send(plus[i])
drag_(402); press("Save current"); assert names() == ["Set 1", "Set 2"] and values(1) == (4, 120, 45, 15, 15), values(1)
press("Back"); has("4 x 0:45 + 0:15, rest 2:00")

# ---- use the first one: its values are on the first page, ready to start
row("Set 1"); press("Use"); s.pump(600); assert y() == 0, y(); has("3", "2:00", "Off", "Start")
drag_(402); has("Set 1", "Set 2"); row("Set 2"); assert not back() and "Use" not in vtext(), "back closes the set, not the app"

# ---- rename: without the Keyboard a hint; with it the text comes back as the name
row("Set 2"); press("Rename"); has("Install the Keyboard\napp to type a name", "Back"); shot(app, "sets-saved-nokbd.png")
s.virtual[KBD_SLOT] = KBD[:-1] + bytes([KBD[-1] ^ 1]); press("Rename"); has("Install the Keyboard\napp to type a name")    # damaged: not run
s.virtual[KBD_SLOT] = KBD; base = dict(s.live); press("Back"); row("Set 2")
press("Rename"); assert surf(), vtext(); assert not e.u32(app + 0x24) & 0x10, "the pages hold still under the Keyboard"
typed("leg day"); shot(app, "sets-saved-keyboard.png"); key(*SEND); s.pump(60)
assert not surf() and names()[1].lower() == "leg day", names(); has(names()[1], "Rename", "4"); assert e.u32(app + 0x24) & 0x10
assert s.live == base, "the Keyboard's blocks are freed"
press("Rename"); assert surf(); typed("x"); assert not back() and not surf() and names()[1].lower() == "leg day", "back leaves the Keyboard, the name stays"; has("Rename")
assert s.live == base; before = names()
press("Rename"); key(*SEND); assert surf(), "an empty name is not sent"; assert not back() and names() == before
print("peak app heap with the Keyboard: %d bytes" % s.peak, flush=True)

# ---- delete asks once more
press("Delete"); has("Sure?"); shot(app, "sets-saved-delete.png"); assert len(names()) == 2
press("Sure?"); assert names() == ["Set 1"]; has("Set 1", "Save current")

# ---- a write that fails, then a full list with long and accented names
s.fail = True; press("Save current"); has("Can't save", "Set 1"); assert names() == ["Set 1"] and "Set 2" not in vtext()
s.fail = False; press("Can't save"); assert names() == ["Set 1", "Set 2"]; press("Back")
long = "Braços e ombros com um nome comprido demais para a linha"
s.virtual[SAVED] = saved_file((long, (20, 600, 600, 600, 600)), ("Pernas", (1, 15, 0, 0, 0)), ("Set 3", (4, 90, 45, 15, 45)), ("Set 5", (5, 60, 30, 0, 0)))
drag_(0); drag_(402); has(long, "1 set, rest 0:15"); press("Save current"); assert names()[-1] == "Set 6", names(); press("Back")
has("List full", "Set 6"); shot(app, "sets-saved-list.png"); press("List full"); assert len(names()) == 5
row(long); has(long, "20", "10:00"); shot(app, "sets-saved-long.png"); press("Back")
row("Set 3"); shot(app, "sets-saved-detail.png"); press("Back")

# ---- a damaged file reads as an empty list and is replaced by the next save
s.virtual[SAVED] = s.virtual[SAVED][:-1] + b"x"; drag_(0); drag_(402); has("No saved sets", "Save current")
press("Save current"); assert names() == ["Set 1"]

# ---- leaving the app with the Keyboard open frees everything; the saved set starts a workout
press("Rename"); assert surf(); e.call(A["obj_del"], app, max_insns=BIG); left = dict(s.live); reopen()
drag_(402); row("Set 1"); press("Use"); s.pump(600); press("Start"); s.pump(); has("Set 1 of 3", "Working", "Pause"); assert y() == 0
e.call(A["obj_del"], app, max_insns=BIG)
assert len(s.live) <= len(left), (left, s.live)
s.assert_clean()
print("Sets saved capture passed", flush=True)
