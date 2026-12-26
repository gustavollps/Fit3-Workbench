#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and launch our installed app from its Hub.

Private stock firmware and extracted/patched firmware never leave ignored build/.
Samsung language-pack fonts substitute for unavailable watch-only Roboto files.
"""
import argparse
import hashlib
import json
import math
import re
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
        self.signals = 0
        self.sem_pending = False
        self.takes = []; self.short_waits = 0
        super().__init__(env, hub_virtual(args, "sets_timer"))
        self.hook_screen_power(); self.hook_sensor_hub()
        self.e.w32(0x20109f08, 0x80000001)          # the hub has an accelerometer
        self.e.hook(0x2c2bde08, self.thread_new)
        self.e.hook(0x2c2be068, self.thread_delay)
        self.e.hook(0x2c2bd588, self.sem_new)
        self.e.hook(0x2c2bd648, self.sem_take)
        self.e.hook(0x2c2bd848, self.sem_give)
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
        if em.arg(0) == 2:                          # sr_punch_off waits between two batches of samples; the 50 ms fallback asks for more
            self.tick += 2; self.short_waits += 1; return 0
        em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1)
        return 0

    def sem_new(self, em):
        assert (em.arg(0), em.arg(1), em.arg(2)) == (1, 0, 0)
        return 2

    def sem_give(self, em):
        assert em.arg(0) == 2
        self.signals += 1
        if self.sem_pending:
            return -3 & 0xffffffff
        self.sem_pending = True
        return 0

    def sem_take(self, em):
        assert em.arg(0) == 2 and (0 < em.arg(1) <= 4_096_000 or em.arg(1) == 0xffffffff)   # a timed wait, or the parked wait (RT_WAIT_FOREVER)
        self.takes.append(em.arg(1))
        if self.sem_pending:
            self.sem_pending = False
            return 0
        # Stop at the blocking wait, not at a synthetic timeout return.
        em.uc.reg_write(UC_ARM_REG_LR, fw_emu.RET_ADDR | 1)
        return -2 & 0xffffffff

    def pump(self, delta=200):
        self.tick += delta
        if self.worker:
            self.e.call(*self.worker, max_insns=10_000_000)
        self.e.call(0x2c28a46c, max_insns=4_000_000_000)

    # ---- double punches
    def listening(self):
        """the worker's callback, or None"""
        assert len(self.subs) - len(self.unsubs) in (0, 1), (self.subs, self.unsubs)
        assert self.unsubs == self.subs[:len(self.unsubs)], (self.subs, self.unsubs)
        assert not self.rates or self.rates[-1] == (0, 50 if len(self.subs) > len(self.unsubs) else 100), self.rates
        return self.subs[-1] if len(self.subs) > len(self.unsubs) else None
    def punch(self, axis, screen=True):
        """3 s of samples at 50 Hz in batches of 20 with a double punch towards -axis; the worker runs only when it is signalled, or once a second"""
        sid, cb = self.listening(); assert sid == 0
        assert not 0x3c200000 > cb >= 0x3c000000 or cb & 1
        half = lambda t, at, n, amp: amp * math.sin(math.pi * (t - at) / n) if at <= t < at + n else 0.0
        buf = getattr(self, "buf", 0) or self.e.alloc(0x40, 0); self.buf = buf
        for i in range(150):
            t = i * 0.02; a = [0.0, 9.81, 0.0]
            a[axis] += -half(t, 1.5, 0.08, 120) + half(t, 1.6, 0.28, 40) - half(t, 1.9, 0.08, 120)
            self.e.write(buf, bytes([0]) + bytes(7) + struct.pack("<fff", *a)); self.e.call(cb & ~1, buf)
            if i % 20 == 19:
                self.tick += 400
                if self.sem_pending or i % 60 == 59: self.e.call(*self.worker, max_insns=10_000_000)
        if screen: self.pump(100)

s = Capture(); e = s.e; loaded = s.boot_fonts()

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: [t.encode('latin1').decode('utf-8') for t in Rig.alltext(s, o)]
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
    return [Rig.text(s, o).encode('latin1').decode('utf-8') for o in all_visible(app, []) if e.u32(o) == A["label_class"]]
def tap(text, index=None):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    if index is None:
        assert len(hits) == 1, (text, [labels(o) for o in hits], vtext())
        index = 0
    else:
        assert index < len(hits), (text, index, len(hits))
    e.call(A["event_send"], hits[index], 7, 0)
