#!/usr/bin/env python3
"""Independent check of the plugin's RMS/peak fields: recompute them from the decoder's s16le output (opus_host) exactly as run() defines them
(left channel, pass 1, per frame (sum of v*v >> 8) // 960, summed over frames, divided by the frame count; the band shows isqrt(rms)*16; peak |v|) and compare with a result line.
Usage: check_bench.py HOST.s16le 'rms 15522 peak 27567'   (the numbers from bench_host or from the emulator run)"""
import array, sys
pcm = array.array("h"); pcm.frombytes(open(sys.argv[1], "rb").read())
left = pcm[0::2]; frames = len(left) // 960; msq = 0; pk = 0
for f in range(frames):
    blk = 0
    for v in left[f * 960:(f + 1) * 960]:
        blk += v * v; pk = max(pk, abs(v))
    msq += (blk >> 8) // 960
rms = msq // frames
want = dict(zip(sys.argv[2].split()[0::2], map(int, sys.argv[2].split()[1::2])))
print("expected rms %d peak %d, got %s" % (rms, pk, want))
sys.exit(0 if (want.get("rms"), want.get("peak")) == (rms, pk) else 1)
