#!/usr/bin/env python3
"""Host check of the companion's Opus encoder output (opus_enc_host, built by build_enc_host.sh): decodes the F3OC packet file with
(a) ffmpeg's libopus (the float reference decoder; the packets are wrapped into Ogg here) and
(b) the band's fixed-point decoder output (opus_host / opus_host-int32, passed as MINE.s16le),
and compares both with the encoder's source PCM (s16le 48 kHz stereo): SNR and waveform correlation at the best alignment, plus packet statistics.
Pure Python 3, no numpy. Usage: check_encoder.py SRC.s16le CLIP.f3oc [MINE.s16le] [--min-snr DB] [--max-kbps K]   exit 0 when within the limits"""
import argparse, array, math, struct, subprocess, sys, tempfile, zlib

def ogg_crc_table():
    t = []
    for i in range(256):
        r = i << 24
        for _ in range(8): r = ((r << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if r & 0x80000000 else (r << 1) & 0xFFFFFFFF
        t.append(r)
    return t
CRC = ogg_crc_table()

def page(serial, seq, flags, gran, packet):
    lacing = bytearray([255] * (len(packet) // 255) + [len(packet) % 255])
    h = bytearray(b"OggS" + bytes([0, flags]) + struct.pack("<qIII", gran, serial, seq, 0) + bytes([len(lacing)]) + bytes(lacing))
    d = bytes(h) + packet; crc = 0
    for b in d: crc = ((crc << 8) & 0xFFFFFFFF) ^ CRC[((crc >> 24) & 255) ^ b]
    return d[:22] + struct.pack("<I", crc) + d[26:]

def f3oc_to_ogg(data):
    n, pre = struct.unpack_from("<I", data, 16)[0], struct.unpack_from("<H", data, 14)[0]
    out = page(1, 0, 2, 0, b"OpusHead" + bytes([1, 2]) + struct.pack("<HIhB", pre, 48000, 0, 0))
    out += page(1, 1, 0, 0, b"OpusTags" + struct.pack("<I", 4) + b"f3oc" + struct.pack("<I", 0))
    pos = 32
    for i in range(n):
        l = struct.unpack_from("<H", data, pos)[0]; pk = data[pos + 2:pos + 2 + l]; pos += 2 + l
        out += page(1, 2 + i, 4 if i == n - 1 else 0, (i + 1) * 960, pk)
    return out, n, pre

def load(raw):
    a = array.array("h"); a.frombytes(raw[:len(raw) // 2 * 2]); return a

def compare(name, src, dec, skip, search=range(-400, 401)):
    """SNR / correlation of dec (already starting at the source's first sample once `skip` samples are dropped) at the best lag in `search` (sample frames)."""
    best = None
    L = min(len(src) // 2, len(dec) // 2 - skip) - 2000
    probe = range(4000, min(L, 100000), 3)         # cheap lag search on a subset of left-channel samples
    for lag in search:
        s = d = c = 0
        for i in probe:
            x = src[2 * i]; y = dec[2 * (i + skip + lag)]; s += x * x; d += y * y; c += x * y
        if s and d and (best is None or c / math.sqrt(s * d) > best[1]): best = (lag, c / math.sqrt(s * d))
    lag = best[0]; sig = err = cross = dd = 0
    for i in range(0, L):
        for ch in (0, 1):
            x = src[2 * i + ch]; y = dec[2 * (i + skip + lag) + ch]; sig += x * x; err += (x - y) ** 2; cross += x * y; dd += y * y
    snr = 10 * math.log10(sig / err) if err else float("inf")
    corr = cross / math.sqrt(sig * dd)
    print(f"{name}: best lag {lag:+d} samples (0 = pre_skip exact), SNR {snr:.1f} dB, correlation {corr:.5f}, compared {L / 48000:.2f} s")
    return snr, corr, lag

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("src"); ap.add_argument("f3oc"); ap.add_argument("mine", nargs="?")
    ap.add_argument("--min-snr", type=float, default=10.0); ap.add_argument("--max-kbps", type=float, default=110.0)
    a = ap.parse_args()
    src = load(open(a.src, "rb").read()); data = open(a.f3oc, "rb").read()
    ogg, n, pre = f3oc_to_ogg(data)
    sizes = []; pos = 32
    for i in range(n):
        l = struct.unpack_from("<H", data, pos)[0]; sizes.append(l); pos += 2 + l
    kbps = (sum(sizes)) * 8 / (n * 0.02) / 1000
    print(f"{n} packets, {min(sizes)}..{max(sizes)} bytes, {kbps:.1f} kbps with TOC, pre_skip {pre}")
    with tempfile.NamedTemporaryFile(suffix=".opus") as t:
        t.write(ogg); t.flush()
        ref = load(subprocess.run(["ffmpeg", "-v", "error", "-c:a", "libopus", "-i", t.name, "-f", "s16le", "-ar", "48000", "-ac", "2", "-"], capture_output=True, check=True).stdout)
    ok = kbps <= a.max_kbps and max(sizes) <= 2000
    s, c, lag = compare("libopus (ffmpeg, pre-skip dropped by ffmpeg)", src, ref, 0)
    ok &= s >= a.min_snr and abs(lag) <= 1
    if a.mine:
        s, c, lag = compare("band fixed-point decoder (pre-skip dropped here)", src, load(open(a.mine, "rb").read()), pre)
        ok &= s >= a.min_snr and abs(lag) <= 1
        mine = load(open(a.mine, "rb").read())[pre * 2:]; n2 = min(len(ref), len(mine)); sig = err = mx = 0
        for i in range(n2):
            d = mine[i] - ref[i]; err += d * d; sig += ref[i] * ref[i]; mx = max(mx, abs(d))
        snr = 10 * math.log10(sig / err) if err else float("inf")
        print(f"band decoder vs libopus decoder on the same packets: max |diff| {mx} LSB, SNR {snr:.1f} dB over {n2 // 2} sample frames")
        ok &= snr >= 60 and mx <= 64
    print("PASS" if ok else "FAIL"); return 0 if ok else 1

if __name__ == "__main__": sys.exit(main())
