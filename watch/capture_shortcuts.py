#!/usr/bin/env python3
"""Emulator test of the Shortcuts app (watch/shortcuts_app.c, docs/shortcuts-app.md) hosted in the stock World Clock TILE: grid, launching other installed .f3x files, the picker, adding and removing cells,
the /user/shortcuts.cfg bytes after every save.

Reuses the whole set-up of watch/capture_tile.py (tile package, firmware emulator, poisoning heap allocator, stand-in pointer device) by running its source up to section 1, with one change: the
virtual files hold the shortcuts app in slot 3 and more apps in other slots (a clean import of the shared head would need capture_tile.py split into a module: it is a 1000-line script, not done).
Run: CAPTURE_SCRIPT=watch/capture_shortcuts.py scripts/capture-watch   (needs the private stock firmware, as capture_tile.py). Nothing touches a device. Screenshots: build/screenshots/shortcuts/tile-*.png"""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import shortcuts_cfg as SCFG

_src = (Path(__file__).resolve().parent / "capture_tile.py").read_text().split("# ---- 1. stock creation order")[0]
_old = 's = Tile({HOME_PATH: HOME, TODO_PATH: TODO_APP, "/user/appdata/todo/todo.dat": GOLDEN_DAT})'
assert _old in _src
_B = Path(__file__).resolve().parent.parent / "build/watch"
# slot 0 Home controls, 1 Sets timer, 2 Level, 3 Shortcuts (this app), 4 a damaged To-do (valid header, failing CRC: added below), 5 Sensor probe, 6 To-do, 7 Notice dump, 8 Map probe, 9 nothing, 10 a damaged header
_FILES = {1: "sets_timer", 2: "level", 3: "shortcuts", 5: "sensor_probe", 7: "notice_dump", 8: "map_probe"}
_extra = "".join(', "/user/hub/a%02d.f3x": (Path(%r) / "%s.f3x").read_bytes()' % (k, str(_B), v) for k, v in _FILES.items())
_src = _src.replace(_old, 's = Tile({HOME_PATH: HOME, TODO_PATH: TODO_APP, "/user/appdata/todo/todo.dat": GOLDEN_DAT%s})' % _extra)
exec(compile(_src, "capture_tile.py", "exec"), globals())

CFG = "/user/shortcuts.cfg"
def cfg(path_magic, slots):
    body = path_magic + bytes(slots); return body + struct.pack("<I", zlib.crc32(body))
golden = lambda cells: SCFG.encode(list(cells) + [0xff] * (8 - len(cells)))
BAD = bytearray(TODO_APP); BAD[100] ^= 0xff                                   # a damaged To-do: valid header (a name), failing CRC
s.virtual["/user/hub/a04.f3x"] = bytes(BAD)
HDR = bytearray(TODO_APP); HDR[0] ^= 0xff                                     # a damaged header (magic)
s.virtual["/user/hub/a10.f3x"] = bytes(HDR)
s.virtual["/user/tiles.cfg"] = cfg(b"TIL1", [3, 0xff, 0xff, 0xff, 0xff])      # the World Clock tile hosts Shortcuts
ALL = dict(s.virtual)                                                         # the installed apps, to put back after a test removed some

# what the app writes to /user/shortcuts.cfg is kept (committed when the file is closed, as the band's file system would show it); s.cfg_fail makes the open for writing fail
s.cfg_saves = []; s.cfg_fail = False
_open0 = s.file_open
def _open(em):
    if e.cstr(em.arg(0)) == CFG and e.cstr(em.arg(1)) == "w":
        if s.cfg_fail: return 0xfffffffe
        s.writable = lambda path: path in (CFG, "/user/appdata/todo/todo.sav")
        return _open0(em)
    return _open0(em)
def _close(em):
    ent = s.fd.pop(em.arg(0), None)
    if ent and ent.writing and ent.path == CFG:
        s.virtual[CFG] = bytes(s.written[CFG]); s.cfg_saves.append(s.virtual[CFG])
    return 0
