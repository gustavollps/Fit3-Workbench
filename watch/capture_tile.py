#!/usr/bin/env python3
"""Emulator test of "Option 2" (docs/tiles-feasibility.md): the stock World Clock TILE hosts the installed Home controls app, and the stock Together TILE hosts the installed To-do app.

Builds (or takes with --package) the tile package of watch/build_tile_package.py, runs its main image in the pinned Unicorn harness and drives the REAL firmware tile framework:
the .data initialiser blocks (tile descriptors, window records) are copied to RAM as the boot does, the tile state is set to "one tile selected, World Clock", then the window manager's
calls are replayed through the window record of position window 0x52 (create, enter event, post-enter, leave event, screen delete). Taps, swipes and the teardown are checked through the
firmware's own tile_event_cb and the app's own handlers. Sections 1-9: World Clock (tile id 0x12) alone; 10-17: Together (tile id 0xd) alone, with a golden /user/appdata/todo/todo.dat; 18-19: both
tiles selected, ids = [0x12, 0xd], built in carousel positions 0 and 1. Private stock firmware and patched images stay in ignored build/. No device, Bluetooth or flash is touched.

Not modelled (see docs/tiles-feasibility.md, "Option 2 emulator result"): the RTOS, the window manager's slide animation, real touch (LVGL's input device read and its hit test are replaced
by a Python mirror of lv_indev_search_obj and of the gesture routing in sections 1-26; section 27 runs the real input device processing and the window manager's drag handler instead, with only the
touch controller and the start of the slide replaced), Bluetooth and the real heap (a tracking bump allocator stands in for app_malloc; LVGL uses watch/emu_heap.py).
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

from emu_harness import ROOT, PIN, STOCK_HASH, Harness, make_parser, prepare, children, is_unexpected, KIND
parser = make_parser(__doc__, hub_options=False)
parser.add_argument("--package", type=Path, help="test this prebuilt tile package (watch/build_tile_package.py) instead of building one")
parser.add_argument("--source-preview", action="store_true", help="also export source-object approximations")
args = parser.parse_args()
env = prepare(args, kind="tile", announce=False)
toolkit, stock, output, package = env.toolkit, env.stock, env.output, env.package
from probe_lvgl import A
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R2, UC_ARM_REG_LR
image = env.main.read_bytes()
FLASH = 0x2c080000
flash_u32 = lambda a: struct.unpack_from("<I", image, a - FLASH)[0]

# ---- firmware addresses (docs/tiles-feasibility.md, R390XXU0AZA3)
TILE_DATA, TILE_DATA_END, TILE_RAM = 0x2c3b30d0, 0x2c3b331c, 0x200fa3b4      # tile descriptor table: 21 x 0x1c bytes, copied to RAM at boot
WIN_DATA, WIN_COUNT, WIN_RAM = 0x2c3b4200, 166, 0x200fb4e4                  # window records, 0x30 bytes each
REGISTRY = 0x2c2f32dc                                                       # 21 x {id, RAM descriptor pointer}
STATE = 0x200fa384                                                          # tile state: +0..+0xb ids, +0x21/+0x22 last/current tile, +0x2d count
SCROLLED = 0x20115245                                                       # tile_event_cb's "was scrolled" flag
TILE_ID = 0x12                                                              # World Clock: registry[0x12] -> descriptor 20 (NOT 0x14, which is Battery)
DESC = TILE_RAM + 0x1c * 20
TODO_ID, TODO_INDEX = 0x0d, 16                                              # Together: registry[0xd] -> descriptor 16 (0x2c3b3290), create 0x2c1f1bf4, tap window 0x28 param 2
TODO_DESC = TILE_RAM + 0x1c * TODO_INDEX
STRESS_ID, STRESS_INDEX, STEPS_ID, STEPS_INDEX, FOOD_ID, FOOD_INDEX = 0x10, 14, 0x0c, 13, 0x0a, 7            # registry[id] -> descriptor index (index != id), checked below
import re
CFGH = (ROOT / "watch/tile_config.h").read_text()
DEFS = [int(re.search(r"^#define\s+TILE_DEF_%s\s+(0x[0-9a-fA-F]+|\d+)\b" % n, CFGH, re.M).group(1), 0) for n in ("WORLD", "TOGETHER", "STRESS", "STEPS", "FOOD")]
assert DEFS == [0, 6, 255, 255, 255]
TOP_PAD = int(re.search(r"^#define\s+TILE_TOP_PAD\s+(\d+)\b", CFGH, re.M).group(1))
SLOTS = {"TILE_SLOT_HOME": DEFS[0], "TILE_SLOT_TODO": DEFS[1]}              # the defaults of watch/tile_config.h (the band's /user/tiles.cfg overrides them)
HOME_PATH, TODO_PATH = "/user/hub/a%02d.f3x" % DEFS[0], "/user/hub/a%02d.f3x" % DEFS[1]
assert (HOME_PATH, TODO_PATH) == ("/user/hub/a00.f3x", "/user/hub/a06.f3x"), "default slots differ from docs/firmware-install-plan.md (Home controls a00, To-do a06): " + str(DEFS)
POS0 = 0x52                                                                 # window of carousel position 0
TILE_EVENT_CB, TILE_CREATE_STOCK = 0x2c17eadc, 0x2c17ee70
FL_HIDDEN, FL_CLICKABLE, FL_EVENT_BUBBLE, FL_GESTURE_BUBBLE = 1 << 0, 1 << 1, 1 << 14, 1 << 15
EV_PRESSED, EV_SHORT_CLICKED, EV_CLICKED, EV_RELEASED, EV_GESTURE = 1, 4, 7, 8, 12
DIR_LEFT, DIR_RIGHT, DIR_TOP, DIR_BOTTOM = 1, 2, 4, 8
reg_ptr = lambda tile: flash_u32(REGISTRY + 8 * tile + 4)
assert reg_ptr(TILE_ID) == DESC, "registry[0x12] must be the World Clock descriptor"
assert reg_ptr(0x14) == TILE_RAM + 0x1c * 1, "registry[0x14] is the Battery descriptor"
assert reg_ptr(TODO_ID) == TODO_DESC, "registry[0xd] must be the Together descriptor"
for _id, _ix in ((STRESS_ID, STRESS_INDEX), (STEPS_ID, STEPS_INDEX), (FOOD_ID, FOOD_INDEX)): assert reg_ptr(_id) == TILE_RAM + 0x1c * _ix, "registry[%#x] must be descriptor %d" % (_id, _ix)
# the descriptor in the flash image: what build_tile_package.py left there
dflash = TILE_DATA + 0x1c * 20
glue = flash_u32(dflash) & ~1
assert flash_u32(dflash) >> 24 == 0x0c and flash_u32(dflash) & 1 and 0x2c3a0524 <= (glue | 0x20000000) < 0x2c3af920, hex(flash_u32(dflash))
assert [flash_u32(dflash + k) for k in (4, 8, 0xc, 0x10, 0x18)] == [0] * 5
assert struct.unpack_from("<h", image, dflash + 0x14 - FLASH)[0] == -1
tflash = TILE_DATA + 0x1c * TODO_INDEX
glue_todo = flash_u32(tflash) & ~1
assert flash_u32(tflash) >> 24 == 0x0c and flash_u32(tflash) & 1 and 0x2c3a0524 <= (glue_todo | 0x20000000) < 0x2c3af920 and glue_todo != glue, hex(flash_u32(tflash))
assert [flash_u32(tflash + k) for k in (4, 8, 0xc, 0x10, 0x18)] == [0] * 5 and struct.unpack_from("<h", image, tflash + 0x14 - FLASH)[0] == -1
GLUES = {TILE_ID: glue, TODO_ID: glue_todo}
for _id, _ix in ((STRESS_ID, STRESS_INDEX), (STEPS_ID, STEPS_INDEX), (FOOD_ID, FOOD_INDEX)):
    _d = TILE_DATA + 0x1c * _ix; GLUES[_id] = flash_u32(_d) & ~1
    assert flash_u32(_d) >> 24 == 0x0c and flash_u32(_d) & 1 and 0x2c3a0524 <= (GLUES[_id] | 0x20000000) < 0x2c3af920, hex(flash_u32(_d))
    assert [flash_u32(_d + k) for k in (4, 8, 0xc, 0x10, 0x18)] == [0] * 5 and struct.unpack_from("<h", image, _d + 0x14 - FLASH)[0] == -1, "descriptor of tile %#x not fully patched" % _id
assert len(set(GLUES.values())) == 5, "the five tiles need five different create entries"

# Every access the firmware makes to memory the model does not have is logged by the shared harness (watch/emu_harness.py: toolkit's lazy mapper, allow-list BENIGN_PC / BENIGN_FETCH_FROM);
# the run FAILS at the end if one comes from anywhere but the allow-listed stock functions (docs/tiles-feasibility.md, "Unmapped accesses"); an access from our glue, the loaded apps or other stock code is new and unexpected.
import emu_harness
emu_harness.BENIGN_FETCH_FROM_NO_STARTUP[0x2c14de08] = 0x40   # --no-startup, section 27 only: the touch-start record clear locks/unlocks it through boot-ROM veneers (0x2c2bd648/848); with start-up those ROM pages are mapped

class Tile(Harness):
    def __init__(self, files):
        super().__init__(env, dict(files), writable=lambda path: path == "/user/appdata/todo/todo.sav")
        # tracking app heap (amalloc/afree below) in its own mapped region, away from the Harness app heap and the emulator stack
        self.e.uc.mem_map(0x21000000, 0x800000)
        self.heap = 0x21000000
        self.logs = []; self.consumed = 0; self.gest = 0; self.gest_reads = 0
        self.poison_free = True; self.live = {}; self.free_blocks = []; self.allocs = 0; self.freed = []; self.double_free = []; self.timers_created = []; self.timers_deleted = []; self.destroys = []
        e = self.e
        e.hook(0x2c224f04, lambda em: setattr(self, "consumed", self.consumed + 1) or 0)                                # ui_gesture_consume
        # app heap: tracking allocator, memory poisoned on allocation and on free (a stale pointer or a callback running from a freed block shows up as a fault or garbage)
        e.hook(0x2c0eb00c, self.amalloc); e.hook(0x2c0eb018, self.afree)
        # the firmware's log function (tile_event_cb logs the descriptor it is about to open) and the tile list builder that reads the KV store (the harness sets the list itself)
        e.hook(0x2c2974f8, self.log); e.hook(0x2c17e7a0, lambda em: 0)
        e.hook(0x2c279336, self.gesture_dir)
        self.observe(0x2c28a3f0, lambda r0, r1, r2: self.timers_created.append((r0, r2)))                              # lv_timer_create(cb, period, user_data)
        self.observe(0x2c28a448, lambda r0, r1, r2: self.timers_deleted.append((r0, e.u32(r0 + 8), e.u32(r0 + 0xc))))   # lv_timer_del(timer): callback and user data read before it dies
        self.hook_notice_transport()
    @property
    def sav(self):                     # the marks file the app saved last (None until it saves or after the harness cleared it)
        return self.written.get("/user/appdata/todo/todo.sav")
    @sav.setter
    def sav(self, value):
        assert value is None
        self.written.pop("/user/appdata/todo/todo.sav", None)
    def observe(self, addr, fn):
        uc = self.e.uc
        uc.hook_add(UC_HOOK_CODE, lambda u, a, sz, ud: fn(u.reg_read(UC_ARM_REG_R0), u.reg_read(UC_ARM_REG_R0 + 1), u.reg_read(UC_ARM_REG_R2)), begin=addr, end=addr)
    def amalloc(self, em):
        n = em.arg(0); size = (n + 15) & ~15
        for i, (a, available) in enumerate(self.free_blocks):
            if available >= size:
                self.free_blocks.pop(i)
                if available > size: self.free_blocks.append((a + size, available - size))
                # Reused blocks may have held executable .f3x code. Unicorn caches
                # translated instructions even when its backing RAM is rewritten.
                self.e.uc.ctl_flush_tb()
                break
        else:
            a = self.heap; self.heap += size
            assert self.heap < 0x21800000, "tracking app heap exhausted"
        self.e.write(a, b"\xa5" * n); self.live[a] = n; self.allocs += 1; return a
    def afree(self, em):
        p = em.arg(0)
        if not p: return 0
        if p not in self.live: self.double_free.append(p); return 0
        n = self.live.pop(p); self.freed.append(p)
        if self.poison_free: self.e.write(p, b"\xa5" * n)
        self.free_blocks.append((p, (n + 15) & ~15)); self.free_blocks.sort()
        merged = []
        for a, size in self.free_blocks:
            if merged and merged[-1][0] + merged[-1][1] == a: merged[-1] = (merged[-1][0], merged[-1][1] + size)
            else: merged.append((a, size))
        self.free_blocks = merged
        return 0
    def log(self, em):
        try: self.logs.append((self.e.cstr(em.arg(1), 40), em.arg(5) & 0xffffffff, em.arg(6) & 0xffffffff))
        except Exception: self.logs.append(("?", 0, 0))
        return 0
    def gesture_dir(self, em): self.gest_reads += 1; return (self.e.u8(em.arg(0) + 0x78) >> 4) if getattr(self, "real_gesture", False) else self.gest

HOME = (ROOT / "build/watch/home_controls.f3x").read_bytes()
TODO_APP = (ROOT / "build/watch/todo.f3x").read_bytes()
# golden files of docs/todo-sync.md (produced there by an independent implementation): snapshot 0x01020304, lists Compras (Leite, Pao integral [done], Cafe) and Work (Send report)
GOLDEN_DAT = bytes.fromhex("54444f3104030201020004000000000007436f6d707261730300054c65697465010d50c3a36f20696e74656772616c0005436166c3a904576f726b01000b53656e64207265706f72748cb386a5")
GOLDEN_SAV = bytes.fromhex("54444d31040302010400000001032556b71a")        # after toggling item 0 (now done) and item 1 (reopened)
import zlib
assert zlib.crc32(GOLDEN_DAT[:-4]) == struct.unpack("<I", GOLDEN_DAT[-4:])[0] and zlib.crc32(GOLDEN_SAV[:-4]) == struct.unpack("<I", GOLDEN_SAV[-4:])[0], "golden bytes are damaged"
s = Tile({HOME_PATH: HOME, TODO_PATH: TODO_APP, "/user/appdata/todo/todo.dat": GOLDEN_DAT}); e = s.e
# Real firmware font loader + real Samsung language-pack bitmap fonts (as watch/capture.py).
e.max_insns = 400_000_000                                                      # building the Home controls grid (8 round buttons with icons) takes more than the emulator's default 3 M instructions
s.boot_fonts(announce=False)
# the create/delete cycles (sections 16, 19, 26) make and free LVGL objects for long: the LVGL heap (watch/emu_heap.py) reuses freed memory as the band does (the old bump heap ran into the app images)

# ---- boot: the C start-up copies the .data initialiser image to RAM (the harness does not run it)
e.write(TILE_RAM, image[TILE_DATA - FLASH:TILE_DATA_END - FLASH])
e.write(WIN_RAM, image[WIN_DATA - FLASH:WIN_DATA - FLASH + WIN_COUNT * 0x30])
assert [e.u32(DESC + k) for k in (0, 4, 8, 0x10, 0x18)] == [flash_u32(dflash), 0, 0, 0, 0] and e.u16(DESC + 0x14) == 0xffff
e.write(STATE, bytes([0xff] * 0x30)); e.write(STATE, bytes([TILE_ID])); e.write(STATE + 0x2d, bytes([1]))       # one selected tile, World Clock

# ---- helpers: the harness's stand-in for the pointer device (hit test and gesture routing are mirrors of LVGL's, flags are read from the live objects)
flags = lambda o: e.u32(o + 0x24)
coords = lambda o: tuple(e.i32(o + 0x14 + 4 * k) for k in range(4))
labels_of = lambda o: [e.cstr(e.u32(c + 0x2c)) for c in subtree(o) if e.u32(c) == A["label_class"]]
def frame_of(scr):
    """the app's tile frame (watch/tile_app.h tile_root): the screen's first child, TILE_TOP_PAD px down; the app builds inside it"""
    return children(e, scr)[0]
def is_swipe_probe(o): return coords(o) == (256, coords(e.u32(o + 4))[1], 256, coords(e.u32(o + 4))[1]) and not children(e, o)
def app_kids(scr):
    """the app's own widgets in the frame (tile_swipe_back's 1 px probe beyond the right edge left out)"""
    return [c for c in children(e, frame_of(scr)) if not is_swipe_probe(c)]
def grid_kids(scr):
    """Home controls' scrollable circle grid (watch/home_controls.c) is the frame's only app widget; its children are the 8 round buttons (icon, name label, result line)"""
    return children(e, app_kids(scr)[0])
def subtree(o):
    out = []
    for c in children(e, o):
        out.append(c); out += subtree(c)
    return out
def hit(scr, x, y):
    def rec(o):
        if flags(o) & FL_HIDDEN: return 0
        x1, y1, x2, y2 = coords(o)
        if not (x1 <= x <= x2 and y1 <= y <= y2): return 0
        for c in reversed(children(e, o)):
            r = rec(c)
            if r: return r
        return o if flags(o) & FL_CLICKABLE else 0
    return rec(scr)
send = lambda o, code: e.call(A["event_send"], o, code, 0, max_insns=400_000_000)
def tap(scr, x, y):
    """the event sequence of LVGL's indev for a press and release without movement"""
    o = hit(scr, x, y); assert o, (x, y)
    for code in (EV_PRESSED, EV_RELEASED, EV_SHORT_CLICKED, EV_CLICKED): send(o, code)
    return o
