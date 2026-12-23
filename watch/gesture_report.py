#!/usr/bin/env python3
"""Read a Gesture probe recording (/user/gesture.bin, docs/gestures.md): how strong each gesture is, whether the rules of watch/gesture.h find it, and how low the sample rate may go.

  scripts/band-install -s SERIAL read /user/gesture.bin --out build/gesture.bin
  python3 watch/gesture_report.py build/gesture.bin [--csv DIR]

The rules are watch/gesture.h itself, compiled here with cc. The hub delivers samples in batches and the probe stamps their arrival, so retime() first works out
when each sample was taken. Takes recorded at 100 Hz are also replayed at lower rates by keeping every n-th sample, once for each starting sample: that is what the
hub would deliver if it does not filter first (an assumption; takes at the lower rates check it).
"""
import argparse
import ctypes
from statistics import median
from pathlib import Path
import struct
import subprocess
import tempfile

KINDS = [None, "forward", "side"]          # gesture.h GS_FORWARD, GS_SIDE
LABELS = ["Punch x2", "Shake x3", "Twist x2", "Arm flick", "Exercise", "Walk", "Screen off", "Rate test"]
GESTURES = 4                     # labels below this have cues
GYRO, TURN_MUL = 0x8000, 16
TAKES, SAMPLES, HEAD, TAKE = 32, 20480, struct.Struct("<8I"), struct.Struct("<BBH7I")
CUE_MS, CUES = 2500, 5
DIVISORS = [1, 2, 3, 4, 5, 10]   # of 100 Hz


def parse(data):
    if len(data) < HEAD.size + TAKES * TAKE.size: raise SystemExit("too short for a gesture recording")
    magic, takes, samples, mask, *_ = HEAD.unpack_from(data)
    if magic != 0x324c5347 or takes > TAKES or samples > SAMPLES or len(data) < HEAD.size + TAKES * TAKE.size + 8 * samples: raise SystemExit("not a gesture recording")
    out, base = [], HEAD.size + TAKES * TAKE.size
    for i in range(takes):
        label, flags, rate, first, n, dur, ticks, bursts, peak, turn = TAKE.unpack_from(data, HEAD.size + i * TAKE.size)
        if first + n > samples or label >= len(LABELS): raise SystemExit("damaged take table")
        s = [struct.unpack_from("<hhhH", data, base + 8 * (first + k)) for k in range(n)]
        both = s; s = [r for r in both if not r[3] & GYRO]; w = [(*r[:3], r[3] & 0x7fff) for r in both if r[3] & GYRO]
        (s, hz, batch), (w, turn_hz, _) = retime(s, rate), retime(w, rate)
        out.append(dict(hz=hz, turn_hz=turn_hz, batch=batch, w=w, turn=turn, label=label, flags=flags, rate=rate, dur=dur, ticks=ticks, bursts=bursts, peak=peak, s=s))
    return mask, out


def retime(s, rate):
    """(samples dated by when they were taken, sample rate, median samples per batch) from arrival times. Samples that arrive together form a batch; the last one is
    the newest and the others lie one period apart before it. The period is the time between two batches over the size of the second. Dates can be slightly negative."""
    if len(s) < 2: return s, 0.0, len(s)
    split = max(3, 500 / max(1, rate)); batches = [[s[0]]]
    for p, q in zip(s, s[1:]):
        if q[3] - p[3] >= split: batches.append([])
        batches[-1].append(q)
    if len(batches) < 3: return s, (len(s) - 1) * 1000 / max(1, s[-1][3] - s[0][3]), len(s)
    period = median((b[-1][3] - a[-1][3]) / len(b) for a, b in zip(batches, batches[1:]))
    return [(*r[:3], b[-1][3] - (len(b) - 1 - k) * period) for b in batches for k, r in enumerate(b)], 1000 / period, median(len(b) for b in batches)


class Detector:
    SRC = '#include "%s"\nint run(const short *s, int n, int hz, int hi, int *at, int *strokes, int *peak, int *mag, int cap) {\n' \
          'GsDetector d; int i, k = 0; gs_init(&d, (gs_u32)hz, hi);\n' \
          'for (i = 0; i < n; i++) { gs_u32 b = gs_feed(&d, s[3*i], s[3*i+1], s[3*i+2]); mag[i] = (int)d.mag; if (b && k < cap) { at[k] = i; strokes[k] = (int)b; peak[k++] = (int)d.last_peak; } }\n' \
          'return k; }\n' \
          'void rule(const short *s, int n, int hz, int *kind) { GsPunches p; int i; gs_punches_init(&p, (gs_u32)hz);\n' \
          'for (i = 0; i < n; i++) kind[i] = (int)gs_punches(&p, s[3*i], s[3*i+1], s[3*i+2]); }\n'

    def __init__(self):
        self.dir = tempfile.TemporaryDirectory()
        c, so = Path(self.dir.name) / "g.c", Path(self.dir.name) / "g.so"
        c.write_text(self.SRC % (Path(__file__).resolve().parent / "gesture.h"))
        subprocess.run(["cc", "-std=c99", "-O2", "-shared", "-fPIC", "-o", str(so), str(c)], check=True)
        self.lib = ctypes.CDLL(str(so))

    def run(self, s, hz, hi):
        """([(ms, strokes, peak)], [|movement| of every sample])"""
        n = len(s); cap = n + 1
        flat = (ctypes.c_short * (3 * n + 1))(*[v for r in s for v in r[:3]])
        at, st, pk, mag = ((ctypes.c_int * cap)() for _ in range(4))
        k = self.lib.run(flat, n, int(hz), int(hi), at, st, pk, mag, cap)
        return [(s[at[i]][3], st[i], pk[i]) for i in range(k)], list(mag[:n])


    def fires(self, s, hz):
        """gestures the rule finds: [(ms, "forward" or "side")], dated by when it fires"""
        n = len(s); v = (ctypes.c_short * (3 * n + 1))(*[a for r in s for a in r[:3]]); kind = (ctypes.c_int * (n + 1))(); self.lib.rule(v, n, max(1, round(hz)), kind)
        return [(r[3], KINDS[k]) for r, k in zip(s, kind) if k]


