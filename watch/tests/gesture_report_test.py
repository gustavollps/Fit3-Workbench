#!/usr/bin/env python3
"""gesture_report.py on a synthetic recording: layout, batched arrival, the forward and side punch rules and the lower-rate replay."""
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
root = Path(__file__).resolve().parents[1]; sys.path.insert(0, str(root))
import gesture_report as g


def take(label, hz, dur, strokes, amp):
    s = []
    for k in range(dur * hz // 1000):
        ms = k * 1000 // hz; u = ms % 2500 / 1000 - 0.6; x = amp * math.sin(2 * math.pi * 3 * u) if 0 <= u < strokes / 6 else 0
        s.append((round(x * 100), 0, 981, ms))
    return label, hz, dur, s
def batched(t, size=40, lose=()):
    """a take of (x, y, z) at 100 Hz whose samples arrive `size` at a time, stamped on arrival as the probe does; `lose` = batches that never come"""
    label, acc, gyr = t; out = []
    for at in range(0, len(acc), size):
        if at // size in lose: continue
        for k in range(at, min(at + size, len(acc))):
            ms = min(at + size, len(acc)) * 10 - 10 + (k - at) // 25; out += [(*acc[k], ms), (*gyr[k], ms | 0x8000)]
    return label, 100, len(acc) * 10, out
def punches(n=1250):
    """two 80 ms impacts 400 ms apart with a swing back between them, 1 s after each cue"""
    f = lambda u: next((v * math.sin(math.pi * (u - a) / n) for a, n, v in ((1.0, .08, -120), (1.1, .2, 40), (1.4, .08, -120)) if a <= u < a + n), 0)
    return 0, [(round(f(k * 10 % 2500 / 1000) * 100), 0, 981) for k in range(n)], [(0, 0, 0)] * n
def sides(n=1250):
    """out, back, out towards the screen side in 0.54 s, 1 s after each cue"""
    f = lambda u: -50 * math.sin(2 * math.pi * (u - 1) / .36) if 1 <= u < 1.54 else 0
    return 0, [(981, 0, round(f(k * 10 % 2500 / 1000) * 100)) for k in range(n)], [(0, 0, 0)] * n
def build(takes):
    table = b""; samples = []
    for label, hz, dur, s in takes: table += g.TAKE.pack(label, 0, hz, len(samples), len(s), dur, dur // 50, 0, 0, 0); samples += s
    return g.HEAD.pack(0x324c5347, len(takes), len(samples), 0x80000003, 0, 0, 0, 0) + table.ljust(g.TAKES * g.TAKE.size, b"\0") + b"".join(struct.pack("<hhhH", *r) for r in samples)
data = build([batched(punches()), batched(sides()), take(5, 100, 30000, 1, 5), take(7, 10, 0, 0, 0), batched(sides(), lose=(7,)), take(1, 25, 12500, 3, 30)])
mask, takes = g.parse(data); det = g.Detector(); p, w, walk, none, lossy, slow = takes
assert mask == 0x80000003 and [len(t["s"]) for t in takes] == [1250, 1250, 3000, 0, 1210, 312]
# batches are spread out again: every sample within 3 ms of when it was taken, also after a lost batch
assert all(abs(t["hz"] - 100) < 1 and t["batch"] == 40 for t in (p, w, lossy)) and max(abs(r[3] - 10 * k) for k, r in enumerate(p["s"])) <= 3
assert max(abs(r[3] - 10 * (k + 40 * (k >= 280))) for k, r in enumerate(lossy["s"])) <= 3
assert abs(slow["hz"] - 25) < 0.1 and slow["batch"] == 1 and all(abs(r[3] - 40 * k) < 1 for k, r in enumerate(slow["s"]))     # one by one: dates unchanged
assert g.per_cue(det.fires(p["s"], 100)) == [["forward"]] * 5 and g.per_cue(det.fires(w["s"], 100)) == [["side"]] * 5
assert det.fires(walk["s"], 100) == [] and g.per_cue(det.run(slow["s"], 25, 1200)[0]) == [[3]] * 5
for t, kind in ((p, "forward"), (w, "side")): assert all(g.per_cue(r) == [[kind]] * 5 for r in g.replay(det, t, 2)), kind
assert g.per_cue([(-300.0, 2)])[0] == [2]          # taken just before the take began
for bad in (b"", data[:-1], b"XXXX" + data[4:]):
    try: g.parse(bad)
    except SystemExit: continue
    raise AssertionError("accepted a damaged file")
with tempfile.TemporaryDirectory() as t:
    f = Path(t) / "g.bin"; f.write_bytes(data)
    out = subprocess.run([sys.executable, str(root / "gesture_report.py"), str(f), "--csv", t], check=True, capture_output=True, text=True).stdout
    assert "Punch x2" in out and "no samples" in out and (Path(t) / "take01.csv").exists(), out
print("gesture_report tests passed")