def swipe(scr, x, y, direction):
    """press, then the gesture event goes to the first ancestor (starting with the pressed object) without GESTURE_BUBBLE, as indev_gesture() picks it"""
    o = hit(scr, x, y); assert o, (x, y)
    send(o, EV_PRESSED)
    g = o
    while g and flags(g) & FL_GESTURE_BUBBLE: g = e.u32(g + 4)
    assert g, "gesture would be dropped"
    s.gest = direction; send(g, EV_GESTURE); s.gest = 0
    return o, g
def pump(ms):
    s.tick += ms; e.call(0x2c28a46c, max_insns=4_000_000_000)
def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
    assert s.flushes, "No real framebuffer flush"
    s.png(str(output / name), scale=1); print("Captured", name, flush=True)
    if args.source_preview and name in {"watch-tile-dots-home.png", "watch-tile-dots-sets.png", "watch-tile-dots-level.png", "watch-todotile-lists.png", "shortcuts/tile-grid-3.png"}:
        from source_preview import save_preview
        e.call(A["update_layout"], screen)
        target = output / ("source-" + name.replace("/", "-"))
        save_preview(s, screen, target, children, A)
def tile_logs(): return [x for x in s.logs if "tile_event_cb" in x[0] or x[0] == "APP_TILE"]

rec = WIN_RAM + POS0 * 0x30
recs = lambda pos: WIN_RAM + (POS0 + pos) * 0x30            # position window k = 0x52 + k
passed = []
def ok(cond, what):
    assert cond, what
    passed.append(what); print("PASS", what, flush=True)

# the window record of the position window is the stock stub: movs r0,#0 ; b.w 0x2c17ee70
from rig import bl_target
create_fn = e.u32(rec + 0x1c) & ~1 & 0x00ffffff | 0x2c000000
ok(struct.unpack_from("<H", image, create_fn - FLASH)[0] == 0x2000 and bl_target(image, create_fn + 2) == TILE_CREATE_STOCK, "window 0x52 create = stock stub into the tile window creator 0x2c17ee70")
def fn(offset, pos=0): return e.u32(recs(pos) + offset) & ~1

def stock_create(pos=0):
    """what the window manager does when the carousel opens position window 0x52 + pos: create(param), keep the screen in the record, enter event, post-enter"""
    try: scr = e.call(fn(0x1c, pos), 0, max_insns=400_000_000)
    except Exception:
        print("tile create fault: pos=%d app_heap=%#x lv_heap=%#x live=%s lr=%#x" % (pos, s.heap, e.heap, s.live, e.reg(UC_ARM_REG_LR)), flush=True)
        raise
    e.w32(recs(pos) + 0x10, scr)
    e.call(0x2c17efa8, pos, 0, 0, 0); e.call(fn(0x20, pos))      # the window's own event function (0x2c17b384) also drives the manager (0x2c227218...): only its tile part, 0x2c17efa8, is run
    return scr
def stock_leave(scr, pos=0):
    """leave: the leave event, then the screen is deleted (window flag 0xd1: delete on leave)"""
    e.call(0x2c17efa8, pos, 0, 1, 0); e.w32(recs(pos) + 0x10, 0)
    try: e.call(A["obj_del"], scr)
    except Exception:
        print("tile leave fault: pos=%d screen=%#x live=%s lr=%#x" % (pos, scr, {hex(k): v for k, v in s.live.items()}, e.reg(UC_ARM_REG_LR)), flush=True)
        raise

# ---- 1. stock creation order: swipe from the face creates position window 0x52 lazily
base = dict(s.live)
ok(base == {}, "app heap empty before the tile exists")
scr = stock_create()
tid = e.u8(STATE + 0x22)
ok(tid == TILE_ID, "tile framework chose tile 0x12 for position 0 (state +0x22 = %#x)" % tid)
host = [a for a, n in s.live.items() if n == 12]
ok(len(host) == 1, "one TileHost block allocated by the glue")
h = host[0]; app_ptr, st, blk = e.u32(h), e.u32(h + 4), e.u32(h + 8)
ok(st in s.live and blk in s.live and blk <= app_ptr < blk + s.live[blk], "app state and loaded block are app_malloc blocks; the App struct lies in the block")
created_timer = [t for t in s.timers_created if blk <= (t[0] & ~1) < blk + s.live[blk] and t[1] == st]
ok(len(created_timer) == 1, "the app's own lv_timer was created from the loaded code (callback %#x)" % created_timer[0][0])
destroy_fn = e.u32(app_ptr + 16)
ok(blk <= (destroy_fn & ~1) < blk + s.live[blk], "app->destroy is relocated into the loaded block")
heap_live = dict(s.live)
e.call(A["update_layout"], scr)
ok(len(children(e, scr)) == 2 and len(app_kids(scr)) == 1 and len(grid_kids(scr)) == 8, "screen holds app frame + sentinel, the frame holds the scrolling grid of 8 round buttons (%d / %d / %d children)" % (len(children(e, scr)), len(app_kids(scr)), len(grid_kids(scr))))
fr = frame_of(scr)
ok(coords(fr) == (0, TOP_PAD, 255, 401) and not flags(fr) & (FL_CLICKABLE | 1 << 4) and flags(fr) & FL_GESTURE_BUBBLE and e.u32(fr + 0x10) == 0x454c4954,
   "app frame: 256 x %d from y %d (clear of the page dots), not clickable, not scrollable, GESTURE_BUBBLE, carries the tile mark: %s flags %#x" % (402 - TOP_PAD, TOP_PAD, coords(fr), flags(fr)))
NAMES = ("Kitchen", "Living room", "Climbing wall", "Porch", "Pool", "Office", "Bedroom", "All off")
visible = [o for o in grid_kids(scr) if not flags(o) & FL_HIDDEN]
text = [t for o in visible for t in labels_of(o) + ([e.cstr(e.u32(o + 0x2c))] if e.u32(o) == A["label_class"] else [])]
ok(all(n in text for n in NAMES), "Home controls is drawn: all 8 labels present: %s" % sorted(set(text)))
buttons = [o for o in visible if any(n in labels_of(o) for n in NAMES)]
ok(len(buttons) == 8, "eight buttons")
layout = []
for b in buttons:
    bx1, by1, bx2, by2 = coords(b)
    assert 0 <= bx1 and bx2 <= 255 and 0 <= by1, (labels_of(b), coords(b))   # the grid scrolls: the 4th row lies below the 402 px display until scrolled
    icon, name_label, line_label = children(e, b)
    for label in (name_label, line_label):
        lx1, ly1, lx2, ly2 = coords(label)
        assert bx1 <= lx1 and lx2 <= bx2 and by1 <= ly1 and ly2 <= by2, ("label outside button", labels_of(b), coords(b), coords(label))
    layout.append({"text": labels_of(b)[0], "button": coords(b)})
ok(True, "every button lies inside the 256 px width and every label inside its button")
xs = sorted({coords(b)[0] for b in buttons}); ok(len(xs) == 2 and xs[0] < 128 <= xs[1], "two columns %s" % xs)
ok(coords(scr) == (0, 0, 255, 401), "tile screen is the full 256 x 402 display")
fl = {labels_of(b)[0]: flags(b) for b in buttons}
ok(all(not (f & FL_EVENT_BUBBLE) and f & FL_CLICKABLE and f & FL_GESTURE_BUBBLE for f in fl.values()),
   "button flags: clickable, no EVENT_BUBBLE (a tap stays on the button), GESTURE_BUBBLE (a swipe reaches the screen): %s" % {hex(v) for v in fl.values()})
ok(not flags(scr) & FL_GESTURE_BUBBLE, "the screen itself ends the gesture routing")
shot(scr, "watch-tile-controls.png")
ok(s.opens == [], "creating the tile opened no window")

def is_ble(sent, device):
    """one reply-sender call of the BLE reserved-seq frame (watch/notice.h): seq 0xFFFFFFFE, text F3C1:<id hex 2>:<device 2 digits>"""
    import re
    return sent[0] == 0xFFFFFFFE and re.fullmatch(r"F3C1:[0-9A-F]{2}:%02d" % device, sent[1]) is not None
