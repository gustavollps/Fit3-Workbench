#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and drive the To-do app from its Hub (fake /user/appdata/todo/todo.dat).

Private stock firmware and extracted/patched firmware never leave ignored build/.
Samsung language-pack fonts substitute for unavailable watch-only Roboto files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib
import subprocess
import sys

from emu_harness import ROOT, PIN, STOCK_HASH, Harness, make_parser, prepare, hub_virtual, run, children
parser = make_parser(__doc__)
parser.add_argument("--stress", action="store_true", help="instead of the normal flow, open one list of 90 items and page through it with the More button")
parser.add_argument("--stress-big", action="store_true", help="a 97 KB file (3 lists x 200 items of 160 bytes, past 16-bit offsets): open it and the last list")
parser.add_argument("--source-preview", action="store_true", help="also export a source-object approximation")
parser.add_argument("--appdata-present", action="store_true", help="start with the app data folder already on the band: no open may call mkdir_p")
args = parser.parse_args()
env = prepare(args)
toolkit, stock, output, package = env.toolkit, env.stock, env.output, env.package
from probe_lvgl import A
from rig import Rig

def todo_dat(snapshot, lists):
    body = b""
    for name, items in lists:
        n = name.encode(); body += bytes([len(n)]) + n + bytes([len(items)])
        # One additional open Groceries item was omitted by the capacity limit.
        body += struct.pack('<HH', sum(not done for done, _ in items) + (name == 'Groceries'), sum(done for done, _ in items))
        for done, text in items:
            t = text.encode(); body += bytes([done, len(t)]) + t
    total = sum(len(i) for _, i in lists)
    f = b"TDO2" + struct.pack("<IBBHHH", snapshot, len(lists), 0, total, 0, 0) + body
    return f + struct.pack("<I", zlib.crc32(f))
SNAPSHOT = 0x0badf00d
LONG = "Buy AA batteries for the living room remote and LED bulbs for the kitchen and bathroom"   # cut on the row
STRESS = [("Big", [(i % 7 == 0, "T%03d buy item %d" % (i, i)) for i in range(90)]), ("Other", [])]
BIG = [("Big%d" % l, [(0, ("L%d-%03d " % (l, i)) * 20) for i in range(200)]) for l in range(3)]
# texts as the band receives them: the companion folds accents to ASCII (TodoFile.fold; the band font has no accented letters, docs/todo-sync.md)
LISTS = BIG if args.stress_big else STRESS if args.stress else [("Groceries", [(0, "Milk"), (1, "Whole wheat bread"), (0, "Coffee"), (0, "Dish soap 500ml"), (0, LONG)]),
         ("Work", [(0, "Call Alex tomorrow morning"), (0, "Send report")]),
         ("General", [])]

class Capture(Harness):
    def __init__(self):
        virtual = hub_virtual(args, "todo")
        virtual["/user/appdata/todo/todo.dat"] = todo_dat(SNAPSHOT, LISTS)
        super().__init__(env, virtual, writable=lambda path: path == "/user/appdata/todo/todo.sav")
        self.hook_screen_power(record_disabled=False)
    @property
    def sav(self):                     # the marks file the app saved last (None until it saves)
        return self.written.get("/user/appdata/todo/todo.sav")

s = Capture(); e = s.e; loaded = s.boot_fonts()

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
print("Actual AppHub rows:", names, flush=True)
assert ["Home controls"] in names and ["To-do"] in names, names   # the demo Hub also lists Counter and Dice
def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)
    if args.source_preview and name == "shortcuts/hub-grid-8.png":
        from source_preview import save_preview
        e.call(A["update_layout"], screen)
        save_preview(s, screen, output / "source-shortcuts-hub-grid-8.png", children, A)
if not s.startup:                  # emulator-only square Hub rows, needed only without the boot-ROM models (docs/watch-emulator.md, "Rounded cards")
    for item in rows:
        e.call(0x2c27d6f6, item, 0, 0)
