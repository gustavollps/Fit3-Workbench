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

class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args, "sets_timer"))
        self.hook_screen_power()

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
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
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
app = e.call(e.u32(record + 0x1c) & ~1, argument)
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
has("Sets timer", "Series", "Rest between", "Work time", "Start")
shot(app, "sets-1-setup.png")
# Default is 3 series / 2:00 (no saved file in the emulator).
has("3", "2:00", "Off")
tap("Start")
has("Series 1 of 3", "Working", "Rest")
s.screen_on = 0
s.tick += 1_000
e.call(0x2c28a46c, max_insns=4_000_000_000)
assert s.screen_on > 0, "screen not kept on while working"
assert s.disabled == 1, "screen-off not disabled while working"
s.tick += 41_000
shot(app, "sets-2-series1.png")
has("0:42")
tap("Rest")
has("Series 1 of 3", "Next: series 2", "Skip rest")
s.tick += 35_000
shot(app, "sets-3-rest.png")
has("1:25")
assert s.screen_on > 0, "screen not kept on during rest"
# Rest over: READY waits for Working and keeps vibrating; nothing starts by itself.
s.motor.clear(); s.screen_on = 0
s.tick += 85_000
e.call(0x2c28a46c, max_insns=4_000_000_000)
has("Series 2 of 3", "Tap Working", "Working")
assert s.motor.count(4) == 1, ("rest-over vibration", s.motor)
for _ in range(30):                 # 6 s of 200 ms ticks past the rest end
    s.tick += 200
    e.call(0x2c28a46c, max_insns=4_000_000_000)
shot(app, "sets-4-ready.png")
has("Series 2 of 3", "Tap Working")
assert s.motor.count(4) >= 3, ("no repeated READY vibration", s.motor)
assert s.screen_on > 0, "screen not kept on while ready"
tap("Working")
has("Series 2 of 3", "Rest", "0:00")
s.tick += 10_000
shot(app, "sets-4-series2.png")
has("0:10")
tap("Rest"); tap("Skip rest")
has("Series 3 of 3", "Finish")
s.tick += 50_000
shot(app, "sets-5-last.png")
tap("Finish")
has("Workout done", "3 series done", "Again")
shot(app, "sets-6-done.png")
tap("Again")
has("Start")
# Timed work: + from Off gives 0:30, the series counts down and ends by itself.
plus = [o for o in all_visible(app, []) if labels(o) == ["+"]]
assert len(plus) == 3, plus
e.call(A["event_send"], plus[2], 7, 0)
has("0:30")
tap("Start")
has("Series 1 of 3", "Time left", "0:30")
s.tick += 10_000
shot(app, "sets-7-timed.png")
has("0:20")
s.motor.clear()
s.tick += 20_000
e.call(0x2c28a46c, max_insns=4_000_000_000)
has("Series 1 of 3", "Next: series 2", "Skip rest")
assert s.motor.count(4) == 1, ("work-over vibration", s.motor)
e.call(A["event_send"], app, 12, 0)
has("Start", "Work time")
# Back mid-workout returns to setup instead of leaving.
tap("Start")
has("Series 1 of 3")
s.opens.clear()
e.call(A["event_send"], app, 12, 0)
assert not any(o[0] == 3 for o in s.opens), ("back left the app mid-workout", s.opens)
has("Start", "Series")
assert s.disabled == 0, "screen-off still disabled after Back to setup"
s.opens.clear()
e.call(A["event_send"], app, 12, 0)
assert s.opens and s.opens[-1][0] == 3, ("back from setup should leave", s.opens)
s.assert_clean()
print("Sets timer capture passed", flush=True)