e.hook(0x2c0c575c, _open); e.hook(0x2c142c24, _close)
def _running_tick(em): s.tick += 1; return s.tick      # Level's destroy busy-waits 30 ms on lv_tick_get(); on the band the clock runs, in the harness it moves only when advanced
e.hook(0x2c288ef4, _running_tick)

center = lambda b: ((coords(b)[0] + coords(b)[2]) // 2, (coords(b)[1] + coords(b)[3]) // 2)
vis = lambda o: not flags(o) & FL_HIDDEN
ltexts = lambda o: [e.cstr(e.u32(c + 0x2c)) for c in subtree(o) if e.u32(c) == A["label_class"]]
def longpress(scr, x, y):
    """LVGL: pressed, long pressed after 400 ms, then on release RELEASED and CLICKED (CLICKED is sent after a long press too; SHORT_CLICKED is not)"""
    o = hit(scr, x, y); assert o, (x, y)
    for code in (EV_PRESSED, 5, EV_RELEASED, EV_CLICKED): send(o, code)
    return o
def scroll_to(o, y): e.call(0x2c27be64, o, y, 0)
OUT = output / "shortcuts"; OUT.mkdir(parents=True, exist_ok=True)
def squared(scr):
    """Emulator-only without startup models: avoid rounded-child corruption by drawing cells square"""
    if s.startup or args.source_preview: return  # boot-ROM models render rounded children correctly
    for o in subtree(scr):
        if children(e, o): e.call(0x2c27d6f6, o, 0, 0)
def shotp(scr, name):
    squared(scr); k = children(e, scr)
    if len(k) >= 3 and vis(k[2]): e.call(A["add_flag"], k[2], FL_HIDDEN); e.call(A["clear_flag"], k[2], FL_HIDDEN)      # the back strip: a hide/show invalidates it so the next frame paints it
    shot(scr, "shortcuts/tile-" + name)
def set_cfg(cells, raw=None):
    if raw is not None: s.virtual[CFG] = raw
    elif cells is None: s.virtual.pop(CFG, None)
    else: s.virtual[CFG] = golden(cells)
def build(cells, raw=None):
    """a fresh tile with the given grid; returns (screen, tile frame, grid container, cells, picker list)"""
    set_cfg(cells, raw)
    scr = stock_create(); e.call(A["update_layout"], scr); tfr = frame_of(scr); kids = children(e, tfr)
    return scr, tfr, kids[0], children(e, kids[0]), kids[1]
def nameis(c, name):
    x = ltexts(c); return len(x) == 1 and (x[0] == name or (x[0].endswith("..") and name.startswith(x[0][:-2])))
is_plus = lambda c: ltexts(c) == [] and len(children(e, c)) == 2
fits = lambda c: ltexts(c)[0]
ICON = 16 + 2112                                                              # sizeof(ScIcon) in shortcuts_app.c
def n_icons(cells): return sum(1 for c in cells if c != 0xff and c not in (9, 10))
def pick_rows(pick): return [r for r in children(e, pick) if len(children(e, r)) >= 1]
def pick_names(pick): return [ltexts(r)[0] for r in children(e, pick) if ltexts(r)]

# ---- 1. the tile builds Shortcuts: 3 filled cells
base = dict(s.live); ok(base == {}, "app heap empty before the tile exists")
CELLS3 = [0, 6, 1]
scr, tfr, fr, cells, pick = build(CELLS3); kids = children(e, scr)
ok(len(kids) == 4 and kids[0] == tfr and flags(kids[3]) & FL_HIDDEN and not flags(kids[3]) & FL_CLICKABLE and not children(e, kids[3]),
   "screen children: frame, inner container, back strip, then the glue's hidden non-clickable sentinel LAST (%d children)" % len(kids))
inner, bar, sentinel = kids[1], kids[2], kids[3]
ok(len(cells) == 8 and len(children(e, tfr)) == 2, "8 grid cells and the picker list in the tile frame")
ok(coords(fr) == (0, TOP_PAD, 255, TOP_PAD + 381), "the grid's container is the tile frame: 256 x 382 below the page dots: %s" % (coords(fr),))
ok(all(coords(c)[3] <= coords(fr)[3] for c in cells) and coords(cells[7])[3] - coords(fr)[1] == 6 + 3 * 94 + 90 - 1, "the last cell ends inside the 382 px frame (y %d of %d)" % (coords(cells[7])[3] - coords(fr)[1], 381))
t0, t1, t2 = ltexts(cells[0])[0], ltexts(cells[1]), ltexts(cells[2])
ok(t0.startswith("Home") and (t0 == "Home controls" or t0.endswith("..")) and t1 == ["To-do"] and t2 == ["Sets timer"], "filled cells named from the .f3x headers (long names cut with '..'): %s" % [ltexts(c) for c in cells[:3]])
ok(all(is_plus(c) for c in cells[3:]), "five empty cells are plus symbols (two bars, no text)")
ok(all(sum(1 for k in children(e, c) if e.u32(k) == A["label_class"]) == 1 and len(children(e, c)) == 2 for c in cells[:3]), "a filled cell is an icon and a name")
ok(not vis(inner) and not vis(bar) and vis(fr) and not vis(pick), "inner container, back strip and picker hidden, grid shown")
shotp(scr, "grid-3.png")
grid_live = dict(s.live)
ok(len(grid_live) == 3 + 3 and sum(1 for n in grid_live.values() if n == ICON) == 3, "TileHost + Shortcuts code block + state + one icon block per filled cell: %d blocks" % len(grid_live))
stock_leave(scr); ok(s.live == base and not s.double_free, "tile deleted: every block freed once, none left")

# ---- 2. empty grid and the plain tile test of the original feasibility cells
scr, tfr, fr, cells, pick = build(None); ok(all(is_plus(c) for c in cells) and len(s.live) == 3, "no file: 8 plus cells, no icon blocks")
shotp(scr, "grid-0.png"); stock_leave(scr); ok(s.live == base, "clean")

# cells: Home controls, To-do, slot 4 (damaged CRC), slot 9 (no file), slot 10 (damaged header), empty x3
CELLS = [0, 6, 4, 9, 10, 0xff, 0xff, 0xff]
scr, tfr, fr, cells, pick = build(CELLS); kids = children(e, scr); inner, bar = kids[1], kids[2]
ok(ltexts(cells[2]) == ["To-do"] and ltexts(cells[3]) == ["Slot 9", "not installed"] and ltexts(cells[4]) == ["Slot 10", "not installed"] and all(is_plus(c) for c in cells[5:]),
   "slot 9 (no file) and slot 10 (damaged header) show a dimmed placeholder with the slot number: %s" % [ltexts(c) for c in cells])
grid_live = dict(s.live); ok(len(grid_live) == 3 + 3, "3 icon blocks (Home controls, To-do, the damaged-CRC To-do); placeholders hold none")
shotp(scr, "grid-placeholders.png")

# ---- 3. a damaged slot / placeholder: nothing is launched, nothing leaks, nothing is written
tap(scr, *center(cells[3])); tap(scr, *center(cells[4]))
ok(s.live == grid_live and vis(fr) and not vis(inner) and not s.cfg_saves, "taps on placeholders do nothing")
tap(scr, *center(cells[2]))
ok(s.live == grid_live and vis(fr) and not vis(inner) and not s.double_free, "a damaged slot (CRC fails in the embedded loader) launches nothing and frees its block")

# ---- 4. launch Home controls from the grid, use it, go back
tap(scr, *center(cells[0])); e.call(A["update_layout"], scr)
new = {a: n for a, n in s.live.items() if a not in grid_live}
ok(len(new) >= 2 and max(new.values()) > 1000, "inner code block and the inner app's own blocks allocated by the embedded loader: %s" % {hex(a): n for a, n in new.items()})
ok(vis(inner) and not vis(fr) and vis(bar), "inner container and back strip shown, grid hidden")
inner_frame = children(e, inner)[0]
ok(coords(inner_frame) == (0, TOP_PAD, 255, 401) and e.u32(inner_frame + 0x10) == 0x454c4954, "the inner app saw the tile (mark) and built in its own frame below the page dots: %s" % (coords(inner_frame),))
kitchen = next(c for c in subtree(inner) if e.u32(c) == A["label_class"] and e.cstr(e.u32(c + 0x2c)) == "Kitchen")
shotp(scr, "inner-home.png")
s.linked = 1; s.notices = [(70009, 40, "dev.fit3.home", "Fit3 Home Control", "Control lights")]; s.sent.clear(); s.opens.clear()
tap(scr, *center(kitchen))
import re
ok(len(s.sent) == 1 and s.sent[0][0] == 0xFFFFFFFE and re.fullmatch(r"F3C1:[0-9A-F]{2}:01", s.sent[0][1]) and s.opens == [], "a tap inside the launched app ran its handler (BLE frame for Kitchen sent, seq 0xFFFFFFFE), the tile opened no window")
pump(41_000)
t = tap(scr, 128, 10)
ok(t == bar and vis(fr) and not vis(inner) and not vis(bar) and children(e, inner) == [], "the back strip closed the inner app: grid shown, inner container emptied")
ok(s.live == grid_live and not s.double_free, "heap back to the grid's blocks (inner state and code block freed, memory poisoned on free)")
pump(2000); ok(True, "2 s of timers after the close: no fault (the inner app's timer was deleted by its destroy)")

# ---- 4b. the Hub's app window is registered (hub.c host_register): a tap opens the app there (wm_open HOST_ID, 0x100 + slot), nothing opens inside the tile
HREC = 0x200fb4e4 + 0x10 * 0x30
ok(e.u32(HREC + 0x1c) == 0, "no app window registered yet: the fallback above ran inside the tile")
e.w32(HREC + 0x1c, 0x2c3a0001)                                  # any non-zero create pointer: "the Hub registered its app window"
s.opens.clear(); tap(scr, *center(cells[0])); e.call(A["update_layout"], scr)
ok(s.opens == [(2, 0x10, 0x100, 0xf)] and not vis(inner) and vis(fr) and not vis(bar) and s.live == grid_live, "a tap opens the app in the Hub's window (wm_open 2, 0x10, 0x100+slot, 0xf): no inner app, no back strip, grid unchanged")
s.opens.clear(); tap(scr, *center(cells[3])); e.call(A["update_layout"], scr)
ok(s.opens == [] and vis(fr) and s.live == grid_live, "a missing slot opens nothing (a valid header with a bad CRC is left to the Hub window, which says it cannot open it)")
e.w32(HREC + 0x1c, 0)

# ---- 5. launch To-do (swipe-back and screens of its own), tap inside, close from the strip, relaunch
tap(scr, *center(cells[1])); e.call(A["update_layout"], scr)
ok(vis(inner) and len(s.live) >= len(grid_live) + 2, "To-do launched (%d live blocks)" % len(s.live))
texts = ltexts(inner); ok("Compras" in texts and "Work" in texts, "To-do lists drawn: %s" % texts)
row = next(c for c in subtree(inner) if e.u32(c) == A["label_class"] and e.cstr(e.u32(c + 0x2c)) == "Compras")
tap(scr, *center(row)); e.call(A["update_layout"], scr)
ok("Leite" in ltexts(inner), "a tap inside To-do opened its items screen")
shotp(scr, "inner-todo.png")
tap(scr, 128, 10)
ok(s.live == grid_live and vis(fr), "strip closed To-do from its second screen: heap back to the grid")
for i in range(4):
    tap(scr, *center(cells[i % 2])); tap(scr, 128, 10)
    assert s.live == grid_live and not s.double_free, (i, s.live)
ok(True, "4 launch/close cycles of alternating apps: heap identical each time")

# ---- 6. the tile is left with an inner app open: sentinel -> Shortcuts destroy -> inner destroy -> blocks freed, after the inner widgets
tap(scr, *center(cells[0]))
ok(len(s.live) > len(grid_live) and vis(inner), "Home controls open again")
stock_leave(scr)
ok(s.live == base and not s.double_free, "tile deleted with an inner app open: every block freed once (poisoned), none left, no double free: %s" % {hex(a): n for a, n in s.live.items()})
pump(2000); ok(True, "2 s of timers after the delete: no fault")

# ---- 7. leave with the grid showing; re-create; the framework's in-place clean (0x2c27b1e8) with an inner app open
scr, tfr, fr, cells, pick = build(CELLS); stock_leave(scr); ok(s.live == base and not s.double_free, "tile deleted at the grid: heap clean")
scr, tfr, fr, cells, pick = build(CELLS); tap(scr, *center(cells[1]))
e.call(0x2c27b1e8, scr)
ok(s.live == base and not s.double_free, "lv_obj_clean(screen) with To-do open: heap back to baseline, no double free")
stock_leave(scr)
ok(s.live == base and not s.double_free, "after the screen delete: still clean")

# ---- 8. bad files: all cells empty
for raw, why in ((cfg(b"SCT1", [0, 6, 4, 9, 0xff, 0xff, 0xff, 0x77]), "out-of-range cell byte"), (cfg(b"SCT2", [0] * 8), "wrong magic"), (golden([0, 6])[:-1], "short"), (golden([0, 6]) + b"\0", "long"),
                (golden([0, 6])[:15] + bytes([golden([0, 6])[15] ^ 1]), "wrong CRC")):
    scr, tfr, fr, cells, pick = build(None, raw); ok(all(is_plus(c) for c in cells), "%s: the whole file is ignored, 8 plus cells" % why); stock_leave(scr)
ok(s.live == base, "clean")

# ---- 9. the picker: all empty, every installed app but Shortcuts itself is offered
scr, tfr, fr, cells, pick = build(None); kids = children(e, scr); inner, bar = kids[1], kids[2]; empty_live = dict(s.live)
tap(scr, *center(cells[0]))
names = pick_names(pick)
ok(vis(pick) and not vis(fr) and vis(bar) and not vis(inner), "a tap on a plus shows the picker and the back strip, hides the grid")
ok(names == ["Home controls", "Sets timer", "Level", "To-do", "Sensor probe", "To-do", "Notice dump", "Map probe"], "picker lists slots 0,1,2,4,5,6,7,8 in slot order: not Shortcuts itself (slot 3), not the missing slot 9, not the damaged-header slot 10: %s" % names)
ok(sum(1 for n in s.live.values() if n == ICON) == 8 and len(s.live) == len(empty_live) + 8, "one icon block per picker row (8), freed on close")
shotp(scr, "picker.png")
t = tap(scr, 128, 10); ok(t == bar and vis(fr) and not vis(pick) and not vis(bar) and s.live == empty_live and children(e, pick) == [], "the back strip closes the picker: grid shown, picker emptied, its icons freed")
ok(not s.cfg_saves, "closing the picker wrote nothing")
tap(scr, *center(cells[4])); ok(vis(pick) and len(pick_rows(pick)) == 8, "picker opens again from another cell")
# a swipe in a tile is the carousel's, but the Hub-style back() still closes the picker: the harness' window-manager path calls it through the app descriptor in the Hub harness (capture_shortcuts_hub.py)
tap(scr, 128, 10)
# add: the Level row (slot 2) into cell 0
tap(scr, *center(cells[0])); rows = pick_rows(pick); lvl = next(r for r in rows if ltexts(r) == ["Level"])
tap(scr, *center(lvl))
ok(s.cfg_saves == [golden([2])], "tapping a row saves exactly the golden encoding of [2, none x7]: %s" % [x.hex() for x in s.cfg_saves])
ok(vis(fr) and not vis(pick) and not vis(bar) and ltexts(cells[0]) == ["Level"] and all(is_plus(c) for c in cells[1:]), "back on the grid with the cell filled with Level: %s" % [ltexts(c) for c in cells[:2]])
ok(len(s.live) == len(empty_live) + 1 and sum(1 for n in s.live.values() if n == ICON) == 1 and not s.double_free, "heap: the picker's icons are gone, the new cell holds one")
shotp(scr, "grid-after-add.png")
# the picker now hides apps in the grid
tap(scr, *center(cells[1])); names = pick_names(pick); ok("Level" not in names and len(names) == 7, "Level is no longer offered (%d candidates)" % len(names)); tap(scr, 128, 10)
# read-modify-write: add Sensor probe (5) into cell 5 and To-do (6) into cell 7, the other cells stay
for cell, name, slot in ((5, "Sensor probe", 5), (7, "To-do", 6)):
    tap(scr, *center(cells[cell])); rows = pick_rows(pick); r = [r for r in rows if ltexts(r) == [name]][-1]; scroll_to(pick, 0)
    if coords(r)[3] > coords(pick)[3]: scroll_to(pick, 400)
    tap(scr, *center(r))
ok(s.cfg_saves[-2:] == [golden([2, 255, 255, 255, 255, 5]), golden([2, 255, 255, 255, 255, 5, 255, 6])], "read-modify-write keeps the other cells: %s" % [x.hex() for x in s.cfg_saves[-2:]])
ok(nameis(cells[5], "Sensor probe") and nameis(cells[7], "To-do") and nameis(cells[0], "Level"), "grid shows the three apps")
shotp(scr, "grid-3-added.png")
# the 7 rows reach past the screen: the last row is tapped after scrolling the list
tap(scr, *center(cells[1])); ok(len(pick_rows(pick)) == 5, "5 candidates left")
scroll_to(pick, 300); ok(coords(pick_rows(pick)[-1])[1] < coords(pick)[3], "the picker scrolls: the last row is in view after scrolling")
shotp(scr, "picker-scrolled.png"); scroll_to(pick, 0); tap(scr, 128, 10)

# ---- 10. long press removes a filled cell
before = len(s.cfg_saves); n = len(s.live)
longpress(scr, *center(cells[5]))
ok(s.cfg_saves[before:] == [golden([2, 255, 255, 255, 255, 255, 255, 6])] and is_plus(cells[5]) and vis(fr) and not vis(pick), "long press on Sensor probe: cell is a plus again, file = golden, the release did not open the picker")
ok(len(s.live) == n - 1 and not s.double_free, "its icon block was freed")
tap(scr, *center(cells[5])); ok(vis(pick), "a short tap on the now empty cell opens the picker"); tap(scr, 128, 10)
before = len(s.cfg_saves); longpress(scr, *center(cells[1])); ok(len(s.cfg_saves) == before and vis(fr), "a long press on an empty cell does nothing")
n = len(s.cfg_saves); tap(scr, *center(cells[0])); ok(vis(inner) and not vis(fr) and len(s.cfg_saves) == n, "a short tap on a filled cell launches it and writes nothing")
tap(scr, 128, 10); ok(vis(fr) and not vis(inner), "strip back to the grid")
stock_leave(scr); ok(s.live == base and not s.double_free, "tile deleted: heap clean")

# ---- 11. long press on a placeholder removes it; saving over a bad file starts from all empty; a failing write changes nothing
scr, tfr, fr, cells, pick = build(CELLS)
longpress(scr, *center(cells[3])); ok(s.cfg_saves[-1] == golden([0, 6, 4, 0xff, 10]) and is_plus(cells[3]), "long press on the slot 9 placeholder removes it: file = golden")
stock_leave(scr)
scr, tfr, fr, cells, pick = build(None, cfg(b"SCT1", [0, 6, 4, 9, 0xff, 0xff, 0xff, 0x77]))
tap(scr, *center(cells[2])); r = next(r for r in pick_rows(pick) if ltexts(r) == ["Level"]); tap(scr, *center(r))
ok(s.cfg_saves[-1] == golden([0xff, 0xff, 2]), "an invalid file counts as all empty: adding writes a valid file with just the new cell")
s.cfg_fail = True; n = len(s.cfg_saves); live = dict(s.live)
tap(scr, *center(cells[0])); r = next(r for r in pick_rows(pick) if ltexts(r) == ["Sets timer"]); tap(scr, *center(r))
ok(len(s.cfg_saves) == n and is_plus(cells[0]) and vis(fr) and s.live == live and not s.double_free, "a write that fails leaves the file and the grid as they were, back on the grid, no leak")
s.cfg_fail = False
stock_leave(scr); ok(s.live == base, "clean")

# ---- 12. a picker without candidates
for k in (1, 2, 5, 7, 8): del s.virtual["/user/hub/a%02d.f3x" % k]
scr, tfr, fr, cells, pick = build([0, 6, 4]); kids = children(e, scr); bar = kids[2]
tap(scr, *center(cells[3]))
ok(vis(pick) and ltexts(pick) == ["No other apps installed"] and not pick_rows(pick), "every installed app is in the grid (or is Shortcuts): \"No other apps installed\"")
shotp(scr, "picker-empty.png")
tap(scr, 128, 10); ok(vis(fr) and not vis(pick), "back from the empty picker")
stock_leave(scr); ok(s.live == base and not s.double_free, "clean")
s.virtual.update(ALL)

# ---- 13. 8 filled cells: no plus, no picker; launching each of the apps that can run, strip closes
FULL = [0, 1, 2, 4, 5, 6, 7, 8]
scr, tfr, fr, cells, pick = build(FULL); kids = children(e, scr); inner, bar = kids[1], kids[2]; grid_live = dict(s.live)
ok(not any(is_plus(c) for c in cells) and len(grid_live) == 3 + 8 and sum(1 for n in grid_live.values() if n == ICON) == 8, "8 filled cells, 8 icon blocks (%d bytes)" % (8 * ICON))
ok(all(nameis(c, n) for c, n in zip(cells[1:], ["Sets timer", "Level", "To-do", "Sensor probe", "To-do", "Notice dump", "Map probe"])), "names: %s" % [ltexts(c)[0] for c in cells])
shotp(scr, "grid-8.png")
for i in (1, 2, 4, 6, 7):
    tap(scr, *center(cells[i])); e.call(A["update_layout"], scr)
    ok(vis(inner) and not vis(fr), "cell %d (%s) launched" % (i, ltexts(cells[i])[0])); pump(500)
    tap(scr, 128, 10); ok(s.live == grid_live and vis(fr) and not s.double_free, "cell %d closed, heap back to the grid" % i)
tap(scr, *center(cells[0])); stock_leave(scr); ok(s.live == base and not s.double_free, "left with Home controls open: clean")

# ---- 14. a hand-written cfg that puts Shortcuts itself in a cell: it never launches inside itself
scr, tfr, fr, cells, pick = build([3, 0]); grid_live = dict(s.live); tap(scr, *center(cells[0]))
ok(vis(fr) and s.live == grid_live and not s.double_free, "slot 3 (Shortcuts itself) in a cell: tapping it launches nothing")
stock_leave(scr); ok(s.live == base, "clean")

s.assert_clean("Shortcuts tile")
print("Shortcuts tile test passed: %d checks" % len(passed), flush=True)