center = lambda b: ((coords(b)[0] + coords(b)[2]) // 2, (coords(b)[1] + coords(b)[3]) // 2)
def press(b):
    """a click on a grid button: a real tap when it lies on the 402 px display, else (4th row, below it until the grid is scrolled) the click event straight to the button"""
    if coords(b)[3] < 402: tap(scr, *center(b))
    else: e.call(A["event_send"], b, EV_CLICKED, 0)
line = lambda b: labels_of(b)[1:]
by_name = {labels_of(b)[0]: b for b in buttons}

# ---- 2. tap on a toggle button: the app's own handler runs, the tile does not
s.linked = 1; s.notices = [(70009, 40, "dev.fit3.home", "Fit 3 Link", "")]
s.logs.clear(); s.opens.clear(); s.sent.clear()
x, y = center(by_name["Kitchen"])
ok(hit(scr, x, y) == by_name["Kitchen"], "hit test finds the Kitchen button")
tap(scr, x, y)
ok(len(s.sent) == 1 and is_ble(s.sent[0], 1) and s.fetches == 0 and s.lists == 0, "BLE frame path ran: one F3C1 frame for device 1 with seq 0xFFFFFFFE, no notice fetch: %s" % s.sent)
ok(line(by_name["Kitchen"]) == ["Sending"], "button shows Sending (app handler and render ran): %r" % labels_of(by_name["Kitchen"]))
ok(s.opens == [], "wm_open NOT called by a tap on a button")
ok(tile_logs() == [] and s.logs == [], "tile_event_cb did not run for the button tap (no log call)")
shot(scr, "watch-tile-sent.png")
s.virtual["/user/home_result.bin"] = bytes([1, 5]) + bytes(46); pump(500)      # the companion's status file (watch/notice.h NT_RESULT_PATH): device 1 got seq 1, status 5 (accepted)
ok(line(by_name["Kitchen"]) == ["Accepted"], "app timer ran inside the tile: the companion's status file entry for Kitchen becomes Accepted")
pump(41_000)
for name, dev in (("Porch", 4), ("All off", 8)):
    s.sent.clear()
    if coords(by_name[name])[3] < 402: tap(scr, *center(by_name[name]))
    else: e.call(A["event_send"], by_name[name], EV_CLICKED, 0)                    # the 4th grid row lies below the display until the grid is scrolled: the click event goes straight to the button
    ok(s.sent and is_ble(s.sent[-1], dev), "button %s sends the BLE frame for device %d: %s" % (name.replace("\n", " "), dev, s.sent)); pump(41_000)
ok(s.opens == [], "no wm_open after any button tap")

# ---- 3. tap outside the buttons: the gap between the columns is the scrolling grid (clickable, no EVENT_BUBBLE: it consumes the tap), the top pad above the frame is the screen itself
grid = app_kids(scr)[0]; gap = (128, 120); pad = (128, 10)
ok(hit(scr, *gap) == grid and hit(scr, *pad) == scr and flags(grid) & FL_CLICKABLE and not flags(grid) & FL_EVENT_BUBBLE and flags(grid) & FL_GESTURE_BUBBLE,
   "a tap in the gap lands on the grid (clickable, no EVENT_BUBBLE, GESTURE_BUBBLE), a tap in the top pad on the screen itself (tile_event_cb's object)")
s.logs.clear(); s.opens.clear()
tap(scr, *gap); ok(tile_logs() == [] and s.logs == [] and s.opens == [], "a tap in the gap is consumed by the grid: tile_event_cb does not run, nothing opens")
tap(scr, *pad)
ev4 = [x for x in s.logs if x[1] == 0xffffffff and x[2] == 0]
ok(len(ev4) == 1, "tile_event_cb ran for the top-pad tap and read window id 0xffff from the descriptor (log calls: %s)" % s.logs)
ok(s.opens == [], "wm_open NOT called for a tap outside the buttons (window 0xffff)")
# positive control: the same tap with the stock descriptor window (0x2b, param 0x176f) DOES open it, so the harness would see a tap that opens
e.write(DESC + 0x14, struct.pack("<h", 0x2b)); e.w32(DESC + 0x18, 0x176f)
tap(scr, *gap); ok(s.opens == [], "control: with window 0x2b a tap in the gap still opens nothing (the grid consumes it)")
tap(scr, *pad)
ok(s.opens == [(2, 0x2b, 0x176f, 0xf)], "control: with window 0x2b the top-pad tap calls wm_open(2, 0x2b, 0x176f, 0xf): %s" % s.opens)
s.opens.clear(); tap(scr, *center(by_name["Pool"]))
ok(s.opens == [], "control: even with window 0x2b a tap on a button opens nothing (the buttons consume it)")
pump(41_000)

# ---- 4. swipes
s.opens.clear(); s.logs.clear(); s.gest_reads = 0; s.consumed = 0
e.write(SCROLLED, b"\0")
bx, by = center(by_name["Office"])
for direction, nm in ((DIR_LEFT, "left"), (DIR_RIGHT, "right")):
    t, g = swipe(scr, bx, by, direction)
    ok(g == scr and t == by_name["Office"], "%s swipe started on a button is routed to the screen (tile_event_cb)" % nm)
ok(s.gest_reads == 2, "tile_event_cb read the gesture direction for both horizontal swipes (%d reads)" % s.gest_reads)
ok(e.u8(SCROLLED) == 0 and s.opens == [] and s.consumed == 0, "horizontal swipes: scrolled flag stays 0, nothing opened, the app did not consume the gesture (the carousel's slide is the window manager's)")
t, g = swipe(scr, bx, by, DIR_TOP)
ok(g == scr and e.u8(SCROLLED) == 1, "vertical swipe on a button reaches tile_event_cb and sets the scrolled flag")
for code in (EV_RELEASED, EV_SHORT_CLICKED, EV_CLICKED): send(scr, code)      # a click event that still arrives after the swipe, with window 0x2b in the descriptor (control)
ok(s.opens == [], "scrolled flag suppresses the tap that follows a vertical swipe (wm_open not called; descriptor temporarily window 0x2b)")
send(scr, EV_PRESSED); ok(e.u8(SCROLLED) == 0, "the next press clears the scrolled flag")
send(scr, EV_SHORT_CLICKED); ok(s.opens == [(2, 0x2b, 0x176f, 0xf)], "...and then a click opens the descriptor window again (control for the line above)")
e.write(DESC + 0x14, struct.pack("<h", -1)); e.w32(DESC + 0x18, 0)               # back to the patched descriptor
s.opens.clear(); send(scr, EV_SHORT_CLICKED); ok(s.opens == [], "patched descriptor restored: tap on the screen opens nothing")
s.sent.clear(); tap(scr, *center(by_name["Kitchen"])); ok(s.sent and is_ble(s.sent[-1], 1), "buttons still work after the swipes")
pump(41_000)

# ---- 5. leave: destroy runs, the block is freed, the heap is back where it was
s.destroys = []; s.observe(destroy_fn & ~1, lambda r0, r1, r2: s.destroys.append(r0))
before_deleted = len(s.timers_deleted); pending_live = dict(s.live)
stock_leave(scr)
ok(s.destroys == [st], "app->destroy(state) ran exactly once, with the app's state")
ok(len(s.timers_deleted) == before_deleted + 1 and s.timers_deleted[-1][1] == created_timer[0][0] and s.timers_deleted[-1][2] == st, "the app's lv_timer was deleted by destroy")
ok(s.live == base, "app heap back to baseline after leave (live blocks: %s)" % {hex(a): n for a, n in s.live.items()})
ok(not s.double_free, "no double free / free of an unknown pointer")
ok(all(p in s.freed for p in (h, st, blk)), "TileHost, state and the loaded code block were all freed")
pump(2000)
ok(True, "2 s of lv_timer_handler after the delete: no fault, nothing left of the app's timer")
ok(s.opens == [], "no wm_open during leave")

# ---- 6. create / use / delete repeatedly: no leak
for i in range(6):
    scr = stock_create(); e.call(A["update_layout"], scr)
    bs = [o for o in grid_kids(scr) if not flags(o) & FL_HIDDEN and any(n in labels_of(o) for n in NAMES)]
    s.sent.clear(); s.notices = [(70009, 40 + 100 * i, "dev.fit3.home", "Fit 3 Link", "")]
    press(bs[i % 8]); ok(len(s.sent) == 1, "cycle %d: a button works in the re-created tile" % i); pump(41_000)
    stock_leave(scr)
    assert s.live == base and not s.double_free, (i, s.live)
ok(s.live == base and not s.double_free, "6 create/tap/delete cycles: app heap back to baseline each time, %d app_malloc calls in total" % s.allocs)

# ---- 7. the framework's in-place rebuild: lv_obj_clean(screen) then create again on the same screen (0x2c17e6ac), then delete
scr = stock_create(); destroys_before = len(s.destroys)
n0 = len(s.freed)
e.call(0x2c27b1e8, scr)            # lv_obj_clean: children deleted, the screen survives, no DELETE for the screen itself
ok(s.live == base and len(s.freed) - n0 >= 3, "lv_obj_clean(screen) destroyed the app through the sentinel: heap back to baseline")
e.call(glue | 0x20000000, scr, max_insns=400_000_000)       # desc.create(screen) again on the same screen
ok(len(s.live) > 0 and len(children(e, scr)) == 2 and len(app_kids(scr)) == 1 and len(grid_kids(scr)) == 8, "create on the cleaned screen rebuilt the tile (frame + sentinel, the grid of 8 buttons)")
e.call(A["update_layout"], scr)
s.sent.clear(); s.notices = [(70009, 900, "dev.fit3.home", "Fit 3 Link", "")]
bs = [o for o in grid_kids(scr) if not flags(o) & FL_HIDDEN and any(n in labels_of(o) for n in NAMES)]
press(bs[0]); ok(len(s.sent) == 1, "the rebuilt tile works"); pump(41_000)
stock_leave(scr)
ok(s.live == base and not s.double_free, "after the rebuilt tile is left: heap back to baseline")

# ---- 8. Home controls not installed: a message, no crash, no leak, nothing opens
installed = s.virtual.pop("/user/hub/a00.f3x")
scr = stock_create(); e.call(A["update_layout"], scr)
ok("World Clock\nslot 0 empty\nor damaged" in labels_of(scr) and s.live == base, "slot empty: the tile says so and holds no memory")
shot(scr, "watch-tile-not-installed.png")
s.opens.clear(); tap(scr, 128, 200); ok(s.opens == [], "tap on the message opens nothing")
stock_leave(scr); ok(s.live == base, "heap clean after leaving the empty tile")
s.virtual["/user/hub/a00.f3x"] = installed
damaged = bytearray(installed); damaged[100] ^= 0xff; s.virtual["/user/hub/a00.f3x"] = bytes(damaged)
scr = stock_create(); e.call(A["update_layout"], scr)
ok("World Clock\nslot 0 empty\nor damaged" in labels_of(scr) and s.live == base, "damaged file (CRC mismatch): same message, no leak (inst_load freed its block)")
stock_leave(scr); s.virtual["/user/hub/a00.f3x"] = installed

# ---- 9. the Hub is unchanged: the World Clock app-list entry (window 0x2b) still builds the list and opens Home controls through window 0x10
hub = e.call(0x2c1ecc64, 0, 0)
rows = children(e, children(e, hub)[1])
rows_text = [labels_of(r) for r in rows]
ok(["Home controls"] in rows_text, "Hub (window 0x2b create) lists Home controls: %s" % rows_text)
s.opens.clear(); row = rows[rows_text.index(["Home controls"])]
send(row, 1); send(row, EV_CLICKED)
ok(s.opens and s.opens[-1][:3] == (2, 0x10, 0x100), "Hub row opens window 0x10 with 0x100 + slot: %s" % s.opens)
host_rec = WIN_RAM + 0x10 * 0x30
app_scr = e.call(e.u32(host_rec + 0x1c) & ~1, 0x100, max_insns=400_000_000)
ok(["Kitchen"] in [labels_of(o)[:1] for o in children(e, app_scr) if labels_of(o)], "Hub-hosted Home controls (window 0x10) still builds the same UI")
e.call(A["update_layout"], app_scr); shot(app_scr, "watch-tile-hubhosted-compare.png")
# The Hub (unchanged toolkit code) frees an app's code block in the screen's DELETE handler, BEFORE the app's child widgets get their own DELETE events (parent first, as LVGL does); with the block
# poisoned on free that would run poison, so for the Hub section only the freed memory is left intact, as on the watch's allocator. The tile's sentinel child is deleted last and needs no such leniency.
s.poison_free = False
e.call(A["obj_del"], app_scr); e.call(A["obj_del"], hub); s.poison_free = True
ok(s.live == base and not s.double_free, "Hub and its hosted app leave the app heap clean")
ok(e.call(0x2c1ecd68, 0, 8, 0) == 0x2c4, "Hub window event (0,8) still answers 0x2c4")

# =====================================================================================================================================================================
# Together tile (tile id 0xd, descriptor 16) hosting To-do from slot 6, with the golden /user/appdata/todo/todo.dat of docs/todo-sync.md
# =====================================================================================================================================================================
def select(ids):
    """the tile state as after the KV list builder (stubbed): the selected ids in order, the count, no current tile yet"""
    e.write(STATE, bytes([0xff] * 0x30)); e.write(STATE, bytes(ids)); e.write(STATE + 0x2d, bytes([len(ids)]))
def vis_tree(o):
    out = []
    for c in children(e, o):
        if flags(c) & FL_HIDDEN: continue
        out.append(c); out += vis_tree(c)
    return out
mj = lambda t: t.encode().decode("latin-1")                  # the rig reads label bytes as Latin-1
def vtexts(scr): return [e.cstr(e.u32(o + 0x2c)) for o in [scr] + vis_tree(scr) if e.u32(o) == A["label_class"]]
def has(scr, *texts):
    v = vtexts(scr)
    for t in texts: assert t in v or mj(t) in v, (t, v)
    return True
def row_of(scr, first):
    """the card that starts with this label (not the list box around it, not the bare label): fewest labels under it among the objects that hold it"""
    hits = [o for o in vis_tree(scr) if e.u32(o) != A["label_class"] and labels_of(o)[:1] in ([first], [mj(first)]) and len(children(e, o)) >= 1]
    assert hits, (first, vtexts(scr))
    return sorted(hits, key=lambda o: (len(labels_of(o)), (coords(o)[2] - coords(o)[0]) * (coords(o)[3] - coords(o)[1])))[0]     # fewest labels, then the smallest
def relayout(scr): e.call(A["update_layout"], scr)
def tap_row(scr, first):
    relayout(scr); b = row_of(scr, first); x, y = center(b); assert hit(scr, x, y) == b, (first, hit(scr, x, y), b)
    tap(scr, x, y); relayout(scr); return b
def bg_point(scr, x=128):
    """the first point down the column x where a tap lands on the screen itself (no clickable app object there)"""
    relayout(scr); return next((x, y) for y in range(0, 402) if hit(scr, x, y) == scr)
def tap_item(scr, first):
    """toggle an item: tap its mark zone (todo_app.c: only the zone at the card's left toggles; the card itself opens a cut item), or the card where it has no zone"""
    relayout(scr)
    if first not in vtexts(scr) and mj(first) not in vtexts(scr):
        b = row_of(scr, "Show checked")
        e.call(A["event_send"], b, 7, 0, max_insns=200_000_000)
    relayout(scr); b = row_of(scr, first)
    zone = [c for c in children(e, b) if e.u32(c) != A["label_class"] and flags(c) & FL_CLICKABLE and coords(c)[0] == coords(b)[0]]
    x, y = center(zone[0] if zone else b); tap(scr, x, y); relayout(scr); return b
def squared(scr):
    """emulator-only, --no-startup only (docs/watch-emulator.md, "Rounded cards"): without the boot-ROM models the renderer corrupts a rounded card that holds a rounded child, so the cards
    are drawn square for the screenshot (the circles stay round). With the models (default) the rounded cards are kept."""
    if s.startup: return
    if args.source_preview: return  # preserve live source radii for the separate preview
    for o in vis_tree(scr):
        if e.u32(o) != A["label_class"] and children(e, o) and labels_of(o) and len(labels_of(o)) <= 2 and not any(children(e, c) and labels_of(c) for c in children(e, o)): e.call(0x2c27d6f6, o, 0, 0)
def no_open_no_log(what):
    ok(s.opens == [] and tile_logs() == [], what)

HEADER_TAP = (128, 44)                                       # the header box (0..40): in a tile it is the back control of the items screen
TILE_MARK = 0x454c4954
select([TODO_ID]); s.opens.clear(); s.logs.clear(); s.sav = None
ok(s.live == base, "To-do section: app heap empty before the Together tile exists")
s.timers_created.clear()  # addresses are reused; earlier Home timer callbacks may occupy the same block

# ---- 10. creation through the stock path
scr = stock_create()
ok(e.u8(STATE + 0x22) == TODO_ID and e.u8(STATE + 0x2c) == 0, "tile framework chose tile 0xd (Together) for position 0 (state +0x22 = %#x, +0x2c = %d)" % (e.u8(STATE + 0x22), e.u8(STATE + 0x2c)))
host = [a for a, n in s.live.items() if n == 12]; ok(len(host) == 1, "one TileHost block allocated by the glue")
h = host[0]; app_ptr, st, blk = e.u32(h), e.u32(h + 4), e.u32(h + 8)
ok(st in s.live and blk in s.live and blk <= app_ptr < blk + s.live[blk], "To-do state and loaded block are app_malloc blocks; the App struct lies in the block (state %d bytes, block %d bytes)" % (s.live[st], s.live[blk]))
ok(e.u32(scr + 0x10) == TILE_MARK, "the glue marked the screen's user_data with TILE_HOST_MARK (the To-do app switches to the tile header from it)")
destroy_fn = e.u32(app_ptr + 16); ok(blk <= (destroy_fn & ~1) < blk + s.live[blk], "app->destroy is relocated into the loaded block")
ok([t for t in s.timers_created if blk <= (t[0] & ~1) < blk + s.live[blk]] == [], "the To-do app creates no lv_timer (nothing to leak or to delete)")
relayout(scr)
ok(coords(scr) == (0, 0, 255, 401), "tile screen is the full 256 x 402 display")
ok(has(scr, "Compras", "Work"), "lists screen is drawn from the golden file: %s" % sorted(set(vtexts(scr))))
ok(len(children(e, scr)) == 2 and len(app_kids(scr)) == 1 and e.u32(frame_of(scr) + 0x10) == TILE_MARK, "screen holds app frame + sentinel, the frame (marked) holds header box + sub label + list box (%d / %d children)" % (len(children(e, scr)), len(app_kids(scr))))
rows = [row_of(scr, "Compras"), row_of(scr, "Work")]
ok(all(coords(r)[0] >= 0 and coords(r)[2] <= 255 and coords(r)[1] >= TOP_PAD and coords(r)[3] < 402 for r in rows), "both list rows lie inside the screen under the header: %s" % [coords(r) for r in rows])
ok(all(flags(r) & FL_CLICKABLE and not flags(r) & FL_EVENT_BUBBLE and flags(r) & FL_GESTURE_BUBBLE for r in rows) and not flags(scr) & FL_GESTURE_BUBBLE,
   "rows: clickable, no EVENT_BUBBLE (a tap stays on the row), GESTURE_BUBBLE (a swipe reaches the screen); the screen ends the gesture routing")
squared(scr); shot(scr, "watch-todotile-lists.png")
ok(s.opens == [], "creating the tile opened no window")

# ---- 11. lists -> items, taps toggle, the file written is exactly the golden marks file
tap_row(scr, "Compras")
ok(has(scr, "Compras", "Leite", "Café", "Show checked") and mj("Pão integral") not in vtexts(scr) and "< Compras" not in vtexts(scr), "list opens with checked items hidden: %s" % sorted(set(vtexts(scr))))
ok(s.sav is None, "nothing saved by only looking")
squared(scr); shot(scr, "watch-todotile-items.png")
e.call(A["event_send"], row_of(scr, "Show checked"), 7, 0, max_insns=200_000_000)
s.motor.clear(); tap_item(scr, "Leite"); ok(bytes(s.sav) != GOLDEN_SAV, "tap on Leite checks it: 2 of 3 done, marks saved at once")
tap_item(scr, "Pão integral"); ok(has(scr, "Leite", "Café"), "tap on 'Pão integral' reopens it: 1 of 3 done")
ok(bytes(s.sav) == GOLDEN_SAV, "bytes saved to /user/appdata/todo/todo.sav are exactly the golden marks file of docs/todo-sync.md: %s" % bytes(s.sav).hex())
ok(len(s.motor) == 2, "haptic click on each of the two item taps (%d motor calls)" % len(s.motor))
ok(s.opens == [] and tile_logs() == [] and s.logs == [], "taps on rows: wm_open NOT called and tile_event_cb did not run (no log call)")
# probe (not part of the golden): does a tap on the round check mark itself toggle? (the ring is a clickable child box without EVENT_BUBBLE)
relayout(scr); cafe = row_of(scr, "Café"); ring = [c for c in children(e, cafe) if e.u32(c) != A["label_class"]][0]
before = bytes(s.sav); tap(scr, *center(ring)); relayout(scr)
ring_toggles = bytes(s.sav) != before
if ring_toggles: tap_item(scr, "Café")                          # put it back: two toggles clear the mark
ok(bytes(s.sav) == GOLDEN_SAV, "probe: a tap on the round check mark %s (this is how the app is built, in the Hub as well); the saved marks are the golden file again" % ("toggles the item" if ring_toggles else "does NOT toggle the item: the ring is a clickable child without EVENT_BUBBLE"))

# ---- 12. in-app navigation: header tap goes back to the lists, header tap on the lists does nothing
tap(scr, *HEADER_TAP); relayout(scr)
ok(has(scr, "2 changes to sync", "Compras", "Work") and "< Compras" not in vtexts(scr), "tap on the header (back control) returns to the lists, which announce the 2 unsynced changes: %s" % sorted(set(vtexts(scr))))
tap_row(scr, "Work"); ok(has(scr, "Work", "Send report"), "second list opens: 'Work'")
tap(scr, *HEADER_TAP); relayout(scr); ok(has(scr, "Compras", "Work"), "back again")
tap_row(scr, "Compras"); tap(scr, *HEADER_TAP); relayout(scr)
ok(has(scr, "2 changes to sync", "Compras", "Work") and bytes(s.sav) == GOLDEN_SAV, "lists -> items -> back repeatedly keeps the saved marks unchanged")
ok(s.opens == [] and s.logs == [], "navigation opened nothing")

# ---- 13. taps on the scroll area do not open the stock tile action
s.opens.clear(); tap(scr, 128, 395); ok(s.opens == [], "tap on empty scroll area does not open a window")
# The full-height list covers the tile frame. The exposed page-indicator strip
# still exercises the real tile callback and its disabled stock action.
sub_pt = bg_point(scr); s.opens.clear(); s.logs.clear(); tap(scr, *sub_pt)
ok(s.opens == [], "background tap on the tile opens no stock action")
e.write(TODO_DESC + 0x14, struct.pack("<h", 0x28)); e.w32(TODO_DESC + 0x18, 2)
tap(scr, *sub_pt); ok(s.opens == [(2, 0x28, 2, 0xf)], "control: stock action opens from the same background point")
s.opens.clear(); e.write(TODO_DESC + 0x14, struct.pack("<h", -1)); e.w32(TODO_DESC + 0x18, 0)

# ---- 14. swipes: horizontal ones reach the screen (the carousel's), vertical sets the scrolled flag
s.opens.clear(); s.logs.clear(); s.gest_reads = 0; s.consumed = 0; e.write(SCROLLED, b"\0")
tap_row(scr, "Compras"); relayout(scr); rx, ry = center(row_of(scr, "Café"))
for direction, nm in ((DIR_LEFT, "left"), (DIR_RIGHT, "right")):
    t, g = swipe(scr, rx, ry, direction)
    ok(g == scr and t == row_of(scr, "Café"), "%s swipe started on an item row is routed to the screen (tile_event_cb)" % nm)
ok(s.gest_reads == 2 and e.u8(SCROLLED) == 0 and s.opens == [] and s.consumed == 0, "horizontal swipes: tile_event_cb read the direction, scrolled flag 0, nothing opened, the app did not consume the gesture (the slide is the window manager's)")
t, g = swipe(scr, rx, ry, DIR_TOP); ok(g == scr and e.u8(SCROLLED) == 1, "vertical swipe reaches tile_event_cb and sets the scrolled flag (the list box scrolls)")
send(scr, EV_PRESSED); ok(e.u8(SCROLLED) == 0, "the next press clears the scrolled flag")
ok(s.opens == [], "no window opened by any swipe")
send(scr, EV_RELEASED); tap(scr, *HEADER_TAP); relayout(scr)

# ---- 15. leave: destroy once, the heap is back where it was
s.destroys = []; s.observe(destroy_fn & ~1, lambda r0, r1, r2: s.destroys.append(r0)); sav_before = bytes(s.sav)
stock_leave(scr)
ok(s.destroys == [st], "app->destroy(state) ran exactly once, with the app's state")
ok(s.live == base and not s.double_free, "app heap back to baseline after leave (live blocks: %s)" % {hex(a): n for a, n in s.live.items()})
ok(all(p in s.freed for p in (h, st, blk)), "TileHost, state and the loaded code block were all freed (memory poisoned on free: no callback ran from the freed block)")
pump(2000); ok(bytes(s.sav) == sav_before and s.opens == [], "2 s of lv_timer_handler after the delete: no fault; leaving saved and opened nothing")

# ---- 16. six create / use / delete cycles, then the framework's in-place rebuild path (also across tiles)
for i in range(6):
    scr = stock_create(); relayout(scr)
    tap_row(scr, "Compras" if i % 2 == 0 else "Work"); tap_item(scr, "Leite" if i % 2 == 0 else "Send report"); tap(scr, *HEADER_TAP); relayout(scr)
    ok(has(scr, "Compras", "Work") and "< Compras" not in vtexts(scr) and "< Work" not in vtexts(scr), "cycle %d: list, toggle, back worked in the re-created tile" % i)
    stock_leave(scr)
    assert s.live == base and not s.double_free, (i, s.live)
ok(s.live == base and not s.double_free, "6 create/use/delete cycles of the To-do tile: app heap back to baseline each time, %d app_malloc calls in total" % s.allocs)
scr = stock_create(); n0 = len(s.freed)
e.call(0x2c27b1e8, scr)
ok(s.live == base and len(s.freed) - n0 >= 3, "lv_obj_clean(screen) destroyed the To-do app through the sentinel: heap back to baseline")
e.call(glue_todo | 0x20000000, scr); relayout(scr)
ok(len(s.live) > 0 and len(app_kids(scr)) == 1 and has(scr, "Compras", "Work"), "create on the cleaned screen rebuilt the tile (3 app objects in the frame)")
stock_leave(scr); ok(s.live == base and not s.double_free, "after the rebuilt tile is left: heap back to baseline")
# the framework's own tile switch inside one screen (0x2c17e6ac(old id, new id): leave hooks, lv_obj_clean(state +0x24), create): To-do -> World Clock tile -> To-do
scr = stock_create(); ok(e.u32(STATE + 0x24) == scr, "state +0x24 holds the screen the framework rebuilds in")
e.call(0x2c17e6ac, TODO_ID, TILE_ID); relayout(scr)
ok(len(children(e, scr)) == 2 and len(app_kids(scr)) == 1 and len(grid_kids(scr)) == 8 and has(scr, "Kitchen", "Living room"), "framework switch To-do -> World Clock inside the same screen: To-do destroyed through the sentinel, Home controls built (the grid of 8 buttons)")
ok(sum(1 for n in s.live.values() if n == 12) == 1, "exactly one TileHost alive after the switch")
e.call(0x2c17e6ac, TILE_ID, TODO_ID); relayout(scr)
ok(len(children(e, scr)) == 2 and len(app_kids(scr)) == 1 and has(scr, "Compras", "Work"), "framework switch World Clock -> To-do: Home controls destroyed (its timer deleted), To-do built (3 app objects)")
stock_leave(scr); ok(s.live == base and not s.double_free, "heap clean after the in-place switches")

# ---- 17. the other states: marks of an earlier session, no file, damaged file, app not installed, app file damaged
s.virtual["/user/appdata/todo/todo.sav"] = GOLDEN_SAV
scr = stock_create(); relayout(scr)
ok(has(scr, "2 changes to sync", "Compras", "Work"), "a /user/appdata/todo/todo.sav of this snapshot is loaded: the lists announce 2 changes"); tap_row(scr, "Compras")
ok(has(scr, "Pão integral", "Café") and "Leite" not in vtexts(scr), "...and checked Leite is hidden, 'Pão integral' is open (1 of 3)"); stock_leave(scr); del s.virtual["/user/appdata/todo/todo.sav"]
ok(s.live == base, "heap clean")
good = s.virtual.pop("/user/appdata/todo/todo.dat")
scr = stock_create(); relayout(scr)
ok(has(scr, "No lists yet", "Sync from the phone app") and s.live != base, "no /user/appdata/todo/todo.dat: 'No lists yet / Sync from the phone app' (the app is running, its state is alive)")
squared(scr); shot(scr, "watch-todotile-nolists.png"); s.opens.clear(); tap(scr, 128, 120); ok(s.opens == [], "tap on the message opens nothing")
stock_leave(scr); ok(s.live == base and not s.double_free, "heap clean after leaving")
bad = bytearray(good); bad[20] ^= 0xff; s.virtual["/user/appdata/todo/todo.dat"] = bytes(bad)
scr = stock_create(); relayout(scr)
ok(has(scr, "Bad list file", "Sync from the phone app"), "damaged /user/appdata/todo/todo.dat (CRC): 'Bad list file'"); stock_leave(scr); ok(s.live == base, "heap clean")
s.virtual["/user/appdata/todo/todo.dat"] = good[:-3]
scr = stock_create(); relayout(scr); ok(has(scr, "Bad list file"), "truncated /user/appdata/todo/todo.dat: 'Bad list file'"); stock_leave(scr); ok(s.live == base, "heap clean")
s.virtual["/user/appdata/todo/todo.dat"] = good
installed_todo = s.virtual.pop(TODO_PATH)
scr = stock_create(); relayout(scr)
ok("Together\nslot 6 empty\nor damaged" in labels_of(scr) and s.live == base, "slot 6 empty: 'To-do not installed', no memory held")
squared(scr); shot(scr, "watch-todotile-not-installed.png"); s.opens.clear(); tap(scr, 128, 200); ok(s.opens == [], "tap on the message opens nothing")
stock_leave(scr); ok(s.live == base, "heap clean after leaving the empty tile")
damaged = bytearray(installed_todo); damaged[100] ^= 0xff; s.virtual[TODO_PATH] = bytes(damaged)
scr = stock_create(); relayout(scr); ok("Together\nslot 6 empty\nor damaged" in labels_of(scr) and s.live == base, "damaged To-do file (CRC mismatch): same message, no leak"); stock_leave(scr)
s.virtual[TODO_PATH] = installed_todo
ok(s.live == base, "To-do restored; heap clean")

# ---- 18. both tiles selected: ids = [World Clock 0x12, Together 0xd], built in carousel positions 0 and 1
select([TILE_ID, TODO_ID]); s.opens.clear(); s.logs.clear(); s.sav = None
scrA = stock_create(0); ok(e.u8(STATE + 0x22) == TILE_ID and e.u8(STATE + 0x2c) == 0, "position 0 (window 0x52) built tile 0x12")
scrB = stock_create(1); ok(e.u8(STATE + 0x22) == TODO_ID and e.u8(STATE + 0x2c) == 1, "position 1 (window 0x53) built tile 0xd")
ok(sorted(n for n in s.live.values() if n == 12) == [12, 12] and scrA != scrB, "two TileHost blocks, two screens")
relayout(scrA); relayout(scrB)
ok(has(scrA, "Kitchen", "Living room") and "Compras" not in vtexts(scrA), "position 0 shows Home controls")
ok(has(scrB, "Compras", "Work") and "Kitchen" not in vtexts(scrB), "position 1 shows To-do")
s.linked = 1; s.notices = [(70009, 40, "dev.fit3.home", "Fit3 Home Control", "Control lights")]; s.sent.clear()
bsA = {labels_of(b)[0]: b for b in grid_kids(scrA) if not flags(b) & FL_HIDDEN and any(n in labels_of(b) for n in NAMES)}
tap(scrA, *center(bsA["Kitchen"])); ok(len(s.sent) == 1 and is_ble(s.sent[0], 1), "both alive: Kitchen button of the Home tile works: %s" % s.sent)
pump(41_000)
tap_row(scrB, "Compras"); tap_item(scrB, "Leite"); tap_item(scrB, "Pão integral"); ok(bytes(s.sav) == GOLDEN_SAV, "both alive: the To-do tile saves exactly the golden marks file")
ok(s.opens == [], "no wm_open from any tap on a control")
# background taps with the stock descriptor values restored: each position opens ITS OWN tile's window (state +0x2c selects the descriptor), so tile_event_cb reads the right one
e.write(DESC + 0x14, struct.pack("<h", 0x2b)); e.w32(DESC + 0x18, 0x176f); e.write(TODO_DESC + 0x14, struct.pack("<h", 0x28)); e.w32(TODO_DESC + 0x18, 2)
s.opens.clear(); e.write(STATE + 0x2c, bytes([0])); tap(scrA, 128, 10); r1 = list(s.opens)
s.opens.clear(); e.write(STATE + 0x2c, bytes([1])); tap(scrB, *bg_point(scrB)); r2 = list(s.opens)
ok(r1 == [(2, 0x2b, 0x176f, 0xf)] and r2 == [(2, 0x28, 2, 0xf)], "control: background tap at position 0 would open window 0x2b, at position 1 window 0x28: %s / %s" % (r1, r2))
e.write(DESC + 0x14, struct.pack("<h", -1)); e.w32(DESC + 0x18, 0); e.write(TODO_DESC + 0x14, struct.pack("<h", -1)); e.w32(TODO_DESC + 0x18, 0)
s.opens.clear(); e.write(STATE + 0x2c, bytes([0])); tap(scrA, 128, 10); e.write(STATE + 0x2c, bytes([1])); tap(scrB, *bg_point(scrB))
ok(s.opens == [], "patched descriptors: background taps at both positions open nothing")
stock_leave(scrA, 0); ok(len(s.live) > 0 and sum(1 for n in s.live.values() if n == 12) == 1, "leave position 0 first: Home tile freed, To-do tile still alive")
tap(scrB, *HEADER_TAP); relayout(scrB); tap_row(scrB, "Work"); ok(has(scrB, "Work", "Send report"), "the To-do tile still works after its neighbour was left")
stock_leave(scrB, 1); ok(s.live == base and not s.double_free, "leave position 1: heap back to baseline")
scrA = stock_create(0); scrB = stock_create(1); relayout(scrA); relayout(scrB)
stock_leave(scrB, 1); stock_leave(scrA, 0); ok(s.live == base and not s.double_free, "built again, left in the other order (1 then 0): heap back to baseline")
for i in range(3):
    scrA = stock_create(0); scrB = stock_create(1); tap_row(scrB, "Compras"); stock_leave(scrA, 0); stock_leave(scrB, 1)
ok(s.live == base and not s.double_free, "3 more two-tile cycles: heap back to baseline, %d app_malloc calls in total" % s.allocs)
# one app missing must not hurt the other tile
home_file = s.virtual.pop(HOME_PATH)
scrA = stock_create(0); scrB = stock_create(1); relayout(scrA); relayout(scrB)
ok("World Clock\nslot 0 empty\nor damaged" in labels_of(scrA) and has(scrB, "Compras", "Work"), "slot 0 missing: the World Clock tile says so, the Together tile still shows the lists")
stock_leave(scrA, 0); stock_leave(scrB, 1); s.virtual[HOME_PATH] = home_file; ok(s.live == base, "heap clean")

# ---- 19. the Hub is unchanged for To-do: row in the Hub, window 0x10 with 0x100 + slot 6, NO tile header, header taps do nothing, back gesture goes items -> lists -> out
select([TILE_ID])
hub = e.call(0x2c1ecc64, 0, 0); rows = children(e, children(e, hub)[1]); rows_text = [labels_of(r) for r in rows]
ok(["To-do"] in rows_text and ["Home controls"] in rows_text, "Hub lists both installed apps: %s" % rows_text)
s.opens.clear(); row = rows[rows_text.index(["To-do"])]; send(row, 1); send(row, EV_CLICKED)
ok(s.opens and s.opens[-1][:3] == (2, 0x10, 0x100 + SLOTS["TILE_SLOT_TODO"]), "Hub row opens window 0x10 with 0x100 + 6: %s" % s.opens)
hrec = WIN_RAM + 0x10 * 0x30
app_scr = e.call(e.u32(hrec + 0x1c) & ~1, 0x100 + SLOTS["TILE_SLOT_TODO"]); e.w32(hrec + 0x10, app_scr)
relayout(app_scr)
ok(e.u32(app_scr + 0x10) != TILE_MARK and has(app_scr, "Compras", "Work"), "Hub-hosted To-do: screen user_data is the Hub's Win pointer, not the tile mark")
tap_row(app_scr, "Compras"); ok(has(app_scr, "Compras", "Leite") and "< Compras" not in vtexts(app_scr), "Hub-hosted items screen: plain 'Compras' header, no '< '")
s.opens.clear(); tap(app_scr, *HEADER_TAP); relayout(app_scr); ok(has(app_scr, "Compras", "Leite") and s.opens == [], "Hub-hosted: a tap on the header does NOT go back (unchanged behaviour)")
s.gest = DIR_RIGHT; s.consumed = 0; send(app_scr, EV_GESTURE); s.gest = 0; relayout(app_scr)
ok(has(app_scr, "Compras", "Work") and s.consumed == 1 and not any(o[0] == 3 for o in s.opens), "Hub back gesture: items -> lists (the Hub consumed it, did not leave)")
s.gest = DIR_RIGHT; send(app_scr, EV_GESTURE); s.gest = 0
ok(any(o[0] == 3 for o in s.opens), "Hub back gesture on the lists: leaves the app (wm_open op 3): %s" % s.opens[-1:])
s.poison_free = False; e.call(A["obj_del"], app_scr); e.call(A["obj_del"], hub); s.poison_free = True
ok(s.live == base and not s.double_free, "Hub and its hosted To-do leave the app heap clean")

# =====================================================================================================================================================================
# /user/tiles.cfg: which slot each of the five patched tiles hosts (world clock, together, stress, steps, food), read every time a tile is built
# =====================================================================================================================================================================
TILE_ORDER = (TILE_ID, TODO_ID, STRESS_ID, STEPS_ID, FOOD_ID)
NAME_OF = {TILE_ID: "World Clock", TODO_ID: "Together", STRESS_ID: "Stress", STEPS_ID: "Steps", FOOD_ID: "Food"}
def cfg_bytes(slots):
    body = b"TIL1" + bytes(slots); return body + struct.pack("<I", zlib.crc32(body))
def set_cfg(slots=None, raw=None):
    s.virtual.pop("/user/tiles.cfg", None)
    if raw is not None: s.virtual["/user/tiles.cfg"] = raw
    elif slots is not None: s.virtual["/user/tiles.cfg"] = cfg_bytes(slots)
def kind(scr):
    """what a tile screen shows: home / todo / ('none', name) / ('empty', name, slot)"""
    t = vtexts(scr); lab = labels_of(scr)
    if "Kitchen" in t and "Living room" in t: return "home"
    if "Compras" in t and "Work" in t: return "todo"
    if "No lists yet" in t or "Bad list file" in t: return "todo-nofile"
    for n in NAME_OF.values():
        if n + "\nno app assigned" in lab: return ("none", n)
        for sl in range(16):
            if n + "\nslot %d empty\nor damaged" % sl in lab: return ("empty", n, sl)
    return ("?", t)
def build_one(tid, expect, what):
    """a single tile of this id at position 0, created through the stock path; returns the screen (left alive)"""
    select([tid]); scr = stock_create(); relayout(scr)
    got = kind(scr); ok(got == expect, "%s: tile %#x shows %s (got %s)" % (what, tid, expect, got)); return scr
def interact(scr, k, what):
    """the app inside the tile works: Home controls toggle button, To-do list -> items -> toggle -> back"""
    if k == "home":
        bs = {labels_of(b)[0]: b for b in grid_kids(scr) if not flags(b) & FL_HIDDEN and any(n in labels_of(b) for n in NAMES)}
        s.linked = 1; s.notices = [(70009, 700 + len(passed), "dev.fit3.home", "Fit 3 Link", "")]; s.sent.clear()
        tap(scr, *center(bs["Pool"])); ok(len(s.sent) == 1, "%s: the Pool button sends" % what); pump(41_000)
    elif k == "todo":
        tap_row(scr, "Work"); ok(has(scr, "Work", "Send report"), "%s: list opens with the tile header" % what)
        e.call(A["event_send"], row_of(scr, "Show checked"), 7, 0, max_insns=200_000_000)
        tap_item(scr, "Send report"); ok(has(scr, "1/1 done"), "%s: item toggles" % what)
        tap_item(scr, "Send report"); tap(scr, *HEADER_TAP); relayout(scr); ok(has(scr, "Compras", "Work"), "%s: header tap goes back" % what)
def bg_tap_opens_nothing(scr, what):
    s.opens.clear(); s.logs.clear(); tap(scr, *bg_point(scr)); ok(s.opens == [], "%s: a tap outside the controls opens nothing" % what)

# ---- 20. cfg missing: the defaults (World Clock -> slot 0, Together -> slot 6, Stress/Steps/Food -> none)
set_cfg(); s.opens.clear()
scr = build_one(TILE_ID, "home", "no cfg"); stock_leave(scr); ok(s.live == base, "no cfg: heap clean")
scr = build_one(TODO_ID, "todo", "no cfg"); stock_leave(scr); ok(s.live == base, "no cfg: heap clean")
for tid in (STRESS_ID, STEPS_ID, FOOD_ID):
    scr = build_one(tid, ("none", NAME_OF[tid]), "no cfg"); ok(s.live == base and len(children(e, scr)) == 1, "'%s no app assigned' holds no memory and no sentinel" % NAME_OF[tid])
    bg_tap_opens_nothing(scr, "none-state"); squared(scr)
    if tid == STRESS_ID: shot(scr, "watch-tile-none.png")
    stock_leave(scr); ok(s.live == base and not s.double_free, "left: heap clean")

# ---- 21. a valid cfg assigns To-do / Home controls to the other tiles
GOOD = [0, 6, 6, 0, 255]                                   # world clock -> a00, together -> a06, stress -> a06 (To-do), steps -> a00 (Home controls), food -> none
set_cfg(GOOD)
for tid, want in ((TILE_ID, "home"), (TODO_ID, "todo"), (STRESS_ID, "todo"), (STEPS_ID, "home"), (FOOD_ID, ("none", "Food"))):
    scr = build_one(tid, want, "cfg %s" % bytes(GOOD).hex()); interact(scr, want if isinstance(want, str) else None, NAME_OF[tid])
    if tid == STRESS_ID: squared(scr); shot(scr, "watch-tile-stress-todo.png")
    if tid == STEPS_ID: shot(scr, "watch-tile-steps-home.png")
    if isinstance(want, str): ok(e.u32(scr + 0x10) == TILE_MARK, "%s: screen carries the tile mark" % NAME_OF[tid])
    stock_leave(scr); ok(s.live == base and not s.double_free, "%s left: heap clean" % NAME_OF[tid])
# the descriptors of the new tiles read window 0xffff and param 0 (tap outside a control)
for tid, ix in ((STRESS_ID, STRESS_INDEX), (STEPS_ID, STEPS_INDEX), (FOOD_ID, FOOD_INDEX)):
    scr = build_one(tid, {STRESS_ID: "todo", STEPS_ID: "home", FOOD_ID: ("none", "Food")}[tid], "descriptor probe")
    d = TILE_RAM + 0x1c * ix; sub = bg_point(scr, 126 if tid == STEPS_ID else 128)
    s.logs.clear(); s.opens.clear(); tap(scr, *sub)
    ok(s.opens == [] and any(x[1] == 0xffffffff and x[2] == 0 for x in s.logs), "%s: tile_event_cb read window 0xffff / param 0 from descriptor %d and opened nothing" % (NAME_OF[tid], ix))
    stock = {STRESS_ID: (0x13, 0), STEPS_ID: (0x32, 0), FOOD_ID: (0x27, 0)}[tid]
    e.write(d + 0x14, struct.pack("<h", stock[0])); e.w32(d + 0x18, stock[1]); s.opens.clear(); tap(scr, *sub)
    ok(s.opens == [(2, stock[0], stock[1], 0xf)], "%s: control: with the stock window %#x the same tap would open it: %s" % (NAME_OF[tid], stock[0], s.opens))
    e.write(d + 0x14, struct.pack("<h", -1)); e.w32(d + 0x18, 0); stock_leave(scr); ok(s.live == base, "heap clean")

# ---- 22. all five tiles in one carousel, positions 0..4 (windows 0x52..0x56), each through the stock window creation path
select(list(TILE_ORDER)); s.opens.clear(); s.sav = None
scrs = [stock_create(p) for p in range(5)]
for p, tid in enumerate(TILE_ORDER): relayout(scrs[p]); ok(e.u8(STATE + 0x2c) == 4 and kind(scrs[p]) == ["home", "todo", "todo", "home", ("none", "Food")][p], "position %d (window %#x) built tile %#x: %s" % (p, 0x52 + p, tid, kind(scrs[p])))
ok(len(set(scrs)) == 5 and len([n for n in s.live.values() if n == 12]) == 4, "five screens, four TileHost blocks (the 'none' tile holds nothing): live blocks %d" % len(s.live))
interact(scrs[0], "home", "pos 0"); interact(scrs[1], "todo", "pos 1"); interact(scrs[2], "todo", "pos 2"); interact(scrs[3], "home", "pos 3")
tap_row(scrs[1], "Compras"); tap_item(scrs[1], "Leite"); tap_item(scrs[1], "Pão integral"); ok(bytes(s.sav) == GOLDEN_SAV, "both To-do instances alive: position 1 saves exactly the golden marks file")
ok(s.opens == [], "no wm_open from any tap on a control in any position")
for p in (2, 0, 4, 1, 3): stock_leave(scrs[p], p)
ok(s.live == base and not s.double_free, "left in the order 2, 0, 4, 1, 3: heap back to baseline")
scrs = [stock_create(p) for p in range(5)]
for p in (4, 3, 2, 1, 0): stock_leave(scrs[p], p)
ok(s.live == base and not s.double_free, "built again and left 4..0: heap back to baseline")
for i in range(6):
    scrs = [stock_create(p) for p in range(5)]
    for p in range(5): relayout(scrs[p])
    interact(scrs[1 + i % 2], "todo", "cycle %d" % i); interact(scrs[0], "home", "cycle %d" % i)
    for p in ((0, 1, 2, 3, 4) if i % 2 == 0 else (3, 1, 4, 0, 2)): stock_leave(scrs[p], p)
    assert s.live == base and not s.double_free, (i, s.live)
ok(s.live == base and not s.double_free, "6 create/use/delete cycles of all five tiles: app heap back to baseline each time (poisoned on alloc and free), %d app_malloc calls in total" % s.allocs)

# ---- 23. the framework's in-place tile switch (0x2c17e6ac) between hosting tiles and a 'none' tile
select([STRESS_ID]); scr = stock_create(); relayout(scr); ok(kind(scr) == "todo", "stress tile hosts To-do")
e.call(0x2c17e6ac, STRESS_ID, TILE_ID); relayout(scr); ok(kind(scr) == "home" and len([n for n in s.live.values() if n == 12]) == 1, "switch Stress(To-do) -> World Clock(Home controls): To-do destroyed, Home built")
e.call(0x2c17e6ac, TILE_ID, FOOD_ID); relayout(scr); ok(kind(scr) == ("none", "Food") and s.live == base, "switch -> Food (none): Home destroyed, heap clean, message shown")
e.call(0x2c17e6ac, FOOD_ID, STEPS_ID); relayout(scr); ok(kind(scr) == "home", "switch -> Steps (Home controls)")
e.call(0x2c17e6ac, STEPS_ID, TODO_ID); relayout(scr); ok(kind(scr) == "todo", "switch -> Together (To-do)")
stock_leave(scr); ok(s.live == base and not s.double_free, "heap clean after the switches")

# ---- 24. unusable cfg files: everything falls back to the defaults
def defaults_hold(what):
    a = build_one(TILE_ID, "home", what); stock_leave(a); b = build_one(TODO_ID, "todo", what); stock_leave(b)
    c = build_one(STRESS_ID, ("none", "Stress"), what); stock_leave(c); ok(s.live == base, "%s: defaults used (World Clock -> Home controls, Together -> To-do, Stress none), heap clean" % what)
good = cfg_bytes(GOOD)
for what, raw in (("bad magic", b"TIL2" + good[4:]), ("bad CRC", good[:12] + bytes([good[12] ^ 1])), ("slot byte 16", cfg_bytes([0, 6, 16, 0, 255])), ("slot byte 0x80", cfg_bytes([0, 6, 0x80, 0, 255])),
                  ("World Clock original is unsupported", cfg_bytes([0xfe, 6, 255, 255, 255])),
                  ("short (12 bytes)", good[:12]), ("empty file", b""), ("long (14 bytes)", good + b"\0"), ("garbage", bytes(range(40)))):
    set_cfg(raw=raw); defaults_hold("cfg " + what)
set_cfg(GOOD); s.fail_read.add("/user/tiles.cfg"); defaults_hold("cfg read error"); s.fail_read.clear()
set_cfg(GOOD); scr = build_one(STRESS_ID, "todo", "after the broken ones: the valid cfg is read again"); stock_leave(scr)

# ---- 25. slot empty, damaged app, explicit none
set_cfg([0, 6, 9, 0, 255]); scr = build_one(STRESS_ID, ("empty", "Stress", 9), "slot 9 empty"); ok(s.live == base, "no memory held"); squared(scr); shot(scr, "watch-tile-slot-empty.png")
s.opens.clear(); tap(scr, 128, 200); ok(s.opens == [], "tap on the message opens nothing"); stock_leave(scr); ok(s.live == base, "heap clean")
junk = bytearray(TODO_APP); junk[100] ^= 0xff; s.virtual["/user/hub/a09.f3x"] = bytes(junk); scr = build_one(STRESS_ID, ("empty", "Stress", 9), "slot 9 holds a damaged .f3x"); ok(s.live == base, "no leak (inst_load freed its block)"); stock_leave(scr)
del s.virtual["/user/hub/a09.f3x"]
set_cfg([0xff, 0xff, 0xff, 0xff, 0xff])
for tid in TILE_ORDER:
    scr = build_one(tid, ("none", NAME_OF[tid]), "all none (apps are installed in slots 0 and 6)"); ok(s.live == base, "nothing held"); stock_leave(scr)
set_cfg([15, 6, 6, 6, 6]); scr = build_one(TILE_ID, ("empty", "World Clock", 15), "slot 15 empty"); stock_leave(scr)
set_cfg([6, 0, 0, 6, 0]); scr1 = build_one(TILE_ID, "todo", "swapped: World Clock hosts To-do"); stock_leave(scr1); scr1 = build_one(TODO_ID, "home", "swapped: Together hosts Home controls"); stock_leave(scr1)
ok(s.live == base and not s.double_free, "swapped assignments work, heap clean")
set_cfg()

# ---- 26. the carousel's page dots: every hosted app leaves them a clear band at the top
# Right after a swipe the window's enter event builds the page indicator: FUN_2c227218(bg colour 0, count, current, LV_ALIGN_TOP_MID, x 0, y 2, bg opa 0) on the display's top layer
# (docs/tiles-feasibility.md, "Page indicator"); it disappears again a moment later, so a static screenshot taken at the wrong time does not show it. The harness runs that real builder over each
# hosted app to read where the dots land, deletes it with the firmware's own delete (0x2c227390), and checks the app's rendered pixels: nothing but black in the dots' band and DOT_GAP px around it.
# The harness does not paint the top layer (no theme: plain objects have no background), so watch-tile-dots-*.png paint the dots from the measured coordinates onto the app's frame (a composite).
IND_BUILD, IND_DEL, DOT_GAP = 0x2c227218, 0x2c227390, 3
SETS_APP, LEVEL_APP = (ROOT / "build/watch/sets_timer.f3x").read_bytes(), (ROOT / "build/watch/level.f3x").read_bytes()
s.virtual["/user/hub/a01.f3x"] = SETS_APP; s.virtual["/user/hub/a02.f3x"] = LEVEL_APP
def indicator(scr, count=5, current=2):
    """the real indicator builder over a loaded tile screen: (box of the indicator, [dot boxes]); removed again afterwards"""
    s.show(scr); top = e.call(0x2c275b66, e.call(0x2c2893fc)); n0 = len(children(e, top))
    e.call(IND_BUILD, 0, count, current, 2, 0, 2, 0, max_insns=400_000_000); e.call(A["update_layout"], top)
    ind = children(e, top)[-1]; box, dots = coords(ind), [coords(c) for c in children(e, ind)]
    e.call(IND_DEL); assert len(children(e, top)) == n0, "the firmware's delete removed the indicator"
    return box, dots
def first_ink(x1, x2, y_to):
    """the first row (0..y_to) holding a non-black pixel between x1 and x2 in the last frame, or None"""
    for y in range(0, y_to + 1):
        if any(s.fb[(y * 256 + x) * 2] | s.fb[(y * 256 + x) * 2 + 1] for x in range(max(0, x1), min(255, x2) + 1)): return y
    return None
ARTIFACT_ROWS = 3
def _rgb(v): return (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
def noise_row(x1, x2, y):
    """the renderer's scanline artifact (docs/watch-emulator.md): saturated multicolour noise, at the top of the screen and sometimes at the top edge of an opaque box. The apps draw only
    grey or white text in the dots' band, so a row with 3 or more distinct strongly coloured pixels is the artifact"""
    px = {_rgb(s.fb[(y * 256 + x) * 2] | s.fb[(y * 256 + x) * 2 + 1] << 8) for x in range(max(0, x1), min(255, x2) + 1)}
    return len({c for c in px if max(c) - min(c) > 64}) >= 3
def first_ink_row(x1, x2, y): return any(s.fb[(y * 256 + x) * 2] | s.fb[(y * 256 + x) * 2 + 1] for x in range(max(0, x1), min(255, x2) + 1)) and not noise_row(x1, x2, y)
def dots_png(name, dots, current_box):
    from PIL import Image, ImageDraw
    im = Image.open(output / name).convert("RGB"); d = ImageDraw.Draw(im)
    for b in dots:
        if b[2] < b[0]: continue                                     # the image child (the face icon, resource "1033") has no size in the harness
        d.ellipse(b, fill=(255, 255, 255) if b == current_box else (132, 132, 132))
    out = name.replace(".png", "-dots.png"); im.save(output / out); print("Captured", out, "(composite: page dots painted from the firmware's coordinates)", flush=True)
DOTS = {}
def dots_clear(scr, what, name):
    box, dots = indicator(scr)
    big = [b for b in dots if b[2] - b[0] + 1 == 12]
    ok(box[1] == 2 and abs((box[0] + box[2]) / 2 - 127.5) <= 1 and len(big) == 1 and all(b[1] >= box[1] and b[3] <= box[3] for b in dots if b[2] >= b[0]),
       "%s: the firmware's page indicator sits top-mid from y 2: box %s, dots %s" % (what, box, dots))
    x1, x2, y2 = box[0] - DOT_GAP, box[2] + DOT_GAP, box[3] + DOT_GAP
    # control: with the app frame hidden only the renderer's top scanline artifact (docs/watch-emulator.md) is drawn, in rows 0..ARTIFACT_ROWS-1 and nowhere else in the band
    fr = frame_of(scr); e.call(A["add_flag"], fr, FL_HIDDEN); shot(scr, "watch-tile-dots-control.png"); e.call(A["clear_flag"], fr, FL_HIDDEN)
    yc = first_ink(x1, x2, y2); yc_low = next((y for y in range(0, y2 + 1) if first_ink_row(x1, x2, y)), None)
    ok(yc is None or (yc < ARTIFACT_ROWS and yc_low is None and all(noise_row(x1, x2, y) for y in range(yc, ARTIFACT_ROWS) if first_ink(x1, x2, y) == y)),
       "%s control (app hidden): the only ink in the band is the renderer's noise rows at the top (first ink %s, non-noise ink %s)" % (what, yc, yc_low))
    shot(scr, name); y = next((r for r in range(0, 121) if first_ink_row(x1, x2, r)), None)
    ok(y is not None and y > y2, "%s: no app pixel in the page dots' band (x %d..%d, rows 0..%d, renderer noise rows excluded); the app's first ink there is row %s" % (what, x1, x2, y2, y))
    DOTS[what] = {"indicator": box, "dots": dots, "first_ink_row_under_dots": y, "gap_px": y - box[3] - 1}
    dots_png(name, dots, big[0])
set_cfg([0, 6, 2, 1, 255])                                          # world clock -> Home controls, together -> To-do, stress -> Level (a02), steps -> Sets timer (a01)
s.linked = 0
scr = build_one(TILE_ID, "home", "page dots"); dots_clear(scr, "Home controls", "watch-tile-dots-home.png")
_rows = [coords(b) for b in grid_kids(scr) if any(n in labels_of(b) for n in NAMES)]
_shown = [b for b in _rows if b[1] < 402]
ok(len(_rows) == 8 and len(_shown) == 6 and max(b[3] for b in _shown) <= 401 - 3 and min(b[1] for b in _rows) > DOTS["Home controls"]["indicator"][3], "Home controls: the grid scrolls; its first three rows (6 buttons) lie inside the 382 px frame, ending at screen y %d, the 4th row starts below the display" % max(b[3] for b in _shown))
_box = DOTS["Home controls"]["indicator"]; e.call(A["set_pos"], frame_of(scr), 0, 0); shot(scr, "watch-tile-dots-home-unshifted.png")
_y = next((r for r in range(0, 121) if first_ink_row(_box[0] - DOT_GAP, _box[2] + DOT_GAP, r)), None)
ok(_y is not None and _y <= _box[3] + DOT_GAP, "control: with the frame moved back to y 0 (the layout before the fix) the same check finds app ink in the dots' band, row %s" % _y)
DOTS["Home controls (frame at y 0, before the fix)"] = {"first_ink_row_under_dots": _y}
dots_png("watch-tile-dots-home-unshifted.png", DOTS["Home controls"]["dots"], [b for b in DOTS["Home controls"]["dots"] if b[2] - b[0] + 1 == 12][0])
stock_leave(scr)
scr = build_one(TODO_ID, "todo", "page dots"); squared(scr); dots_clear(scr, "To-do lists", "watch-tile-dots-todo.png")
tap_row(scr, "Compras"); ok(has(scr, "Compras", "Leite"), "To-do items screen"); squared(scr); dots_clear(scr, "To-do items", "watch-tile-dots-todo-items.png")
stock_leave(scr)
select([STRESS_ID]); scr = stock_create(); relayout(scr); ok(has(scr, "Level", "Hold", "Calib"), "Stress tile hosts Level (slot 2)"); squared(scr); dots_clear(scr, "Level", "watch-tile-dots-level.png")
lb = [coords(o) for o in vis_tree(scr) if e.u32(o) != A["label_class"] and labels_of(o)[:1] in (["Hold"], ["Calib"])]
ok(lb and max(b[3] for b in lb) <= 401 - 3, "Level: Hold and Calib end inside the 382 px frame (%s)" % lb)
_lv_cfg = [o for o in children(e, frame_of(scr)) if coords(o)[2] - coords(o)[0] == 255 and coords(o)[1] == TOP_PAD and labels_of(o)[:1] == ["Settings"]]
ok(len(_lv_cfg) == 1 and coords(_lv_cfg[0])[3] == 401, "Level: the settings panel fills the frame exactly (%s)" % [coords(o) for o in _lv_cfg])
_lv_back = [coords(o) for o in subtree(_lv_cfg[0]) if e.u32(o) != A["label_class"] and labels_of(o)[:1] == ["Back"]]
ok(_lv_back and _lv_back[0][3] <= 401 - 3 and all(coords(o)[3] <= 401 for o in subtree(_lv_cfg[0])), "Level settings: Back ends inside the frame (%s), nothing of the panel below the screen" % _lv_back)
def _running_tick(em): s.tick += 1; return s.tick                  # level_destroy waits 30 ms on lv_tick_get(); on the band the clock runs, in the harness it moves only when advanced
e.hook(0x2c288ef4, _running_tick); stock_leave(scr); e.hook(0x2c288ef4, lambda em: s.tick)
select([STEPS_ID]); scr = stock_create(); relayout(scr); ok(has(scr, "Sets timer", "Series", "Start"), "Steps tile hosts Sets timer (slot 1)"); squared(scr); dots_clear(scr, "Sets timer", "watch-tile-dots-sets.png")
st_b = [coords(o) for o in vis_tree(scr) if e.u32(o) != A["label_class"] and labels_of(o)[:1] == ["Start"]]
ok(st_b and max(b[3] for b in st_b) <= 401 - 3, "Sets timer: Start ends inside the 382 px frame (%s)" % st_b)
stock_leave(scr)
ok(s.live == base and not s.double_free, "page-dot checks left the app heap clean")
del s.virtual["/user/hub/a01.f3x"], s.virtual["/user/hub/a02.f3x"]; set_cfg()


# ---- 27. swipe back in a tile (watch/tile_app.h tile_swipe_back, docs/tiles-feasibility.md "Swipe back in a tile")
# Unlike sections 1-26, the touch input here runs through the REAL firmware: the stock touch input device is registered with its own init (touch_indev_init 0x2c26a384), and each input
# sample is processed by LVGL's real read timer callback (0x2c279858) -> pointer processing (0x2c279464 pressed / 0x2c27911c released): real hit test, real scroll-object search
# (0x2c27dedc), real gesture detection, and the window manager's real edge-gesture code (0x2c22664c) and drag handler (0x2c2261f8) against its real state block (0x200fd404) with the
# real current window record (position window 0x52) and its real event function (neighbour table, query 6). Python stands in only for: the touch controller (the read_cb
# 0x2c26a2a4 returns the scripted point; the press-start record 0x2010d12c is written as the touch driver would), the start of the slide itself (0x2c226168: recorded, returns 0 = "not
# started", so no neighbour window is built and the manager returns to idle) and the snapshot renderer before it (0x2c224374: graphics engine, not modelled). The WM state block is not
# initialised by the harness boot: the fields the drag path reads are set to the values the band runs with (inferred, docs: idle, swipes on, edge gestures on, no hand-off).
WM, TOUCH_START = 0x200fd404, 0x2010d12c
TOUCH_INIT, TOUCH_READ, INDEV_READ_TIMER, TOUCH_DRV, SLIDE_START, SLIDE_SNAPSHOT = 0x2c26a384, 0x2c26a2a4, 0x2c279858, 0x2013187c, 0x2c226168, 0x2c224374
touch = {"x": 0, "y": 0, "down": 0}
def _touch_read(em):
    d = em.arg(1); e.w32(d, touch["x"]); e.w32(d + 4, touch["y"]); e.write(d + 0x18, bytes([touch["down"], 0])); return 0
e.hook(TOUCH_READ, _touch_read)
slides = []
slide_at = []
e.hook(SLIDE_START, lambda em: slides.append((em.arg(0) & 0xff, em.arg(1) & 0xffff)) or slide_at.append((e.i32(indev + 4 + 0x44), e.i32(indev + 4 + 0x48))) or 0)
e.hook(SLIDE_SNAPSHOT, lambda em: 0)
def _memset(em):                                                   # 0x2c2bd8f8 is a veneer into the boot ROM's memset (0x2c2b6c), which the model does not have (it would "return 0" without writing):
    d, v, n = em.arg(0), em.arg(1) & 0xff, em.arg(2); e.write(d, bytes([v]) * n); return d          # the drag handler passes its return value to the window's query 6 as the table pointer
e.hook(0x2c2bd8f8, _memset)
INDEV_ACT = 0x20131944                                               # the toolkit's Screen replaces lv_indev_get_act (0x2c279240) by a fixed fake indev: while the real one runs, the real global is returned
e.hook(0x2c279240, lambda em: e.u32(INDEV_ACT) or 0x20000400)
s.real_gesture = True                                                # lv_indev_get_gesture_dir: the real indev's value (indev +0x78 >> 4), no longer the scripted one
e.call(TOUCH_INIT)
indev = e.u32(0x2013189c); ind_timer = e.u32(TOUCH_DRV + 0x14)
ok(indev and e.u32(indev) == TOUCH_DRV and e.u8(TOUCH_DRV) == 1 and e.u32(ind_timer + 0xc) == indev, "the stock touch input device is registered (pointer type, its read timer holds it)")
def indev_on(on): e.write(indev + 5, bytes([e.u8(indev + 5) & ~4 if on else e.u8(indev + 5) | 4]))
indev_on(False)                                                      # outside a scripted touch the timer handler (pump/shot) leaves it alone
def wm_idle(cur_pos=0):
    for off, v in ((0, 0), (0x20, 0), (0x2a, 0), (0x2b, 1), (0x2c, 1), (0xe4, 0)): e.write(WM + off, bytes([v]))
    e.w32(WM + 0xc, recs(cur_pos))
_evlog = []
scroll_begin_at = []
s.observe(0x2c27d8fc, lambda r0, r1, r2: scroll_begin_at.append((e.i32(indev + 4 + 0x44), e.i32(indev + 4 + 0x48))) if r1 & 0xff == 9 and not r2 else None)
def read():
    s.tick += 10; e.call(INDEV_READ_TIMER, ind_timer, max_insns=400_000_000)
def drag(x, y, dx, dy, steps=10):
    """press at (x, y), move by (dx, dy) in `steps` input samples, release: every sample through the real indev processing"""
    slides.clear(); slide_at.clear(); scroll_begin_at.clear(); indev_on(True)
    e.w32(TOUCH_START + 4, x); e.w32(TOUCH_START + 8, y)
    touch.update(x=x, y=y, down=1); read()
    for k in range(1, steps + 1): touch.update(x=x + dx * k // steps, y=y + dy * k // steps); read()
    touch["down"] = 0; read(); indev_on(False)
    # the slide start is replaced by "not started", so the manager is idle again on the next sample and the handler fires once per sample past the threshold (on the band the first
    # start makes it busy): the result is the distinct slides, and slide_at[0] the accumulated drag at the first one
    print("DRAG", (x, y, dx, dy), "scroll begin at", scroll_begin_at, "slides", slides, "first at", slide_at[:1], "e8", hex(e.u8(WM + 0xe8)), flush=True)
    return sorted(set(slides))
def rtap(x, y): return drag(x, y, 0, 0, 1)
handoff = lambda: e.u8(WM + 0xe8)
RIGHT_TO, LEFT_TO = (1, 2), (1, 0x5e)                                # tile table of window 0x52 with one tile: a finger moving right -> the face (window 2), left -> window 0x5e

# control: Home controls (no tile_swipe_back): the real drag path slides on a right and a left drag that start on a button; nothing in the app runs
s.virtual["/user/hub/a02.f3x"] = LEVEL_APP
set_cfg([0, 6, 2, 255, 255]); wm_idle(); e.write(WM + 0xe8, b"\0")
scr = build_one(TILE_ID, "home", "swipe back"); s.show(scr)
kb = [b for b in grid_kids(scr) if "Kitchen" in labels_of(b)][0]; kx, ky = center(kb)
ok(flags(frame_of(scr)) & (1 << 4) == 0, "Home controls' frame is not scrollable (the app does not call tile_swipe_back)")
s.sent.clear()
ok(drag(kx, ky, 60, 0) == [RIGHT_TO] and len(slides) == 1 and slide_at[0][0] == 30 and s.sent == [], "control, Home controls: a right drag on a button starts the window manager's slide to the face at 30 px of drag (real drag handler, first at %s), the button does not fire" % slide_at[:1])
ok(drag(kx, ky, -60, 0) == [LEFT_TO], "control, Home controls: a left drag slides to the next position")
g0, y0 = s.gest_reads, coords(kb)[1]
ok(drag(kx, ky + 60, 0, -80) == [] and coords(kb)[1] < y0, "control, Home controls: a vertical drag starts no slide and scrolls the grid instead (Kitchen moved from screen y %d to %d; LVGL sends no gesture event for a scrolled drag: %d reads)" % (y0, coords(kb)[1], s.gest_reads - g0))
s.linked = 1; s.notices = [(70009, 900, "dev.fit3.home", "Fit 3 Link", "")]; s.sent.clear()
ok(rtap(kx, ky) == [] and len(s.sent) == 1, "control, Home controls: a real tap on the button still fires it")
pump(41_000); s.linked = 0; stock_leave(scr)

# Level in the Stress tile, with tile_swipe_back (a sensor hub that reports the accelerometer, as watch/capture_level.py, so Hold can start)
for _a in (0x2c0f036c, 0x2c0f03f0, 0x2c0f04a0): e.hook(_a, lambda em: 0)
e.w32(0x20109f08, 0x80000003)
select([STRESS_ID]); wm_idle(); e.write(WM + 0xe8, b"\0"); scr = stock_create(); relayout(scr); s.show(scr)
ok(has(scr, "Level", "Hold", "Calib"), "Stress tile hosts Level (slot 2)")
fr = frame_of(scr); probe = children(e, fr)[0]
ok(flags(fr) & (1 << 4) and not flags(fr) & ((1 << 5) | (1 << 6) | FL_CLICKABLE) and e.u8(e.u32(fr + 8) + 0x21) & 0xf == 1 and coords(probe) == (256, TOP_PAD, 256, TOP_PAD),
   "Level's frame: scrollable LEFT only, no elastic/momentum, not clickable; 1 px probe beyond the right edge %s (flags %#x)" % (coords(probe), flags(fr)))
lst = next(o for o in vis_tree(scr) if e.u32(o) != A["label_class"] and labels_of(o)[:1] == ["Set"])
card = hit(scr, 128, 120)
ok(card not in (0, fr, scr) and all(flags(o) & 0x300 == 0x300 for o in (card, lst)), "the bubble card and Set button chain scrolls to their parent (SCROLL_CHAIN_HOR|VER %#x %#x)" % (flags(card), flags(lst)))
cfgp = [o for o in children(e, fr) if labels_of(o)[:1] == ["Settings"]][0]
cfg_open = lambda: not flags(cfgp) & FL_HIDDEN
# 1. live screen, nothing to go back to: the right drag still slides (hand-off), left too
ok(drag(128, 120, 60, 0) == [RIGHT_TO] and not cfg_open() and handoff() & 3 == 3, "Level live: back() returns 0, the frame hands the drag to the window manager (wm +0xe8 = %#x) and it slides to the face as before" % handoff())
ok(drag(128, 120, -60, 0) == [LEFT_TO], "Level live: a left drag slides to the next position as before")
# 2. settings open: right drag closes them, no slide; left / vertical as before
ok(rtap(*center(lst)) == [] and cfg_open(), "a real tap on Set opens the settings panel (taps through the scrollable frame still click)")
ok(drag(128, 200, 60, 0) == [] and not cfg_open() and handoff() & 3 == 0, "settings open: a right drag closes them like level_back (no slide; the hand-off bits of the earlier drag are cleared, wm +0xe8 = %#x)" % handoff())
rtap(*center(lst)); ok(cfg_open(), "settings open again")
ok(drag(128, 200, 25, 0) == [] and not cfg_open() and scroll_begin_at and 10 <= scroll_begin_at[0][0] < 30, "settings open: a short right drag (25 px, under the 30 px slide threshold) already goes back: the frame takes the drag at LVGL's 10 px scroll limit (at %s)" % scroll_begin_at)
rtap(*center(lst))
ok(drag(128, 200, -60, 0) == [LEFT_TO] and cfg_open(), "settings open: a left drag slides to the next position, settings untouched")
g0 = s.gest_reads
ok(drag(128, 200, 0, -80) == [] and cfg_open() and e.u8(indev + 0x78) >> 4 == DIR_TOP and s.gest_reads == g0 + 1, "settings open: a vertical drag starts no slide, the real gesture reaches tile_event_cb as before")
ok(drag(128, 200, 8, 0, 2) == [] and cfg_open() and not scroll_begin_at, "settings open: 8 px of drift is not a swipe (under LVGL's 10 px scroll limit)")
bk = next(o for o in subtree(cfgp) if e.u32(o) != A["label_class"] and labels_of(o)[:1] == ["Back"])
ok(rtap(*center(bk)) == [] and not cfg_open(), "a real tap on the settings' Back pill closes them")
# 3. a hold in progress: the right drag cancels it (level_back), no slide
rtap(*center(lst)); rtap(*center(bk))
hold = next(o for o in vis_tree(scr) if e.u32(o) != A["label_class"] and labels_of(o)[:1] == ["Hold"])
rtap(*center(hold)); ok(has(scr, "Cancel"), "a real tap on Hold starts a hold (Cancel shown)")
ok(drag(128, 120, 60, 0) == [] and has(scr, "Hold"), "hold in progress: a right drag cancels it like level_back, no slide")
# 4. negative control: the same drag with the frame made non-scrollable slides even with the settings open (what the window manager does without the helper)
rtap(*center(lst)); e.call(A["clear_flag"], fr, 1 << 4)
ok(drag(128, 200, 60, 0) == [RIGHT_TO] and cfg_open(), "control: frame not scrollable -> the same right drag with settings open slides to the face, settings stay open")
e.call(A["add_flag"], fr, 1 << 4); rtap(*center(bk))
# 5. leaving the tile after a hand-off clears the hand-off bits the helper set
drag(128, 120, 60, 0); ok(handoff() & 3 == 3, "hand-off bits set by a live right drag")
e.hook(0x2c288ef4, _running_tick); stock_leave(scr); e.hook(0x2c288ef4, lambda em: s.tick)
ok(handoff() & 3 == 0 and s.live == base and not s.double_free, "Level left: the frame's DELETE cleared the hand-off bits it set (wm +0xe8 = %#x), heap clean" % handoff())

# To-do in the Together tile (the app calls tile_swipe_back): items -> lists on a right drag, the lists slide on
select([TODO_ID]); wm_idle(); e.write(WM + 0xe8, b"\0"); scr = stock_create(); relayout(scr); s.show(scr)
ok(has(scr, "Compras", "Work") and flags(frame_of(scr)) & (1 << 4), "Together tile hosts To-do, its frame is the scrollable swipe frame")
cx, cy = center(row_of(scr, "Compras"))
ok(rtap(cx, cy) == [] and has(scr, "Compras", "Leite"), "a real tap on the Compras row opens its items")
relayout(scr); lx, ly = center(row_of(scr, "Leite")); sav0 = s.sav and bytes(s.sav)
ok(drag(lx + 40, ly, 60, 0) == [] and has(scr, "Compras", "Work") and "< Compras" not in vtexts(scr) and (s.sav and bytes(s.sav)) == sav0,
   "To-do items: a right drag on an item goes back to the lists (todo_back), no slide, no toggle")
relayout(scr); cx, cy = center(row_of(scr, "Compras"))
ok(drag(cx, cy, 60, 0) == [RIGHT_TO] and has(scr, "Compras", "Work"), "To-do lists: a right drag slides to the face as before (hand-off)")
rtap(cx, cy); relayout(scr); lx, ly = center(row_of(scr, "Leite"))
ok(drag(lx + 40, ly, -60, 0) == [LEFT_TO] and has(scr, "Compras", "Leite"), "To-do items: a left drag slides to the next position, the items stay")
stock_leave(scr); ok(handoff() & 3 == 0 and s.live == base and not s.double_free, "To-do left: hand-off bits cleared, heap clean")
e.w32(0x20109f08, 0)
del s.virtual["/user/hub/a02.f3x"]; set_cfg(); s.real_gesture = False; wm_idle(); e.write(WM + 0xe8, b"\0")

# ---- 28. the carousel as a ring (watch/tile_wrap.c, docs/tiles-feasibility.md "Carousel as a ring")
# Same real touch path as section 27, with the real window records of the two end windows: notifications 0x1a and the add-tile page 0x5e.
def wrec(w): return WIN_RAM + 0x30 * w
def ev_ptr(w): return e.u32(wrec(w) + 0x24)
def at_window(w): wm_idle(); e.write(WM + 0xe8, b"\0"); e.w32(WM + 0xc, wrec(w))
NOTICE_W, ADD_W, FACE_W = 0x1a, 0x5e, 2
in_loader = lambda p: p >> 24 == 0x0c and p & 1 and 0x2c3a0524 <= ((p & ~1) | 0x20000000) < 0x2c3af920
ok(in_loader(ev_ptr(NOTICE_W)) and in_loader(ev_ptr(ADD_W)) and ev_ptr(FACE_W) == flash_u32(WIN_DATA + 0x30 * FACE_W + 0x24),
   "window 0x1a and 0x5e now call the loader's wrappers (%#x, %#x); the face (window 2) still has its stock event" % (ev_ptr(NOTICE_W), ev_ptr(ADD_W)))
STOCK_EV = {NOTICE_W: 0x0c1cf9f1, ADD_W: 0x0c17b0a9}                   # the stock event pointers (the patched image no longer holds them)
WRAP_EV = dict(ev_ptr_w for ev_ptr_w in ((NOTICE_W, ev_ptr(NOTICE_W)), (ADD_W, ev_ptr(ADD_W))))
ring_scr = build_one(TILE_ID, "home", "ring base"); s.show(ring_scr)      # the touch device hit-tests the shown screen: section 27 left a deleted one (the To-do tile), so a live one is shown first
STATE_PTR_ADD, GATE_NOTICE = 0x2011523c, 0x20116004
e.write(0x20115240, bytes(16)); e.w32(STATE_PTR_ADD, 0x20115240)           # the add page's state pointer is non-zero while its window exists (stock event returns at once without it)
def stock_ev(on):
    for w in (NOTICE_W, ADD_W): e.w32(wrec(w) + 0x24, STOCK_EV[w] if on else WRAP_EV[w])
for ids in ([TILE_ID], [TILE_ID, TODO_ID], list(range(12))):
    select(ids); n = len(ids); last = 0x51 + n
    at_window(ADD_W)
    ok(drag(128, 200, 60, 0) == [(1, last)], "add page, %d tile(s): a right swipe still goes to the last tile (window %#x)" % (n, last))
    ok(drag(128, 200, -60, 0) == [(1, NOTICE_W)], "add page, %d tile(s): a LEFT swipe now goes to notifications (window 0x1a), mode 1 as the tile windows" % n)
    at_window(NOTICE_W)
    ok(drag(128, 200, 60, 0) == [(1, ADD_W)], "notifications, %d tile(s): a RIGHT swipe now goes to the add-tile page (window 0x5e)" % n)
    ok(drag(128, 200, -60, 0) == [(3, FACE_W)], "notifications, %d tile(s): a left swipe still goes to the face (back target, mode 3)" % n)
select([TILE_ID])
# (the face, window 2, is left out of the drag checks: its stock event runs unmodelled code on query 6; the window keeps its stock event pointer, checked above)
at_window(POS0)
ok(drag(128, 200, 60, 0) == [(1, FACE_W)], "first tile: a right swipe goes to the face, unchanged")
# the stock gate: while the notification window reports "no swipes" (flags 0) the wrappers add nothing
at_window(NOTICE_W); e.write(GATE_NOTICE, b"\1")
ok(drag(128, 200, 60, 0) == [] and drag(128, 200, -60, 0) == [], "notifications with the stock swipe gate closed: no swipe either way, the wrapper adds nothing")
e.write(GATE_NOTICE, b"\0")
# control: the stock event functions back in the records -> no ring (proves the checks above see the wrappers)
stock_ev(True)
at_window(NOTICE_W); ok(drag(128, 200, 60, 0) == [(2, 0xffff)], "control, stock notifications window: a right swipe asks for window 0xffff = nowhere (the real slide start refuses it)")
at_window(ADD_W); ok(drag(128, 200, -60, 0) == [(1, 0xffff)] and drag(128, 200, 60, 0) == [(1, 0x52)], "control, stock add page: a left swipe asks for window 0xffff = nowhere, right still goes to the last tile")
stock_ev(False)
# the wrapper only edits the table of query 6: other queries return what the stock function returns
at_window(ADD_W); sink = 0x20115280
for evkind in (7, 8):
    got = e.call(ev_ptr(ADD_W) & ~1 | 0x20000000, 0, evkind, sink); ref = e.call(STOCK_EV[ADD_W] & ~1 | 0x20000000, 0, evkind, sink)
    ok(got == ref, "event kind %d returns the stock value %#x through the wrapper" % (evkind, got))
wm_idle(); e.write(WM + 0xe8, b"\0"); stock_leave(ring_scr)

# ---- 29. Original-mode dispatch with stock implementation calls instrumented.
# These hooks validate the dispatch/latching and the real window-record callback,
# not the stock tile implementations (their services are not modelled here).
if int(re.search(r"^#define\s+TILE_ORIGINAL_SUPPORTED\s+(\d+)", CFGH, re.M).group(1)):
    originals = [
        (TODO_ID, TODO_INDEX, 1, 0x2c1f1bf4, 0, 0x2c1f28a4, 0x28, 2),
        (STRESS_ID, STRESS_INDEX, 2, 0x2c1ca2f4, 0x2c1ca3e0, 0x2c1ca3b0, 0x13, 0),
        (STEPS_ID, STEPS_INDEX, 3, 0x2c1849ac, 0, 0x2c18440c, 0x32, 0),
        (FOOD_ID, FOOD_INDEX, 4, 0x2c1ed850, 0, 0x2c1ed938, 0x27, 0),
    ]
    original_calls = []
    for _tid, _ix, _ci, _create, _event, _leave, _win, _param in originals:
        for _addr, _kind in ((_create, "create"), (_event, "event"), (_leave, "leave")):
            if _addr:
                e.hook(_addr, lambda em, tid=_tid, kind=_kind: original_calls.append((tid, kind, tuple(em.arg(i) for i in range(3)))) or 0)
    for tid, ix, ci, create, event, leave, win, param in originals:
        choices = [0xff] * 5; choices[ci] = 0xfe; set_cfg(choices); select([tid]); original_calls.clear()
        scr = stock_create(); desc = TILE_RAM + ix * 0x1c
        ok(any(c[:2] == (tid, "create") for c in original_calls), "original %#x calls its stock create" % tid)
        ok(e.u32(desc+8) == (event - 0x20000000 | 1 if event else 0) and e.u32(desc+0x10) == (leave - 0x20000000 | 1)
           and e.u16(desc+0x14) == win and e.u32(desc+0x18) == param, "original %#x restores event, leave and tap fields" % tid)
        set_cfg([0xff] * 5)  # an active instance must not change mode until next create
        s.opens.clear(); send(scr, EV_PRESSED); send(scr, EV_SHORT_CLICKED)
        ok(s.opens == [(2, win, param, 15)], "original %#x keeps its tap target after config changes" % tid)
        e.call(0x2c17efa8, 0, 0, 1, 0)
        e.call(fn(0x2c)); e.w32(rec + 0x10, 0); e.call(A["obj_del"], scr)
        ok(sum(c[:2] == (tid, "leave") for c in original_calls) == 1, "original %#x real window destroy callback calls stock leave once" % tid)
        scr = stock_create()
        ok(e.u32(desc+8) == 0 and e.u32(desc+0x10) == 0 and e.u16(desc+0x14) == 0xffff,
           "original %#x next creation latches the new none choice" % tid)
        stock_leave(scr)
    set_cfg([0xff, 0xfe, 0xfe, 0xff, 0xff]); select([TODO_ID, STRESS_ID]); original_calls.clear()
    a = stock_create(0); b = stock_create(1)
    ok(any(c[:2] == (TODO_ID, "create") for c in original_calls) and any(c[:2] == (STRESS_ID, "create") for c in original_calls),
       "two different original tiles can be created as neighboring windows")
    e.call(fn(0x2c, 0)); e.call(fn(0x2c, 1))
    e.w32(recs(0)+0x10, 0); e.w32(recs(1)+0x10, 0); e.call(A["obj_del"], a); e.call(A["obj_del"], b)
    ok(sum(c[:2] == (TODO_ID, "leave") for c in original_calls) == 1 and sum(c[:2] == (STRESS_ID, "leave") for c in original_calls) == 1,
       "each neighboring original calls its own leave once")
    set_cfg(); select([TILE_ID])

else:
    set_cfg([0, 0xfe, 0xff, 0xff, 0xff]); defaults_hold("unsupported original mode"); set_cfg(); select([TILE_ID])

# ---- the firmware only touched missing memory from the allow-listed stock functions (shared audit, watch/emu_harness.py)
_unexpected = is_unexpected
ok(_unexpected((19, 0x1234, 4, glue | 0x0c000000, 0)) and _unexpected((19, 0x1234, 4, 0x20601000, 0)) and _unexpected((21, 0x10, 2, 0x10, 0x2c3a1000)) and not _unexpected((19, 0x8, 4, 0x0c27d7e4, 0)) and s.audit_control(),
   "control: the allow-list flags an access from the glue, from loaded app code, and a fetch from other code, and accepts the indev read at 0x0c27d7e4")
bad = [(a, hex(ad), sz, hex(pc), hex(lr)) for a, ad, sz, pc, lr in s.unexpected_unmapped()]
ok(not bad, "%d accesses to memory the model does not have, all from the allow-listed stock LVGL functions (none from the glue, the loaded apps or other code): unexpected %s" % (len(s.unmapped), bad[:5]))
assert not s.io_errors, s.io_errors[:5]
metadata = {
    "toolkit_commit": PIN, "stock_sha256": STOCK_HASH, "package": str(package), "package_sha256": hashlib.sha256(package.read_bytes()).hexdigest(),
    "tile": {"tile_id": TILE_ID, "descriptor_index": 20, "descriptor_ram": hex(DESC), "create": hex(glue | 0x0c000001), "window": "0xffff", "param": 0, "position_window": hex(POS0)},
    "cfg_tiles": {"ids": [hex(x) for x in TILE_ORDER], "defaults": DEFS, "descriptor_indices": [20, 16, STRESS_INDEX, STEPS_INDEX, FOOD_INDEX], "create": {hex(k): hex(v | 0x0c000001) for k, v in GLUES.items()}},
    "todo_tile": {"tile_id": TODO_ID, "descriptor_index": TODO_INDEX, "descriptor_ram": hex(TODO_DESC), "create": hex(glue_todo | 0x0c000001), "window": "0xffff", "param": 0, "slots": SLOTS},
    "page_dots": DOTS, "tile_top_pad": TOP_PAD,
    "checks_passed": len(passed), "checks": passed, "control_layout": layout, "app_malloc_calls": s.allocs,
    "limits": "No RTOS, window-manager animation, Bluetooth or real touch: in sections 1-26 hit test and gesture routing are a Python mirror of LVGL's indev, flags read from live objects (section 27 runs the real indev processing and the window manager's drag handler; touch controller, slide start and its snapshot renderer are Python); tracking bump allocator instead of the firmware heap; LVGL's own heap is the harness's first-fit allocator with a working free (watch/emu_heap.py), not the band's allocator (its pool-3 size and layout are set up by the boot ROM and unknown). No device accessed, nothing flashed.",
}
(output / "watch-tile-capture.json").write_text(json.dumps(metadata, indent=2) + "\n")
print("Tile emulator test passed: %d checks" % len(passed), flush=True)
