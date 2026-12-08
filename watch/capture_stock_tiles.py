#!/usr/bin/env python3
"""Stock baseline of the tile carousel: every stock tile of the UNMODIFIED stock main image (R390XXU0AZA3), created through the real tile framework, one fresh emulator per tile.

For each tile id 0..0x14 (registry 0x2c2f32dc -> RAM descriptor) the harness selects that one tile (tile state 0x200fa384: ids[0] = id, count 1) and replays what the window manager does when the
carousel opens position window 0x52 (watch/capture_tile.py `stock_create`: window create -> tile window creator 0x2c17ee70 -> descriptor.create(screen), enter event 0x2c17efa8, post-enter),
then renders the screen. Before that it runs one piece of the GUI thread's own start-up, the message-bus init 0x2c0cb5f8 (topic mutexes and subscriber lists; --no-bus-init skips it).
Boot-time RAM (watch/emu_startup.py) and the ROM models (watch/emu_rom.py, including the RTOS primitives) are on by default; --no-startup gives the old emulator.

Not a pass/fail test: it prints one OUTCOME line per tile (created + screenshot, or the panic / timeout / fault where it stopped), the ROM report (modelled calls, unmodelled ROM targets) and
the unmapped-access count, and writes stock-tile-<id>-<name>.png for every tile that was created. Private stock firmware stays in ignored build/. No device is touched.
"""
from pathlib import Path
import re
import struct
import time

from emu_harness import Harness, HeapError, make_parser, prepare, children
parser = make_parser(__doc__, hub_options=False)
parser.add_argument("--tiles", default="all", help="comma-separated tile ids (hex or decimal) or 'all' (0..0x14)")
parser.add_argument("--create-insns", type=int, default=400_000_000, help="instruction budget of the window create")
parser.add_argument("--render-insns", type=int, default=300_000_000, help="instruction budget of each lv_timer_handler round while rendering")
parser.add_argument("--no-bus-init", action="store_true", help="skip the firmware's message-bus init 0x2c0cb5f8 (run by default (per topic 0..0x5ff: osMutexNew + vListInitialise of the subscriber list; called by the GUI thread's "
                    "start-up at 0x2c14c21e, before the tile is created; without it every subscribing tile stops in panic(\"LIST\"))")
parser.add_argument("--trace", type=int, default=0, help="keep the last N basic-block addresses and print them when a tile stops (slow; for finding the caller of a panic)")
args = parser.parse_args()
env = prepare(args, kind="stock", announce=False)
from probe_lvgl import A
from fw_emu import EmuTimeout, EmuFault
from emu_rom import RomPanic, RomBlock
image = env.main.read_bytes()
FLASH = 0x2c080000
flash_u32 = lambda a: struct.unpack_from("<I", image, a - FLASH)[0]

TILE_RAM, REGISTRY, STATE = 0x200fa3b4, 0x2c2f32dc, 0x200fa384           # docs/tiles-feasibility.md; capture_tile.py
WIN_RAM, POS0 = 0x200fb4e4, 0x52
NAME_TEXT = 0x10c8                                                      # English language pack: tile name = text 0x10c8 + id
registry = {flash_u32(REGISTRY + 8 * i): flash_u32(REGISTRY + 8 * i + 4) for i in range(21)}
assert sorted(registry) == list(range(21)), "registry ids are not 0..0x14"


class Stock(Harness):
    def __init__(self):
        super().__init__(env, {})
        e = self.e; self.logs = []
        e.hook(0x2c2974f8, self.log)                    # the firmware's log function
        e.hook(0x2c17e7a0, lambda em: 0)                # tile list builder from the KV store (the harness sets the list itself)
        self.hook_sensor_hub(); self.hook_screen_power()
    def log(self, em):
        try: self.logs.append(self.e.cstr(em.arg(1), 60))
        except Exception: self.logs.append("?")
        return 0


def labels(e, o):
    out = []
    for c in [o] + [x for x in subtree(e, o)]:
        if e.u32(c) == A["label_class"]:
            try: out.append(e.cstr(e.u32(c + 0x2c), 60))
            except Exception: out.append("?")
    return out