def has(*texts):
    v = vtext()
    for t in texts: assert t in v, (t, v)
has("Sets timer", "Set", "Set rest", "Side 1", "Side rest", "Side 2", "Start")
assert s.worker, "resident worker did not start"
assert not s.subs and not s.rates, "the setup page must leave the sensor alone"
shot(app, "sets-1-setup.png")
assert e.u32(app + 0x24) & 0x10, "setup screen should be scrollable"
scroll_y = lambda: e.call(0x2c27b6c6, app)
def drag(to):
    e.call(0x2c27be64, app, to, 0); e.call(A["event_send"], app, 10, 0, max_insns=20_000_000); s.pump(500)
# ---- the saved sets page between the two: capture_sets_saved.py runs this script up to here
drag(20); assert scroll_y() == 0, "a short drag returns"
drag(40); assert scroll_y() == 402, ("snap to the saved sets", scroll_y())
has("Saved sets", "No saved sets", "Save current")
drag(442); assert scroll_y() == 804, ("snap to Emil page", scroll_y())
has("Emil's Sub-Max", "Set 1 of 6", "Exercise 1 of 6", "Four-finger\nhalf crimp", "0:10", "Load 10s, rest 20s", "Start", "Stop")
s.motor.clear(); wake_count = len(s.wakes); keep_count = s.screen_on
emil_start = s.tick
signals = s.signals
assert s.takes and s.takes[-1] == 0xffffffff, ("idle worker should be parked", s.takes[-3:])   # setup: nothing running (sr_period_ms SR_PARK)
tap("Start", 1)
assert s.signals == signals+1, "Start did not signal the worker"
tap("Start", 1) # pending duplicate must not enqueue or signal
assert s.signals == signals+1
s.pump(50)
has("Set 1 of 6", "Exercise 1 of 6", "Preparing", "0:05", "Pause")
assert s.takes[-1] != 0xffffffff, ("running Emil uses a timed wait", s.takes[-3:])
assert s.motor == [1] and len(s.wakes) == wake_count+1
shot(app, "sets-emil-preparing.png")
assert s.screen_on > keep_count
def emil_at(ms):
    s.pump(emil_start + ms - s.tick)
for elapsed in range(1_000, 5_000, 1_000):
    emil_at(elapsed)
    assert s.motor == [1]*(1+elapsed//1000), s.motor
emil_at(5_000)
assert s.motor == [1]*5 + [4], s.motor
has("Loading")
keep_count = s.screen_on
shot(app, "sets-emil.png")
assert s.screen_on == keep_count
s.motor.clear(); wake_count = len(s.wakes)
emil_at(15_000)
assert s.motor == [4], s.motor
assert len(s.wakes) == wake_count, s.wakes
has("Rest")
shot(app, "sets-emil-rest.png")
for elapsed in range(30_000, 35_000, 1_000):
    emil_at(elapsed)
    assert s.motor[-1] == 1 and len(s.motor) == 2 + (elapsed-30_000)//1000, s.motor
    assert len(s.wakes) == wake_count+1 and s.wakes[-1] == (0x502,3,0,0), s.wakes
    keep_count = s.screen_on
    s.pump(200)
    assert s.screen_on > keep_count
assert len(s.wakes) == wake_count+1, s.wakes
emil_at(35_000)
assert s.motor == [4] + [1]*5 + [4], s.motor
assert len(s.wakes) == wake_count+1 and s.wakes[-1] == (0x502,3,0,0), s.wakes
has("Set 2 of 6", "Loading")
shot(app, "sets-emil-next.png")
signals = s.signals
s.motor.clear()
tap("Pause"); tap("Pause")
assert s.signals == signals+1
s.pump(50); has("Resume")
tap("Resume"); s.pump(50); has("Pause")
tap("Stop"); s.pump(50)
assert s.signals == signals+3
assert s.motor == [1,1,1], s.motor
has("Load 10s, rest 20s", "Start")
# Blue action long press: one skip, no release click or repeat action.
def hold_action(text):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) == 1, (text, hits)
    o = hits[0]
    before = s.signals
    e.call(A["event_send"], o, 1, 0) # PRESSED
    e.call(A["event_send"], o, 5, 0) # LONG_PRESSED
    e.call(A["event_send"], o, 6, 0) # LONG_PRESSED_REPEAT
    s.pump(50)
    e.call(A["event_send"], o, 7, 0) # CLICKED on release
    assert s.signals == before+1, (text, s.signals, before)
    s.pump(50)
