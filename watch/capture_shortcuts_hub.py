#!/usr/bin/env python3
"""Emulator test of the Shortcuts app (watch/shortcuts_app.c, docs/shortcuts-app.md) opened from the Hub's window: reuses the set-up of watch/capture_todo.py (Hub build, fake files)
by running its source up to the opening of the To-do row (a clean import would need capture_todo.py split into a module, not done).
Run: CAPTURE_SCRIPT=watch/capture_shortcuts_hub.py scripts/capture-watch --install build/watch/shortcuts.f3x
(Shortcuts lands in slot a02; the harness adds more apps in a03..a08 itself. Tile-specific allocation checks run in watch/capture_shortcuts.py.) Screenshots: build/screenshots/shortcuts/hub-*.png"""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import shortcuts_cfg as SCFG

_src = (Path(__file__).resolve().parent / "capture_todo.py").read_text().split('row = rows[names.index(["To-do"])]')[0]
_old = 'virtual["/user/appdata/todo/todo.dat"] = todo_dat(SNAPSHOT, LISTS)'
assert _old in _src
_B = Path(__file__).resolve().parent.parent / "build/watch"
_MORE = {3: "sets_timer", 4: "level", 5: "sensor_probe", 6: "notice_dump", 7: "map_probe", 8: "notice_probe"}      # with Home controls (0), To-do (1) and Shortcuts (2): eight apps besides Shortcuts
_add = "".join('\n        virtual["/user/hub/a%02d.f3x"] = (Path(%r) / "%s.f3x").read_bytes()' % (k, str(_B), v) for k, v in _MORE.items())
_src = _src.replace(_old, _old + _add)
_old2 = "s = Capture(); e = s.e; loaded = s.boot_fonts()"
assert _old2 in _src
_hooks = '''
CFG = "/user/shortcuts.cfg"; cfg_saves = []; cfg_fd = {}
_open0 = s.file_open
def _open(em):
    if e.cstr(em.arg(0)) == CFG and e.cstr(em.arg(1)) == "w":
        s.writable = lambda path: path in (CFG, "/user/appdata/todo/todo.sav")
        return _open0(em)
    return _open0(em)
def _close(em):
    fd = em.arg(0); h = s.fd.pop(fd, None)
    if h and h.writing and h.path == CFG:
        data = bytes(s.written[CFG]); s.virtual[CFG] = data; cfg_saves.append(data)
    return 0
e.hook(0x2c0c575c, _open); e.hook(0x2c142c24, _close)
'''
_src = _src.replace(_old2, _old2 + _hooks)
_o3 = "hub = e.call(0x2c1ecc64, 0, 0)"; assert _o3 in _src
_src = _src.replace(_o3, "hub = e.call(0x2c1ecc64, 0, 0, max_insns=400_000_000)")   # nine installed apps need more than the default budget
exec(compile(_src, "capture_todo.py", "exec"), globals())

