#!/usr/bin/env python3
"""Run the Gesture probe on the firmware/LVGL emulator with a faked sensor hub (subscribe/unsubscribe hooked): takes, cues, the file it writes, reload, rate test, screen-off take, leaving.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import math
import multiprocessing
from pathlib import Path
import shutil
import struct
import sys

from emu_harness import ROOT, Harness, make_parser, prepare, hub_virtual, children
args = make_parser(__doc__).parse_args()
env = prepare(args, only=("home_controls", "gesture_probe"))
output = env.output
from probe_lvgl import A
from rig import Rig
sys.path.insert(0, str(ROOT / "watch"))
import gesture_report as report

LOG = "/user/gesture.bin"
class Capture(Harness):
    def __init__(self, log=None):
        virtual = hub_virtual(args, "gesture_probe")
        if log is not None: virtual[LOG] = log
        super().__init__(env, virtual, writable=lambda path: path == LOG)
        self.hook_sensor_hub(); self.hook_screen_power()
        self.e.hook(0x2c2be068, lambda em: setattr(self, "tick", self.tick + em.arg(0)) or 0)      # osDelay

def session(log=None):
    """boot, open the app from the Hub; returns the harness with helpers"""
    s = Capture(log); e = s.e; s.boot_fonts()
    e.w32(0x20109f08, 0x80000003)
    hub = e.call(0x2c1ecc64, 0, 0); e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
    s.children = lambda o: children(e, o); s.labels = lambda o: Rig.labels(s, o); s.text = lambda o: Rig.text(s, o)
    row = [r for r in children(e, children(e, hub)[1]) if Rig.alltext(s, r) == ["Gesture probe"]]
    assert len(row) == 1
    e.call(A["event_send"], row[0], 1, 0); e.call(A["event_send"], row[0], 7, 0)
    assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
    record = 0x200fb4e4 + 0x10 * 0x30; e.max_insns = 60_000_000
    s.app = e.call(e.u32(record + 0x1c) & ~1, s.opens[-1][2]); e.w32(record + 0x10, s.app); s.record = record
    e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
    s.buf = e.alloc(0x40, 0)
    return s
def texts(s): return Rig.alltext(s, s.app)
def shot(s, name):
    e = s.e; s.show(s.app); e.call(0x2c2782a8, s.app); s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000); s.png(str(output / name), scale=1); print("Captured", name, flush=True)
def objects(s, o):
    for c in children(s.e, o): yield c; yield from objects(s, c)
def tap(s, text):
    hits = [o for o in objects(s, s.app) if Rig.alltext(s, o) == [text] and len(children(s.e, o)) == 1]
    assert len(hits) == 1, (text, texts(s)); s.e.call(A["event_send"], hits[0], 7, 0)
def has(s, *want):
    v = texts(s)
    for w in want: assert any(w in x for x in v), (w, v)
def play(s, ms, move=None, hz=100, timers=True):
    """`ms` of time: samples at hz to the newest subscriber, screen-task timers every 50 ms unless the screen is off"""
    for t in range(0, ms, 10):
        s.tick += 10
        live = s.subs[len(s.unsubs):]                  # the app always drops all its subscriptions before it makes new ones
        if live and t % (1000 // hz) == 0:
            x = move(t / 1000) if move else 0.0
            for sid, cb in live:
                s.e.write(s.buf, bytes([sid]) + bytes(7) + (struct.pack("<fff", 0.0, x * 10, 0.0) if sid else struct.pack("<fff", x, 0.0, -9.81))); s.e.call(cb & ~1, s.buf)
        if timers and t % 50 == 0: s.e.call(0x2c28a46c, max_insns=4_000_000_000)
def shake(strokes, at=0.6, amp=30):
    return lambda t: amp * math.sin(2 * math.pi * 3 * (t - at)) if 0 <= t - at < strokes / 6 else 0.0

LABELS = report.LABELS
def part_take():
    s = session()
    has(s, "Punch x2", "Record", "100 Hz", "Clear", "Pick one, then Record")
    assert [x[0] for x in s.subs] == [0, 1] and s.rates == [(0, 100), (1, 100)] and s.disabled == 1, (s.subs, s.rates, s.disabled)
    play(s, 1500); has(s, "got 100 Hz"); shot(s, "gesture-1-idle.png")

    # A gesture take: 2 s to get ready, then five cues with one double shake after each.
    s.motor.clear(); tap(s, "Record"); has(s, "Get ready", "Stop"); play(s, 2050)
    for k in range(5):
        play(s, 2500, shake(2))
        if k == 1: has(s, "Gesture 2 of 5")
    play(s, 700); has(s, "Record", "Saved, peak", "Last: 2 strokes", "Takes 1")
    assert s.motor.count(1) == 5 and s.motor[-1] == 4, s.motor
    shot(s, "gesture-3-saved.png")
    mask, takes = report.parse(bytes(s.written[LOG])); t = takes[0]; det = report.Detector()
    assert len(takes) == 1 and (t["label"], t["rate"], t["flags"], t["bursts"]) == (0, 100, 0, 5), {k: v for k, v in t.items() if k != "s"}
    assert 1230 <= len(t["s"]) <= 1251 and abs(t["hz"] - 100) < 1 and 2500 < t["peak"] < 3500, (len(t["s"]), t["peak"])
    assert 1230 <= len(t["w"]) <= 1251 and 270 <= t["turn"] <= 300 and [e[1] for e in det.run(t["w"], 100, 3200)[0]] == [2] * 5, (len(t["w"]), t["turn"])
    assert [e[1] for e in det.run(t["s"], 100, 1200)[0]] == [2, 2, 2, 2, 2]     # the app and the PC tool agree
    # Label and rate buttons; a stopped take is kept and marked partial.
    tap(s, "Punch x2"); has(s, "Shake x3"); tap(s, "100 Hz"); has(s, "50 Hz"); assert s.rates[-2:] == [(0, 50), (1, 50)] and len(s.unsubs) == 2
    tap(s, "Record"); play(s, 2050, hz=50); play(s, 1000, hz=50); shot(s, "gesture-2-recording.png"); tap(s, "Stop")   # a screenshot takes some of the fake time, so it is not in the measured take
    has(s, "Record", "Takes 2")
    mask, takes = report.parse(bytes(s.written[LOG])); assert (takes[1]["label"], takes[1]["rate"], takes[1]["flags"]) == (1, 50, 1) and 40 <= len(takes[1]["s"]) <= 60, len(takes[1]["s"])
    s.assert_clean()
def part_reload():
    saved = report.HEAD.pack(0x324c5347, 2, 3, 0, 0, 0, 0, 0) + report.TAKE.pack(0, 0, 100, 0, 1, 10, 0, 0, 0, 0) + report.TAKE.pack(5, 0, 100, 1, 2, 20, 0, 0, 0, 0) + bytes(30 * 32) + bytes(24)
    # A second opening continues the log; Clear needs two taps; a damaged file starts an empty log.
    s = session(saved); has(s, "Takes 2"); tap(s, "Clear"); has(s, "Sure?"); assert LOG not in s.written
    tap(s, "Sure?"); has(s, "Takes 0"); assert len(s.written[LOG]) == 32 + 32 * 32; s.assert_clean()
    s = session(saved[:-3]); has(s, "Takes 0"); s.assert_clean()
def part_dark():
    # Screen off: starts at once, does not hold the screen, and the samples keep coming while the screen task sleeps.
    s = session()
    for old in LABELS[:6]: tap(s, old)
    tap(s, "Record"); assert s.disabled == 0; on = s.screen_on; play(s, 2000, hz=100); assert s.screen_on == on, "kept the screen on"
    play(s, 29000, hz=100, timers=False); play(s, 300, hz=100); has(s, "Takes 1"); assert s.disabled == 1
    mask, takes = report.parse(bytes(s.written[LOG])); t = takes[0]
    assert t["label"] == 6 and 2980 <= len(t["s"]) <= 3001 and t["ticks"] < 60 and t["dur"] == 30000, (len(t["s"]), t["ticks"], t["dur"])
    s.assert_clean()
def part_rates():
    # Rate test: one 4 s take for each rate. The fake hub sends nothing at 12 and 10 Hz: those takes are empty and the run still ends.
    s = session()
    for old in LABELS[:7]: tap(s, old)
    tap(s, "Record")
    for hz in (100, 50, 25, 20, 0, 0):
        if hz: play(s, 5150, hz=hz)
        else:
            for _ in range(0, 5150, 50): s.tick += 50; s.e.call(0x2c28a46c, max_insns=4_000_000_000)
    for _ in range(20): s.tick += 50; s.e.call(0x2c28a46c, max_insns=4_000_000_000)
    has(s, "Record", "Takes 6"); mask, takes = report.parse(bytes(s.written[LOG]))
    print("rate test", [(t["rate"], len(t["s"])) for t in takes])
    assert [t["rate"] for t in takes] == [100, 50, 25, 20, 12, 10] and len(takes[-1]["s"]) == 0 and abs(takes[1]["hz"] - 50) < 2
    assert s.rates[-2:] == [(0, 100), (1, 100)], "the chosen rate came back"
    shot(s, "gesture-4-rates.png")
    saved = bytes(s.written[LOG])
    # Leaving in the middle of a take keeps it, unsubscribes, restores the stock rate and the screen timeout.
    tap(s, "Record"); play(s, 2000)
    s.e.call(A["obj_del"], s.app)
    assert len(s.subs) == len(s.unsubs) and s.rates[-2:] == [(0, 100), (1, 100)] and s.disabled == 0, (len(s.subs), len(s.unsubs), s.rates[-1], s.disabled)
    assert len(report.parse(bytes(s.written[LOG]))[1]) == 7
    s.assert_clean()

# The parts are independent sessions of the same build, so they run side by side.
def isolated(part):
    env.fonts = Path(shutil.copytree(env.fonts, env.private / ("fonts-" + part.__name__), dirs_exist_ok=True))      # every session writes its font files at boot: not into one shared folder
    part()
parts = [part_take, part_reload, part_dark, part_rates]
procs = [multiprocessing.get_context("fork").Process(target=isolated, args=(p,), name=p.__name__) for p in parts]
for p in procs: p.start()
for p in procs: p.join()
bad = [p.name for p in procs if p.exitcode]
assert not bad, "failed: %s" % bad
print("gesture probe emulator checks passed")