tap("Start", 1); s.pump(50); has("Preparing", "Pause")
s.motor.clear()
hold_action("Pause"); has("Loading", "Pause")
hold_action("Pause"); has("Rest", "Pause")
hold_action("Pause"); has("Set 2 of 6", "Loading", "Pause")
assert s.motor == [4,4,4], s.motor
# Skip to the final rest of each exercise and verify every preview.
current_names = ["Four-finger\nhalf crimp", "Three-finger drag",
                 "Index and middle\n2-finger drag", "Middle and ring\n2-finger drag",
                 "Index and middle\n2-finger half crimp", "Middle and ring\n2-finger half crimp"]
next_names = ["Next: 3-finger\ndrag", "Next: Index/middle\n2-finger drag",
              "Next: Middle/ring\n2-finger drag", "Next: Index/middle\n2-finger half crimp",
              "Next: Middle/ring\n2-finger half crimp"]
for exercise, count in enumerate((6,6,2,2,2,2)):
    first = 1 if exercise == 0 else 0 # already loading set 2 of exercise 1
    for rep in range(first, count):
        has(current_names[exercise], "Loading", f"Set {rep+1} of {count}")
        s.motor.clear()
        hold_action("Pause")
        if exercise == 5 and rep+1 == count:
            assert s.motor == [4], s.motor
            has("Complete", "Again")
            break
        next_ex = rep+1 == count
        assert s.motor == ([8] if next_ex else [4]), s.motor
        if next_ex:
            next_count = (6,6,2,2,2,2)[exercise+1]
            has("Rest", f"Exercise {exercise+2} of 6", f"Set 1 of {next_count}", next_names[exercise])
            shot(app, f"sets-emil-preview-{exercise+1}.png")
        else:
            has("Rest", f"Exercise {exercise+1} of 6", f"Set {rep+1} of {count}", current_names[exercise])
        hold_action("Pause")
    if exercise == 5:
        has("Complete", "Again", current_names[5])
tap("Stop"); s.pump(50); has("Load 10s, rest 20s", "Start")
drag(804 - 40); assert scroll_y() == 402, "back to the saved sets"
drag(402 - 40); assert scroll_y() == 0, ("snap back to setup", scroll_y())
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
# The Emil section above keeps the screen on by design; only the regular workout must not.
keep_count = s.screen_on
tap("Start", 0)
s.pump()
has("Set 1 of 3", "Working: side 1", "Next side", "Pause")
assert s.listening(), "a running workout listens for punches"
assert not (e.u32(app + 0x24) & 0x10), "running screen should not be scrollable"
shot(app, "sets-2-series1.png")
assert s.disabled == 0 and s.screen_on == keep_count, "workout should not keep screen on"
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
has("Set 1 of 3", "Resting between sides", "Skip rest")
shot(app, "sets-3-rest.png")
s.motor.clear()
s.pump(15_000)
has("Ready for side 2", "Working")
assert s.motor.count(4) == 1, ("rest-over vibration", s.motor)
shot(app, "sets-4-ready.png")
s.opens.clear(); wakes_before = len(s.wakes)
s.pump(2_000)
assert len(s.wakes) == wakes_before and not s.opens, ("repeat alert reopened app", s.wakes, s.opens)
tap("Working"); s.pump()
has("Working: side 2", "0:15")
shot(app, "sets-4-series2.png")
s.motor.clear(); s.opens.clear(); s.pump(15_000)
has("Resting between sets", "Skip rest")
assert s.motor.count(4) == 1, ("second-side vibration", s.motor)
assert not s.opens, ("already-visible Sets should not reopen", s.opens)
tap("Pause"); s.pump()
has("Paused", "Resume", "Stop", "1:59"); s.motor.clear()
shot(app, "sets-6-paused.png")
s.pump(60_000); has("Paused", "Resume", "Stop"); assert not s.motor, s.motor
assert s.listening(), "a paused workout still waits for the forward punch"
tap("Stop", 0); s.pump()
has("Start", "Set")
assert not s.listening(), "a stopped workout leaves the sensor alone"
minus = [o for o in all_visible(app, []) if labels(o) == ["-"]]
assert len(minus) == 5, minus
e.call(A["event_send"], minus[0], 7, 0)
e.call(A["event_send"], minus[0], 7, 0)
e.call(A["event_send"], minus[4], 7, 0)
tap("Start", 0); s.pump()
has("Set 1 of 1", "Working", "Rest", "Pause")
shot(app, "sets-5-last-set.png")
# Rest after the last set: the set rest counts down, then the done screen with one alert.
tap("Rest"); s.pump()
has("Set 1 of 1", "Rest after last set", "Skip rest", "Pause")
shot(app, "sets-5-last-rest.png")
s.motor.clear(); s.pump(120_000)
has("Workout done", "Workout complete", "Again", "Stop")
assert s.motor == [4], ("last rest-over vibration", s.motor)
s.pump(5_000); assert s.motor == [4], ("done screen must not repeat the alert", s.motor)
tap("Again"); s.pump()
tap("Rest"); s.pump(); tap("Skip rest"); s.pump()
has("Workout done", "Again", "Stop")
tap("Again"); s.pump()
tap("Pause"); s.pump(); has("Paused", "Resume", "Finish")
tap("Finish"); s.pump()
has("Workout done", "Workout complete", "Again")
shot(app, "sets-5-done.png")
tap("Again"); s.pump()
has("Set 1 of 1", "Working")
# The number is a bare label (Rig.labels lists only labels below an object, never the object), placed
# just before the "Working" caption on the run card; side 1 is timed here, so it reads 0:30, not 0:00.
LABEL = A["label_class"]
numbers = []
for o in [app] + all_visible(app, []):
    kids = [c for c in children(e, o) if e.u32(c) == LABEL and visible(c)]
    texts = [s.text(c) for c in kids]
    if "Working" in texts and texts.index("Working") > 0:
        numbers.append(kids[texts.index("Working") - 1])
