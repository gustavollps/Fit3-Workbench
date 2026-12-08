#!/usr/bin/env python3
"""Run the Level app on the firmware/LVGL emulator with a faked sensor hub (subscribe/unsubscribe hooked).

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
        virtual = hub_virtual(args, "level")
        super().__init__(env, virtual, writable=lambda path: path.startswith("/user/") and path not in virtual)
        self.hook_sensor_hub()
        self.hook_screen_power()

s = Capture(); e = s.e; loaded = s.boot_fonts()

e.w32(0x20109f08, 0x80000003)      # a hub that reports the accelerometer
hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
print("Actual AppHub rows:", names, flush=True)

assert ["Level"] in names, names   # the demo Hub also lists Counter and Dice
def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)
for item in rows:
    e.call(0x2c27d6f6, item, 0, 0)
shot(hub, "level-hub.png")
row = rows[names.index(["Level"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
e.max_insns = 60_000_000          # Level builds about 40 objects and the emulator measures every label font slowly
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
    # texts of the visible label objects only (labels(app) would also return the text of hidden children)
    out = []
    def walk(o):
        for c in children(e, o):
            if Rig.hidden(s, c): continue
            if e.u32(c) == 0x2c388a94: out.append(Rig.text(s, c))
            walk(c)
    walk(app); return out
def has(*texts):
    v = vtext()
    for t in texts: assert t in v, (t, v)

def has(*texts):
    v = vtext()
    for t in texts: assert t in v, (t, v)


import math, struct as _st
def run_timers(ms, step=100):
    for _ in range(ms // step):
        s.tick += step
        e.call(0x2c28a46c, max_insns=4_000_000_000)
def sample(cb, x, y, z):
    buf = e.alloc(0x40, 0)
    e.write(buf, bytes(8) + _st.pack("<fff", x, y, z))
    e.call(cb & ~1, buf)
def blocks(n, x, y, z, per=6):
    for _ in range(n):
        for _ in range(per): sample(cb, x, y, z)
        run_timers(100)
def tap(text):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) == 1, (text, [labels(o) for o in hits], vtext())
    e.call(A["event_send"], hits[0], 7, 0)
def num(prefix_label_index):
    pass
def tilts():
    t = [x for x in vtext() if len(x) in (5, 6) and x[0] in "+-" and x[1:].replace(".", "").isdigit()]
    return [float(x) for x in t]
has("Level", "Hold", "Calib")
assert len(s.subs) == 1 and s.rates == [(0, 10)], (s.subs, s.rates)
run_timers(2600)                                   # no sample came: the app falls back to the stock rate once
assert s.rates == [(0, 10), (0, 100)], s.rates
cb = s.subs[0][1]
blocks(10, 1.0, -0.5, -9.8)
ex = math.degrees(math.atan(1.0 / math.hypot(0.5, 9.8))); ey = math.degrees(math.atan(-0.5 / math.hypot(1.0, 9.8)))
t = tilts(); print("live tilts", t, "expected", round(ex, 2), round(ey, 2))
assert len(t) == 2 and abs(t[0] - ex) < 0.03 and abs(t[1] - ey) < 0.03, t
has("Live")
ei = math.degrees(math.atan(math.hypot(1.0, 0.5) / 9.8))
assert any(x == "Incl %.2f deg" % ei or abs(float(x.split()[1]) - ei) < 0.06 for x in vtext() if x.startswith("Incl")), (ei, vtext())
assert not any("mm/m" in x for x in vtext()), vtext()
shot(app, "level-1-live.png")
# Turning the band 90 degrees about z swaps the x and y tilts and keeps the inclination.
blocks(40, 0.5, 1.0, -9.8)
t = tilts(); assert abs(t[0] - math.degrees(math.atan(0.5 / math.hypot(1.0, 9.8)))) < 0.06 and abs(t[1] - math.degrees(math.atan(1.0 / math.hypot(0.5, 9.8)))) < 0.06, t
assert any(x.startswith("Incl") and abs(float(x.split()[1]) - ei) < 0.06 for x in vtext()), (ei, vtext())
blocks(40, 1.0, -0.5, -9.8)
# Steady state: nothing changes on screen, so the timer must not redraw anything (each redraw is slow on the band).
f0 = s.flushes; run_timers(2000)
print("display flushes in 2 s of unchanged live screen:", s.flushes - f0)
LIVE_FLUSHES = s.flushes - f0
# Real samples never repeat: 3 s of noisy live data (+-0.05 m/s^2 per sample, about the size seen on the band) must not redraw the screen at the 10 Hz tick rate.
import random
rnd = random.Random(7); f0 = s.flushes
for _ in range(30):
    for _ in range(10): sample(cb, 1.0 + rnd.uniform(-0.05, 0.05), -0.5 + rnd.uniform(-0.05, 0.05), -9.8 + rnd.uniform(-0.05, 0.05))
    run_timers(100)
NOISY_FLUSHES = s.flushes - f0
print("display flushes in 3 s of noisy live data:", NOISY_FLUSHES)
# Hold: still for 3 s locks, vibrates, and then ignores movement.
s.motor.clear(); tap("Hold"); run_timers(100)
assert any("Keep still" in x for x in vtext()), vtext()
blocks(15, 1.0, -0.5, -9.8)
assert any(x.startswith("Keep still 1.") for x in vtext()), vtext()
shot(app, "level-2-holding.png")
blocks(16, 1.0, -0.5, -9.8)
has("Locked", "Again", "Done"); assert 4 in s.motor, s.motor
locked = tilts(); shot(app, "level-3-locked.png")
blocks(8, 5.0, 4.0, -8.0)
assert tilts() == locked, (tilts(), locked)
tap("Done"); has("Live"); blocks(3, 5.0, 4.0, -8.0)
assert tilts() != locked
# A bump while holding restarts the 3 s.
blocks(12, 1.0, 0.0, -9.8); tap("Hold"); blocks(20, 1.0, 0.0, -9.8); blocks(1, 2.5, 0.0, -9.8); blocks(25, 2.5, 0.0, -9.8)
assert not any("Locked" in x for x in vtext()), vtext()
blocks(6, 2.5, 0.0, -9.8); has("Locked"); tap("Done")
# Calibration: true tilt (0.5, 0.3), sensor offset (0.2, -0.15): reads A, and B after a turn of 180 degrees.
blocks(10, 0.0, 0.0, -9.8); tap("Calib"); run_timers(100)
assert any("Cal 1" in x for x in vtext()), vtext()
blocks(32, 0.7, 0.15, -9.8); has("Turn 180 deg")
blocks(40, 0.7, 0.15, -9.8); has("Turn 180 deg")                   # not turned: keeps waiting
blocks(1, 0.0, 0.0, -9.8); blocks(33, -0.3, -0.45, -9.8)
has("Calibrated"); shot(app, "level-4-calibrated.png")
f = s.written["/user/level.sav"]; magic, ok, ox, oy, thr, need = _st.unpack("<IIiiiI", f)
print("saved calibration", hex(magic), ok, ox, oy, thr, need)
assert magic == 0x324c564c and ok == 1 and thr == 200 and need == 3000 and abs(ox - 200) <= 2 and abs(oy + 150) <= 2, (magic, ok, ox, oy)
run_timers(3000); blocks(40, 0.7, 0.15, -9.8)
t = tilts(); ex = math.degrees(math.atan(0.5 / math.hypot(0.3, 9.8))); ey = math.degrees(math.atan(0.3 / math.hypot(0.5, 9.8)))
print("calibrated tilts", t, "expected", round(ex, 2), round(ey, 2))
assert abs(t[0] - ex) < 0.06 and abs(t[1] - ey) < 0.06, t        # the live numbers only move in steps of 0.05 degree
has("Live, calibrated", "Clear cal")
shot(app, "level-5-live-calibrated.png")
tap("Clear cal"); run_timers(200)
_, ok, ox, oy, thr, need = _st.unpack("<IIiiiI", s.written["/user/level.sav"]); assert ok == 0 and ox == 0 and oy == 0
has("Live", "Calib")

# Settings: the corner button opens them; the shake meter shows the vibration, the limit and the hold time change and are saved.
tap("Set"); run_timers(100)
has("Settings", "0.20", "3.0 s", "Back")
def plus(i):
    hits = [o for o in all_visible(app, []) if labels(o) == ["+"] and len(children(e, o)) == 1]
    assert len(hits) == 2, vtext(); e.call(A["event_send"], hits[i], 7, 0)
def minus(i):
    hits = [o for o in all_visible(app, []) if labels(o) == ["-"] and len(children(e, o)) == 1]
    assert len(hits) == 2, vtext(); e.call(A["event_send"], hits[i], 7, 0)
jit = [0.12, -0.15, 0.09, -0.06, 0.15, -0.12, 0.03, -0.09, 0.14, -0.14]
for k in range(20):
    for _ in range(6): sample(cb, 0.7 + jit[k % 10], 0.0, -9.8)
    run_timers(100)
shot(app, "level-6-settings.png")
shake = [x for x in vtext() if x.count(".") == 1 and x.replace(".", "").isdigit() and x not in ("0.20",)]
print("shake meter", shake); assert shake and 0.10 <= float(shake[-1]) <= 0.40, shake
plus(0); has("0.30"); plus(1); has("4.0 s")
f = s.written["/user/level.sav"]; magic, ok, ox, oy, thr, need = _st.unpack("<IIiiiI", f); assert (magic, thr, need) == (0x324c564c, 300, 4000), (hex(magic), thr, need)
minus(0); minus(0); has("0.15"); plus(0); has("0.20"); plus(0); has("0.30")
tap("Back"); run_timers(100)
assert "Settings" not in vtext(), vtext()
# A vibrating surface (+-0.15) holds with the 0.30 limit and the longer hold time (4.0 s).
tap("Hold"); run_timers(100)
for k in range(30):
    for _ in range(6): sample(cb, 0.7 + jit[k % 10], 0.0, -9.8)
    run_timers(100)
assert not any("Locked" in x for x in vtext()), vtext()
shot(app, "level-7-holding-vibration.png"); assert any(x.startswith("Shake") and x.endswith("limit 0.30") for x in vtext()), vtext()
for k in range(15):
    for _ in range(6): sample(cb, 0.7 + jit[k % 10], 0.0, -9.8)
    run_timers(100)
has("Locked"); lk = tilts(); exp_x = math.degrees(math.atan(0.7 / 9.8)); assert abs(lk[0] - exp_x) < 0.4, (lk, exp_x)
tap("Done"); run_timers(100)
# Back from the settings with the back gesture also closes them.
tap("Set"); run_timers(100); has("Settings"); s.opens.clear(); e.call(A["event_send"], app, 12, 0); run_timers(100)
assert "Settings" not in vtext() and not any(o[0] == 3 for o in s.opens), (vtext(), s.opens)
assert s.disabled == 1, "screen-off not disabled while the level runs"
# Leaving the screen unsubscribes.
print("subs", s.subs, "unsubs", s.unsubs)
assert LIVE_FLUSHES == 0 and NOISY_FLUSHES <= 6, (LIVE_FLUSHES, NOISY_FLUSHES)
s.assert_clean()
print("level emulator checks passed")
