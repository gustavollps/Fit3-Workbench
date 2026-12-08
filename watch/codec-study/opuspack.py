#!/usr/bin/env python3
"""Ogg Opus -> F3OC packet container for the band Opus benchmark (host tool, pure Python, no libraries).

F3OC layout (little endian):
  0 "F3OC" | 4 ver u8 (1) | 5 channels u8 | 6 toc u8 (the TOC byte every packet must start with) | 7 reserved u8
  8 sample_rate u32 (always 48000) | 12 frame_samples u16 (960 = 20 ms) | 14 pre_skip u16 | 16 packets u32 | 20 data_bytes u32 | 24 reserved[8]
  32 packets: u16 length, then that many bytes (the Opus packet, TOC byte first)
The packer refuses a stream that is not 48 kHz-framed CELT-only fullband 20 ms single-frame packets (TOC 0xFC stereo, 0xF8 mono):
the band decoder is CELT-only (no SILK, no hybrid) and the benchmark times one fixed frame size.
Usage: opuspack.py IN.opus OUT.f3oc [--max-packets N]"""
import argparse, struct, sys

TOC_STEREO, TOC_MONO = 0xFC, 0xF8      # config 31 (CELT FB 20 ms), s = channels - 1, c = 0 (one frame per packet)


def ogg_packets(data):
    """Yield (packet_bytes) in order, reassembling packets that continue across Ogg pages."""
    pos, cur = 0, b""
    while pos + 27 <= len(data):
        if data[pos:pos + 4] != b"OggS":
            raise ValueError(f"lost Ogg sync at byte {pos}")
        nseg = data[pos + 26]
        lacing = data[pos + 27:pos + 27 + nseg]
        body = pos + 27 + nseg
        for lv in lacing:
            cur += data[body:body + lv]; body += lv
            if lv < 255:
                yield cur; cur = b""
        pos = body
    if cur:
        yield cur


def pack(data, max_packets=None):
    pk = list(ogg_packets(data))
    if len(pk) < 3 or pk[0][:8] != b"OpusHead" or pk[1][:8] != b"OpusTags":
        raise ValueError("not an Ogg Opus stream")
    head = pk[0]
    ch, pre_skip, rate = head[9], struct.unpack_from("<H", head, 10)[0], struct.unpack_from("<I", head, 12)[0]
    if ch not in (1, 2) or head[18] != 0:
        raise ValueError(f"unsupported channels {ch} / mapping family {head[18]} (need mono or stereo, family 0)")
    toc = TOC_STEREO if ch == 2 else TOC_MONO
    audio = pk[2:]
    if max_packets:
        audio = audio[:max_packets]
    for i, p in enumerate(audio):
        if not p or p[0] != toc:
            raise ValueError(f"packet {i} has TOC {p[0] if p else -1:#04x}, need {toc:#04x} (CELT-only, fullband, 20 ms, one frame): re-encode with -application audio -frame_duration 20 (or lowdelay)")
        if len(p) > 0xFFFF:
            raise ValueError("packet too long")
    body = b"".join(struct.pack("<H", len(p)) + p for p in audio)
    out = b"F3OC" + bytes([1, ch, toc, 0]) + struct.pack("<IHHII", 48000, 960, pre_skip, len(audio), len(body)) + bytes(8)
    assert len(out) == 32
    return out + body, rate, len(audio)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("src"); ap.add_argument("dst"); ap.add_argument("--max-packets", type=int)
    a = ap.parse_args()
    try:
        out, rate, n = pack(open(a.src, "rb").read(), a.max_packets)
    except ValueError as e:
        sys.exit(f"opuspack: {e}")
    open(a.dst, "wb").write(out)
    secs = n * 0.02
    print(f"{a.dst}: {len(out)} bytes, {n} packets = {secs:.2f} s, {(len(out) - 32 - 2 * n) * 8 / secs / 1000:.1f} kbps payload (input rate field {rate})")


if __name__ == "__main__":
    main()
