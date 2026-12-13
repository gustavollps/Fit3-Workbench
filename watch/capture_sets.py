#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and launch our installed app from its Hub.

Private stock firmware and extracted/patched firmware never leave ignored build/.
Samsung language-pack fonts substitute for unavailable watch-only Roboto files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

from emu_harness import ROOT, PIN, STOCK_HASH, Harness, make_parser, prepare, hub_virtual, run, children
parser = make_parser(__doc__)
args = parser.parse_args()
env = prepare(args)
toolkit, stock, output, package = env.toolkit, env.stock, env.output, env.package
from probe_lvgl import A
from rig import Rig
from emu_heap import Heap
import fw_emu
from unicorn.arm_const import UC_ARM_REG_LR

class Capture(Harness):
    def __init__(self):
        self.worker = None
        self.wakes = []
        super().__init__(env, hub_virtual(args, "sets_timer"))
        self.hook_screen_power()
        self.e.hook(0x2c2bde08, self.thread_new)
        self.e.hook(0x2c2be068, self.thread_delay)
        self.e.hook(0x2c0c4ff8, lambda em: self.wakes.append(tuple(em.arg(i) for i in range(4))) or 0)
        self.e.hook(0x2c224d90, lambda em: 0x2b)

    def install_app_heap(self):
        # The resident loader validates real band PSRAM addresses.
        e = self.e
        e.uc.mem_map(0x3c000000, 0x200000)
        h = self.app_heap = Heap("app", 0x3c000000, 0x3c200000,
            write=e.write, read=e.read, fill=0, align=16,
            on_error=self.lvgl_options["errors"])
        e.hook(0x2c0eb00c, lambda em: h.alloc(em.arg(0)))
        e.hook(0x2c0eb018, lambda em: h.free(em.arg(0)) or 0)

    def thread_new(self, em):
        assert self.worker is None, "created a second resident worker"
        self.worker = (em.arg(0), em.arg(1))
        return 1

    def thread_delay(self, em):
        # The emulated worker is called afresh for one iteration per pump.
        assert 0 < em.arg(0) <= 4_096_000
        em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1)
        return 0

    def pump(self, delta=200):
        self.tick += delta
        if self.worker:
            self.e.call(*self.worker, max_insns=10_000_000)
        self.e.call(0x2c28a46c, max_insns=4_000_000_000)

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
assert ["Home controls"] in names and ["Sets timer"] in names, names   # the demo Hub also lists Counter and Dice
def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.pump(200)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)
for item in rows:
    e.call(0x2c27d6f6, item, 0, 0)
shot(hub, "sets-hub.png")
row = rows[names.index(["Sets timer"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=10_000_000)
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
    e.call(A["event_send"], hits[0], 7, 0)
def has(*texts):
    v = vtext()
    for t in texts: assert t in v, (t, v)
has("Sets timer", "Series", "Set rest", "Side 1", "Side rest", "Side 2", "Start")
assert s.worker, "resident worker did not start"
shot(app, "sets-1-setup.png")
# Give each side a timed interval, and keep a rest between the sides.
plus = [o for o in all_visible(app, []) if labels(o) == ["+"]]
assert len(plus) == 5, plus
minus = [o for o in all_visible(app, []) if labels(o) == ["-"]]
assert len(minus) == 5, minus
side_rows = [o for o in all_visible(app, []) if len(children(e, o)) == 6 and "Side 2" in labels(o)]
assert len(side_rows) == 1, side_rows
left_hit, right_hit = children(e, side_rows[0])[-2:]
def hit(o, x, y):
    flags = e.u32(o + 0x24)
    if flags & 1: return 0
    x1, y1, x2, y2 = (e.i32(o + 0x14 + 4 * k) for k in range(4))
    if not (x1 <= x <= x2 and y1 <= y <= y2): return 0
    for c in reversed(children(e, o)):
        found = hit(c, x, y)
        if found: return found
    return o if flags & 2 else 0
for zone in (left_hit, right_hit):
    x1, y1, x2, y2 = (e.i32(zone + 0x14 + 4 * k) for k in range(4))
    assert hit(app, (x1+x2)//2, (y1+y2)//2) == zone, "value touch area is obscured"
e.call(A["event_send"], right_hit, 7, 0); has("0:15")
e.call(A["event_send"], left_hit, 7, 0)
for _ in range(40): e.call(A["event_send"], plus[4], 7, 0)
has("10:00")
shot(app, "sets-1-max-time.png")
for _ in range(40): e.call(A["event_send"], minus[4], 7, 0)
for o in plus[3:]: e.call(A["event_send"], o, 7, 0)
has("0:15")
e.call(A["event_send"], plus[2], 7, 0)
has("0:30")
tap("Start")
s.pump()
has("Series 1 of 3", "Side 1", "Next side")
shot(app, "sets-2-series1.png")
assert s.disabled == 0 and s.screen_on == 0, "workout should not keep screen on"
# Back exits the UI. Delete the window to free its image, then let the resident
# advance without a GUI; reopen must attach to the existing worker and state.
s.opens.clear()
e.call(A["event_send"], app, 12, 0)
assert s.opens and s.opens[-1][0] == 3, ("back should leave", s.opens)
e.call(A["obj_del"], app)
s.motor.clear()
s.opens.clear()
s.pump(30_000)
assert s.motor.count(4) == 1, ("background work-over vibration", s.motor)
assert s.wakes[-1] == (0x502, 3, 0, 0), s.wakes
assert any(o[:3] == (2, 0x10, argument) for o in s.opens), ("background open", s.opens)
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=10_000_000)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
s.pump()
has("Series 1 of 3", "Next: side 2", "Skip rest")
shot(app, "sets-3-rest.png")
s.motor.clear()
s.pump(15_000)
has("Next: side 2", "Working")
assert s.motor.count(4) == 1, ("rest-over vibration", s.motor)
shot(app, "sets-4-ready.png")
s.opens.clear(); wakes_before = len(s.wakes)
s.pump(2_000)
assert len(s.wakes) == wakes_before and not s.opens, ("repeat alert reopened app", s.wakes, s.opens)
tap("Working"); s.pump()
has("Side 2", "0:15")
shot(app, "sets-4-series2.png")
s.motor.clear(); s.opens.clear(); s.pump(15_000)
has("Next: series 2", "Skip rest")
assert s.motor.count(4) == 1, ("second-side vibration", s.motor)
assert not s.opens, ("already-visible Sets should not reopen", s.opens)
tap("Stop"); s.pump()
has("Start", "Series")
minus = [o for o in all_visible(app, []) if labels(o) == ["-"]]
assert len(minus) == 5, minus
e.call(A["event_send"], minus[0], 7, 0)
e.call(A["event_send"], minus[0], 7, 0)
e.call(A["event_send"], minus[4], 7, 0)
tap("Start"); s.pump()
has("Series 1 of 1", "Finish")
tap("Finish"); s.pump()
has("Workout done", "1 series done", "Again")
shot(app, "sets-5-done.png")
assert s.disabled == 0
s.assert_clean()
print("Sets resident timer capture passed", flush=True)