def subtree(e, o):
    r = []
    for c in children(e, o): r.append(c); r.extend(subtree(e, c))
    return r


ids = list(range(21)) if args.tiles == "all" else [int(x, 0) for x in args.tiles.split(",")]
outcomes = []
for tid in ids:
    name = env.lang.string(NAME_TEXT + tid)
    desc = registry[tid]; index = (desc - TILE_RAM) // 0x1c
    t0 = time.time()
    s = Stock(); e = s.e
    s.boot_fonts(announce=False)
    if not args.no_bus_init: e.call(0x2c0cb5f8, max_insns=50_000_000)
    if args.trace:
        from collections import deque
        from unicorn import UC_HOOK_BLOCK
        blocks = deque(maxlen=args.trace); e.uc.hook_add(UC_HOOK_BLOCK, lambda uc, a, sz, ud: blocks.append(a))
    create = e.u32(desc) & ~1
    e.write(STATE, bytes([0xff] * 0x30)); e.write(STATE, bytes([tid])); e.write(STATE + 0x2d, bytes([1]))
    rec = WIN_RAM + POS0 * 0x30
    tag = "tile %#04x %-16s (descriptor %2d, create %#x)" % (tid, name, index, create)
    scr, result = None, None
    try:
        scr = e.call(e.u32(rec + 0x1c) & ~1, 0, max_insns=args.create_insns); e.w32(rec + 0x10, scr)
        e.call(0x2c17efa8, 0, 0, 0, 0, max_insns=args.create_insns); e.call(e.u32(rec + 0x20) & ~1, max_insns=args.create_insns)
    except RomPanic as ex: result = "STOP %s" % ex
    except RomBlock as ex: result = "STOP would block forever: %s" % ex
    except EmuTimeout as ex: result = "STOP timeout: %s" % ex
    except EmuFault as ex: result = "STOP fault: %s" % ex
    except HeapError as ex: result = "STOP heap misuse: %s" % ex
    if result is None:
        kids = subtree(e, scr)
        try:
            png = "stock-tile-%02x-%s.png" % (tid, re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-"))
            e.call(0x2c275b16, scr, max_insns=args.render_insns)                                 # lv_scr_load, then the refresh rounds of Screen.show/settle with a bounded budget
            for _ in range(12): s.tick += 60; e.call(0x2c28a46c, max_insns=args.render_insns)
            e.call(0x2c2782a8, scr, max_insns=args.render_insns); s.tick += 30; e.call(0x2c28a46c, max_insns=args.render_insns)
            assert s.flushes, "no framebuffer flush"
            s.png(str(env.output / png), scale=1)
            result = "created: %d objects, labels %s -> %s" % (len(kids), labels(e, scr)[:8], png)
        except (RomPanic, RomBlock, EmuTimeout, EmuFault, AssertionError) as ex:
            result = "created (%d objects), render STOP: %s: %s" % (len(kids), type(ex).__name__, ex)
    print("OUTCOME %s: %s" % (tag, result), flush=True)
    if args.trace and result.startswith("STOP"):
        seen = []
        for a in reversed(blocks):
            if a not in seen: seen.append(a)
        print("  last blocks (newest first): " + " ".join("%x" % a for a in seen[:args.trace]), flush=True)
    print("  " + (s.rom.report(top=6).replace("\n", "\n  ") if s.rom else "start-up and ROM models off"), flush=True)
    print("  " + s.heap_report().replace("\n", "\n  "), flush=True)
    print("  unmapped accesses: %d (unexpected by the allow-list: %d %s); firmware log: %s; %.0f s" % (
        len(s.unmapped), len(s.unexpected_unmapped()), s.format_unexpected(3), s.logs[:4], time.time() - t0), flush=True)
    outcomes.append((tid, name, result))
    del s, e

print("SUMMARY: %d of %d stock tiles created and rendered" % (sum(r.startswith("created:") for _, _, r in outcomes), len(outcomes)), flush=True)
for tid, name, r in outcomes: print("  %#04x %-16s %s" % (tid, name, r.split(" -> ")[0][:150]), flush=True)
