#!/usr/bin/env python3
"""Host proof that the band's fixed-point CELT decode is correct: decode CLIP.opus with ffmpeg's libopus (float build of libopus, the reference) and
compare with the s16le PCM from opus_host (or from the ARM plugin run in the emulator). Pure Python 3 (array module), no numpy needed.
Usage: compare_opus.py CLIP.opus MINE.s16le [--max-diff N] [--min-snr DB]    exit 0 when within the tolerances
Alignment: ffmpeg drops the Opus pre-skip (312 samples); MINE is the raw decoder output, so its first pre_skip samples are dropped here."""
import argparse, array, math, subprocess, sys

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("opus"); ap.add_argument("mine")
    ap.add_argument("--pre-skip", type=int, default=312); ap.add_argument("--max-diff", type=int, default=64); ap.add_argument("--min-snr", type=float, default=60.0)
    a = ap.parse_args()
    ref = subprocess.run(["ffmpeg", "-v", "error", "-c:a", "libopus", "-i", a.opus, "-f", "s16le", "-ar", "48000", "-ac", "2", "-"], capture_output=True, check=True).stdout
    r = array.array("h"); r.frombytes(ref[:len(ref) // 2 * 2])
    m = array.array("h"); raw = open(a.mine, "rb").read(); m.frombytes(raw[:len(raw) // 2 * 2])
    m = m[a.pre_skip * 2:]
    n = min(len(r), len(m))
    if abs(len(r) - len(m)) > 2 * 960:
        sys.exit("length mismatch: ffmpeg %d samples, mine %d" % (len(r) // 2, len(m) // 2))
    sig = err = 0; mx = 0; hist = [0] * 5
    for i in range(n):
        d = m[i] - r[i]; ad = abs(d); err += d * d; sig += r[i] * r[i]
        if ad > mx: mx = ad
        hist[min(ad, 4)] += 1
    snr = 10 * math.log10(sig / err) if err else float("inf")
    print("compared %d samples (%.2f s stereo): max |diff| %d LSB, SNR %.1f dB, |diff| histogram 0/1/2/3/4+: %s, ref rms %.1f, mine rms %.1f"
          % (n // 2, n / 2 / 48000, mx, snr, hist, math.sqrt(sig / n), math.sqrt(sum(x * x for x in m[:n]) / n)))
    ok = mx <= a.max_diff and snr >= a.min_snr
    print("PASS" if ok else "FAIL"); return 0 if ok else 1

if __name__ == "__main__": sys.exit(main())