assert len(numbers) == 1 and re.fullmatch(r"\d+:\d\d", s.text(numbers[0])), ([s.text(o) for o in numbers], vtext())
number = numbers[0]
e.call(A["event_send"], number, 7, 0); s.pump()
has("Rest after last set", "Skip rest")
e.call(A["event_send"], number, 7, 0); s.pump()
has("Workout done", "Workout complete", "Again")
assert not s.listening(), "the done screen leaves the sensor alone"
# Double punches with the app closed and no screen-task ticks, as with the screen off.
tap("Stop", 0); s.pump(); has("Start", "Set")
for o in [o for o in all_visible(app, []) if labels(o) == ["+"]][:1]: e.call(A["event_send"], o, 7, 0)     # two sets
minus = [o for o in all_visible(app, []) if labels(o) == ["-"]]
for _ in range(3): e.call(A["event_send"], minus[2], 7, 0)                                                  # untimed work
tap("Start", 0); s.pump(); has("Set 1 of 2", "Working", "Pause")
def close():
    e.call(A["event_send"], app, 12, 0); e.call(A["obj_del"], app); s.motor.clear()
def reopen():
    global app
    app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=10_000_000); e.w32(record + 0x10, app)
    e.call(e.u32(record + 0x24) & ~1, 0, 0, 0); s.pump()
close(); s.punch(2, screen=False); assert s.motor == [81], ("side punch", s.motor)
reopen(); has("Set 1 of 2", "Paused", "Resume", "Stop")
close(); s.punch(0, screen=False); assert s.motor == [81], ("forward punch", s.motor)
reopen(); has("Set 1 of 2", "Working", "Rest", "Pause")
close(); s.punch(0, screen=False); assert s.motor == [81], s.motor
reopen(); has("Resting between sets", "Skip rest")
close(); s.punch(1, screen=False); assert not s.motor, ("no gesture on the third axis", s.motor)
s.punch(0, screen=False); assert s.motor == [81], s.motor
reopen(); has("Set 2 of 2", "Working")
shot(app, "sets-7-punched.png")
# Another app switched the sensor off: the worker subscribes again. A forgotten workout stops listening until the next tap.
n = len(s.subs); s.pump(3_100); assert len(s.subs) == n + 1 and s.listening(), (s.subs, s.unsubs)
s.pump(900_000); assert not s.listening()
n = len(s.subs); s.pump(5_000); assert len(s.subs) == n
tap("Pause"); s.pump(); assert s.listening()
s.punch(1); s.tick += 1; tap("Finish"); s.pump(1); assert not s.listening() and s.short_waits, "unsubscribe between batches"
assert s.disabled == 0
s.assert_clean()
print("Sets resident timer capture passed", flush=True)