assert ["Shortcuts"] in names, names
golden = lambda cells: SCFG.encode(list(cells) + [0xff] * (8 - len(cells)))
(output / "shortcuts").mkdir(parents=True, exist_ok=True)
row = rows[names.index(["Shortcuts"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=200_000_000)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
def vis(o): return not Rig.hidden(s, o)
def all_visible(o, out):
    for c in children(e, o):
        if vis(c): out.append(c); all_visible(c, out)
    return out
def texts(): return [s.text(o) for o in all_visible(app, []) if e.u32(o) == A["label_class"]]   # the labels of visible objects only (hidden containers are skipped with their children)
coords = lambda o: tuple(e.i32(o + 0x14 + 4 * k) for k in range(4))
def subtree(o):
    out = []
    for c in children(e, o): out.append(c); out += subtree(c)
    return out
e.call(A["update_layout"], app)
# the app's containers: the grid is the object with 8 children of 120 x 90, the picker its next sibling, the inner container the one after
fr = next(o for o in subtree(app) if len(children(e, o)) == 8 and coords(children(e, o)[0])[2] - coords(children(e, o)[0])[0] + 1 == 120)
cells = children(e, fr); sib = children(e, e.u32(fr + 4)); pick = sib[sib.index(fr) + 1]; inner = sib[sib.index(fr) + 2]
assert len(cells) == 8
ltexts = lambda o: [s.text(c) for c in subtree(o) if e.u32(c) == A["label_class"]]
is_plus = lambda c: ltexts(c) == [] and len(children(e, c)) == 2
send = lambda o, *codes: [e.call(A["event_send"], o, code, 0, max_insns=200_000_000) for code in codes]
def tap(o): send(o, 1, 8, 4, 7)
def longpress(o): send(o, 1, 5, 8, 7)
def back(): s.opens.clear(); send(app, 12); assert not any(o[0] == 3 for o in s.opens), s.opens     # the Hub window stays: the app used the gesture
def squared():
    """Emulator-only without startup models: avoid rounded-child corruption by drawing cells square"""
    if s.startup or args.source_preview: return  # boot-ROM models render rounded children correctly
    for o in all_visible(app, []):
        if children(e, o) and o != app: e.call(0x2c27d6f6, o, 0, 0)
def shotp(name): squared(); shot(app, "shortcuts/hub-" + name)
def pick_names(): return [ltexts(r)[0] for r in children(e, pick) if ltexts(r)]
def pick_row(name): return next(r for r in children(e, pick) if ltexts(r) == [name])

# ---- 1. no file: eight plus cells
assert vis(fr) and not vis(pick) and not vis(inner) and all(is_plus(c) for c in cells), [ltexts(c) for c in cells]
print("PASS empty grid in the Hub window: 8 plus cells", flush=True)
shotp("grid-0.png")
# ---- 2. the picker: every installed app except Shortcuts itself
tap(cells[0])
assert vis(pick) and not vis(fr) and pick_names() == ["Home controls", "To-do", "Sets timer", "Level", "Sensor probe", "Notice dump", "Map probe", "Notice probe"], pick_names()
print("PASS picker lists the 8 other apps:", pick_names(), flush=True)
shotp("picker.png")
back(); assert vis(fr) and not vis(pick) and not cfg_saves and children(e, pick) == []
print("PASS back from the picker returns to the grid, nothing written", flush=True)
# ---- 3. add three apps one by one: the file is the golden encoding after each save
for cell, name, want in ((0, "Home controls", [0]), (1, "To-do", [0, 1]), (3, "Level", [0, 1, 0xff, 4])):
    tap(cells[cell]); tap(pick_row(name))
    assert cfg_saves[-1] == golden(want) and vis(fr) and not vis(pick), (cfg_saves[-1].hex(), golden(want).hex())
    assert ltexts(cells[cell])[0].startswith(name[:4]), ltexts(cells[cell])
print("PASS 3 adds: Home controls, To-do, Level; the file equals the golden bytes after each save:", [x.hex() for x in cfg_saves], flush=True)
shotp("grid-3.png")
assert "Level" not in (tap(cells[2]), pick_names())[1]; back()
print("PASS an app in the grid is not offered again", flush=True)
# ---- 4. launch To-do from the grid inside the Hub window, a tap inside it, the two backs
tap(cells[1])
assert "Groceries" in texts() and "To-do" not in texts(), texts()
print("PASS To-do launched from the grid inside the Hub window:", texts(), flush=True)
shotp("inner-todo.png")
hits = [o for o in all_visible(app, []) if labels(o)[:1] == ["Groceries"] and len(children(e, o)) >= 1]
send(min(hits, key=lambda o: len(labels(o))), 7)
assert "Show checked" in texts(), texts()
print("PASS a tap inside the launched app worked (items screen)", flush=True)
back(); assert "Groceries" in texts() and "Show checked" not in texts(), texts()
print("PASS back 1: the inner app went back to its lists, the window stayed", flush=True)
back(); assert vis(fr) and not vis(inner) and ltexts(cells[1]) == ["To-do"], texts()
print("PASS back 2: Shortcuts closed the inner app, the grid is back, the window stayed", flush=True)
tap(cells[0]); assert "Kitchen" in texts(), texts(); print("PASS Home controls launched", flush=True)
back(); assert vis(fr) and not vis(inner)
# ---- 5. fill all eight: no plus left; names; file golden after every add
full = [0, 1, 0xff, 4]
for cell, name, slot in ((2, "Sets timer", 3), (4, "Sensor probe", 5), (5, "Notice dump", 6), (6, "Map probe", 7), (7, "Notice probe", 8)):
    tap(cells[cell]); tap(pick_row(name)); full = (full + [0xff] * 8)[:8]; full[cell] = slot
    assert cfg_saves[-1] == golden(full), (cfg_saves[-1].hex(), golden(full).hex())
assert not any(is_plus(c) for c in cells) and len(cfg_saves) == 8, [ltexts(c) for c in cells]
print("PASS 8 filled cells, no plus; every save equals the golden bytes; last", cfg_saves[-1].hex(), flush=True)
shotp("grid-8.png")
# ---- 6. long press removes; the release that follows it does not open the picker
n = len(cfg_saves); longpress(cells[7])
assert cfg_saves[n:] == [golden(full[:7])] and is_plus(cells[7]) and vis(fr) and not vis(pick), (cfg_saves[n:], vis(pick))
print("PASS long press on the last cell removed it (plus again), file = golden, picker not opened", flush=True)
shotp("grid-7.png")
longpress(cells[7]); assert len(cfg_saves) == n + 1 and vis(fr)
print("PASS a long press on an empty cell does nothing", flush=True)
# ---- 7. a picker without candidates: the only candidate (Notice probe) is uninstalled meanwhile
del s.virtual["/user/hub/a08.f3x"]
tap(cells[7]); assert vis(pick) and texts().count("No other apps installed") == 1 and not pick_names(), texts()
print("PASS \"No other apps installed\" when every installed app is in the grid", flush=True)
shotp("picker-empty.png")
back(); assert vis(fr)
# ---- 8. a cell whose app was uninstalled meanwhile is still removed by a long press
del s.virtual["/user/hub/a07.f3x"]
longpress(cells[6]); assert cfg_saves[-1] == golden(full[:6]) and is_plus(cells[6])
print("PASS long press removes a cell whose app was uninstalled", flush=True)
print("Shortcuts Hub capture passed", flush=True)

s.assert_clean("Shortcuts Hub")