def per_cue(events):
    """second fields of the events after each cue; an event is dated by its first field"""
    out = [[] for _ in range(CUES)]
    for ms, count, *_ in events: out[min(max(int(ms // CUE_MS), 0), CUES - 1)].append(count)
    return out


def replay(det, take, div):
    """events that fire, for each starting sample, with the take thinned to 1/div of its rate"""
    return [det.fires(take["s"][p::div], take["hz"] / div) for p in range(div)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file", type=Path); ap.add_argument("--csv", type=Path, help="also write the samples of each take as CSV into this directory")
    a = ap.parse_args(); mask, takes = parse(a.file.read_bytes()); det = Detector()
    print(f"{len(takes)} takes, sensor hub mask {mask:#010x}. x = along the forearm, z = out of the screen.\n")
    for i, t in enumerate(takes):
        s, w = t["s"], t["w"]; flags = " PARTIAL" * (t["flags"] & 1) + " LOG FULL" * (t["flags"] >> 1 & 1)
        print(f"#{i + 1} {LABELS[t['label']]}: asked {t['rate']} Hz, got {t['hz']:.1f} Hz (gyroscope {t['turn_hz']:.1f}), {len(s)} samples in {t['dur'] / 1000:.1f} s, {t['batch']:g} per batch{flags}")
        if not s: print("   no samples: the hub did not deliver at this rate"); continue
        mag = det.run(s, max(1, round(t["hz"])), 1200)[1]; found = det.fires(s, t["hz"])
        if t["label"] < GESTURES:
            for c in range(CUES):
                within = lambda r: c * CUE_MS <= r[3] < (c + 1) * CUE_MS
                print(f"   cue {c + 1}: towards -x {max((-r[0] / 100 for r in s if within(r)), default=0):4.0f}, -z {max((-r[2] / 100 for r in s if within(r)), default=0):4.0f}, movement {max((m for m, r in zip(mag, s) if within(r)), default=0) / 100:5.0f} m/s2, "
                      f"turn {max((abs(r[0]) for r in w if within(r)), default=0) / TURN_MUL:4.0f} rad/s   found {', '.join(per_cue(found)[c]) or '-'}")
        else:
            top = lambda v: (lambda o: f"95% {o[int(.95 * len(o))]:.0f}, 99% {o[int(.99 * len(o))]:.0f}, max {o[-1]:.0f}")(sorted(v)) if v else "none"
            print(f"   impact along the forearm, m/s2: {top([max(0, -r[0] / 100) for r in s])}\n   turn about the forearm, rad/s: {top([abs(r[0]) / TURN_MUL for r in w])}")
            print(f"   {'triggers' if LABELS[t['label']] == 'Screen off' else 'false triggers'}: {', '.join(f'{k} at {ms / 1000:.1f} s' for ms, k in found) or 'none'}")
        if t["label"] == 6: print(f"   screen-task ticks {t['ticks']} of about {t['dur'] // 50}: far fewer means that the screen was off")
        if a.csv:
            a.csv.mkdir(parents=True, exist_ok=True)
            (a.csv / f"take{i + 1:02d}.csv").write_text("ms,x,y,z,movement\n" + "".join(f"{r[3]:.0f},{r[0] / 100},{r[1] / 100},{r[2] / 100},{m / 100}\n" for r, m in zip(s, mag)))
            (a.csv / f"take{i + 1:02d}-turn.csv").write_text("ms,x,y,z\n" + "".join(f"{r[3]:.0f},{r[0] / TURN_MUL},{r[1] / TURN_MUL},{r[2] / TURN_MUL}\n" for r in w))
    full = [(i, t) for i, t in enumerate(takes) if t["rate"] == 100 and t["label"] < 6 and len(t["s"]) > 50]
    if not full: return
    print("\nReplay at lower rates. Gesture takes: forward / side gestures found, in % of the cues. Exercise and Walk: false triggers per minute.")
    print(f"{'take':16}" + "".join(f"{round(100 / d):>8} Hz" for d in DIVISORS))
    for i, t in full:
        row = []
        for d in DIVISORS:
            runs = replay(det, t, d); share = lambda kind: 100 * sum(c == [kind] for r in runs for c in per_cue(r)) // (len(runs) * CUES)
            row.append(f"{share('forward'):>6} /{share('side'):>3}" if t["label"] < GESTURES else f"{sum(map(len, runs)) / len(runs) * 60000 / max(1, t['dur']):>11.1f}")
        print(f"#{i + 1:<3}{LABELS[t['label']]:12}" + "".join(row))


if __name__ == "__main__": main()
