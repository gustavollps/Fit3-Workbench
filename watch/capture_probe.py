#!/usr/bin/env python3
"""Run the sensor probe app on the firmware/LVGL emulator with a faked sensor hub (subscribe/unsubscribe hooked).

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
        super().__init__(env, hub_virtual(args, "sensor_probe"), writable=lambda path: path == "/user/probe.txt")
        self.hook_sensor_hub()
        self.hook_screen_power(record_disabled=False)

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

assert ["Sensor probe"] in names, names   # the demo Hub also lists Counter and Dice
def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)
for item in rows:
    e.call(0x2c27d6f6, item, 0, 0)
shot(hub, "probe-hub.png")
row = rows[names.index(["Sensor probe"])]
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

def has(*texts):
    v = vtext()
    for t in texts: assert t in v, (t, v)

import struct as _st
def run_timers(ms, step=100):
    for _ in range(ms // step):
        s.tick += step
        e.call(0x2c28a46c, max_insns=4_000_000_000)
def sample(cb, sid, x, y, z):
    buf = e.alloc(0x40, 0)
    e.write(buf, bytes([sid]) + bytes(7) + _st.pack("<fff", x, y, z))
    e.call(cb & ~1, buf)
has("Sensor probe", "mask 00000000")
shot(app, "probe-1-start.png")
# Nothing is subscribed while only the mask is shown, and a hub without the sensor never gets a subscribe call.
run_timers(9000)
assert not s.subs and not s.rates, ("subscribed although the mask has no accelerometer", s.subs)
has("accel not started")
# A hub that reports the accelerometer and gyroscope (bit 31 + bits 0 and 1).
e.w32(0x20109f08, 0x80000003)
run_timers(500)     # acc start window is [8 s, 28 s): the 9.5 s mark starts it
assert s.subs == [(0, s.subs[0][1])] and s.rates == [(0, 100)], (s.subs, s.rates)
cb = s.subs[0][1]
for _ in range(50): sample(cb, 0, 0.012, -0.003, -1.0)
sample(cb, 1, 1.0, 1.0, 1.0)            # a gyro sample before the gyroscope is on is ignored by the app only if id differs: it is stored, harmless
run_timers(300)
shot(app, "probe-2-acc.png")
has("accelerometer on", "Accel n:50")
v = [t for t in vtext() if t.startswith("x")]
assert any("+0.012" in t and "-0.003" in t for t in v), v
assert any(t.startswith("z-1.000") and t.endswith("g1.000") for t in vtext()), vtext()
# Accelerometer off at 28 s, gyroscope on at 30 s, off at 50 s.
run_timers(19000)
assert (0, cb) in s.unsubs, s.unsubs
run_timers(2000)
assert len(s.subs) == 2 and s.subs[1][0] == 1 and s.rates[-1] == (1, 100), (s.subs, s.rates)
for _ in range(20): sample(cb, 1, 0.5, -2.25, 100.0)
run_timers(300)
shot(app, "probe-3-gyro.png")
has("gyroscope on", "Gyro n:21")
run_timers(21000)
assert (1, cb) in s.unsubs
has("done")
shot(app, "probe-4-done.png")
log = s.written["/user/probe.txt"].decode()
print(log)
assert "acc rc=0 n=50" in log and "mask=80000003" in log and "+100.000" in log, log
e.w32(0x20109f08, 0x80000003)
destroy = e.u32(app_struct_destroy) if False else None
s.assert_clean()
print("probe emulator checks passed")