shot(hub, "todo-hub.png")
row = rows[names.index(["To-do"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
# App data folder: missing on the first open unless --appdata-present; the app creates it with exactly one mkdir_p, and no later open calls it again.
APPDATA = "/user/appdata/todo"
if args.appdata_present: s.dirs.add(APPDATA)
else: s.absent_dirs.add(APPDATA)
mk_before = len(s.mkdirs)   # the launcher boot already ensured /user/hub
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=200_000_000)
assert s.mkdirs[mk_before:] == ([] if args.appdata_present else [APPDATA]), s.mkdirs[mk_before:]
print("appdata folder", "present: no mkdir_p" if args.appdata_present else "missing: mkdir_p once", flush=True)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
def visible(o):
    return not Rig.hidden(s, o)
def all_visible(o, out):
    for c in children(e, o):
        if visible(c):
            out.append(c); all_visible(c, out)
    return out
def vtext():
    return [t for o in [app] + all_visible(app, []) for t in labels(o)]
def tap(text):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) == 1, (text, [labels(o) for o in hits], vtext())
    e.call(A["event_send"], hits[0], 7, 0, max_insns=2_000_000_000)
mj = lambda t: t.encode().decode("latin-1")
def has(*texts):
    v = vtext()
    for t in texts: assert t in v or mj(t) in v, (t, v)   # the rig reads label bytes as Latin-1
def square_cards():
    """Emulator-only, --no-startup only (docs/watch-emulator.md, "Rounded cards"): without the boot-ROM models the renderer corrupts a rounded card that holds a rounded child, so the
    card rows are drawn square; the circles stay round. With the models (default) the rounded cards render cleanly and are kept."""
    if s.startup: return
    for o in all_visible(app, []):
        if len(children(e, o)) >= 1 and labels(o) and o != app and len(labels(o)) <= 2 and not any(len(children(e, c)) >= 1 and labels(c) for c in children(e, o)):
            e.call(0x2c27d6f6, o, 0, 0)
_shot = shot
def shot(screen, name):
    square_cards(); _shot(screen, name)
has(*(["Big0", "Big1", "Big2"] if args.stress_big else ["Big", "Other"] if args.stress else ["Groceries", "Work", "General"]))
assert "To-do" not in vtext()
if args.source_preview:
    from source_preview import save_preview
    e.call(A["update_layout"], app)
    save_preview(s, app, output / "source-todo.png", children, A)
shot(app, "todo-1-lists.png")
def tap_row(first_text):
    # the row: the object that starts with this label and has children, with the fewest labels under it (not the list box around it, not the bare label)
    hits = [o for o in all_visible(app, []) if labels(o)[:1] in ([first_text], [mj(first_text)]) and len(children(e, o)) >= 1]
    assert hits, (first_text, vtext())
    e.call(A["event_send"], min(hits, key=lambda o: len(labels(o))), 7, 0, max_insns=200_000_000)
def mark(first_text):
    """the round mark of the row whose text starts with first_text: the row's transparent zone (first child without labels)"""
    hits = [o for o in all_visible(app, []) if labels(o)[:1] in ([first_text], [mj(first_text)]) and len(children(e, o)) >= 1]
    assert hits, (first_text, vtext())
    zones = lambda o: [c for c in children(e, o) if not labels(c) and children(e, c)]
    cards = [o for o in hits if len(zones(o)) == 1]          # the card itself, not the list box around a single card
    assert len(cards) == 1, ("mark zone", first_text)
    zone = zones(cards[0])
    e.call(A["event_send"], zone[0], 7, 0, max_insns=200_000_000)
if args.stress_big:
    print("todo.dat bytes:", len(s.virtual["/user/appdata/todo/todo.dat"]), flush=True)
    tap_row("Big2")
    has("Big2", "0/200 done", "40 more (160 left)"); assert any(t.startswith("L2-000") for t in vtext())
    print("To-do big-file capture passed", flush=True); sys.exit(0)
if args.stress:
    # The emulator's LVGL heap never frees, so 90 items (two pages and one rebuild) is what fits; the cap itself is 200 per list.
    tap_row("Big")
    open_items = [i for i in range(90) if i % 7]           # 77 open items; the first screen builds 40 of them
    name = lambda i: "T%03d buy item %d" % (i, i)
    has("Big", "13/90 done", name(open_items[0]), name(open_items[39]), "37 more (37 left)")
    assert name(open_items[40]) not in vtext()
    heap0 = e.heap
    tap("37 more (37 left)")
    has(name(open_items[40]), name(open_items[76]), "Show checked")
    assert not any(t.endswith("left)") for t in vtext())
    print("second page: emulator LVGL heap pointer +%d B (never freed there)" % (e.heap - heap0), flush=True)
    mark(name(open_items[0])); assert s.sav is not None and len(s.sav) == 12 + 2 * 12 + 4, len(s.sav)
    has("14/90 done"); assert name(open_items[0]) not in vtext()
    shot(app, "todo-stress-end.png")
    print("To-do stress capture passed", flush=True); sys.exit(0)
tap_row("Groceries")
PREVIEW = next(t for t in vtext() if t.startswith("Buy") and t.endswith(" [...]"))
has("Groceries", "1/6 done", "Milk", "Coffee", PREVIEW, "Show checked", "Some tasks not synced")
for label in all_visible(app, []):
    if e.u32(label) == A["label_class"] and (s.text(label).startswith("Buy") or s.text(label).startswith("Dish soap")):
        assert e.call(0x2c277d90, label) <= 54, (s.text(label), e.call(0x2c277d90, label))
assert "Whole wheat bread" not in vtext(), "checked tasks should initially be hidden"
assert LONG not in vtext()
shot(app, "todo-2-items.png")
# The title lives in the same scrollable container as the group and moves with it.
title = next(o for o in all_visible(app, []) if e.u32(o) == A["label_class"] and s.text(o) == "Groceries")
scrollbox = e.u32(title + 4)
y_before = e.i32(title + 0x18)
e.call(0x2c27be64, scrollbox, 100, 0, max_insns=200_000_000)
e.call(A["update_layout"], app)
assert e.i32(title + 0x18) < y_before, "list title did not scroll with the rows"
e.call(0x2c27be64, scrollbox, 0, 0, max_insns=200_000_000)
e.call(A["update_layout"], app)
assert e.i32(title + 0x18) == y_before
assert s.sav is None
tap_row("Milk")                      # a tap on the text no longer checks
assert s.sav is None
mark("Milk")
assert s.sav is not None
has("2/6 done", "Show checked")
assert "Milk" in vtext(), "a task checked on the screen must stay visible until the list is reopened"
e.call(A["event_send"], app, 12, 0, max_insns=200_000_000)   # back to the lists
tap_row("Groceries")
assert "Milk" not in vtext(), "checked task should be hidden once the list is reopened"
tap_row("Show checked")
has("Milk", "Whole wheat bread", "Hide checked")
title = next(o for o in all_visible(app, []) if e.u32(o) == A["label_class"] and s.text(o) == "Groceries")
e.call(0x2c27be64, e.u32(title + 4), 0, 0, max_insns=200_000_000)
e.call(A["update_layout"], app)
shot(app, "todo-3-toggled.png")
mark("Whole wheat bread")
has("1/6 done")
assert s.sav is not None
# What the band saved is exactly the marks file of docs/todo-sync.md: Milk now done, Whole wheat bread reopened.
want = b"TDM1" + struct.pack("<IHH", SNAPSHOT, 7, 0) + bytes([0b000001, 0b000011])
want += struct.pack("<I", zlib.crc32(want))
assert bytes(s.sav) == want, (bytes(s.sav).hex(), want.hex())
mark("Whole wheat bread")
assert bytes(s.sav) != want
mark("Whole wheat bread")
assert bytes(s.sav) == want
# A cut text opens the whole item; its mark checks it there; back returns to the items.
tap_row(PREVIEW)
has(LONG); assert PREVIEW not in vtext()
title = next(o for o in all_visible(app, []) if e.u32(o) == A["label_class"] and s.text(o) == "Groceries")
e.call(0x2c27be64, e.u32(title + 4), 0, 0, max_insns=200_000_000)
e.call(A["update_layout"], app)
shot(app, "todo-3b-item.png")
mark(LONG)
assert s.sav is not None
s.opens.clear()
e.call(A["event_send"], app, 12, 0, max_insns=200_000_000)
assert not any(o[0] == 3 for o in s.opens), ("back left the app from the item", s.opens)
has(PREVIEW, "Milk")
mark(PREVIEW)                         # uncheck again so the golden marks stay the saved state
assert bytes(s.sav) == want
# Back returns to the lists, which now announce the unsynced change; back again leaves.
e.call(A["event_send"], app, 12, 0, max_insns=200_000_000)
assert not any(o[0] == 3 for o in s.opens), ("back left the app from the items", s.opens)
has("Groceries", "Work")
shot(app, "todo-4-lists-pending.png")
tap_row("Work")
has("Work", "Send report")
shot(app, "todo-5-work.png")
s.opens.clear()
e.call(A["event_send"], app, 12, 0, max_insns=200_000_000)
tap_row("General")
has("General", "0/0 done", "Show checked")
shot(app, "todo-6-empty.png")
e.call(A["event_send"], app, 12, 0, max_insns=200_000_000)
s.opens.clear()
e.call(A["event_send"], app, 12, 0, max_insns=200_000_000)
assert s.opens and s.opens[-1][0] == 3, ("back from the lists should leave", s.opens)
assert s.mkdirs[mk_before:] == ([] if args.appdata_present else [APPDATA]), ("a later open created the folder again", s.mkdirs[mk_before:])
s.assert_clean()
print("To-do capture passed", flush=True)
