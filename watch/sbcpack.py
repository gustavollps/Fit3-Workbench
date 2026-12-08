#!/usr/bin/env python3
"""Wrap a raw SBC frame stream (e.g. from `sbcenc` or ffmpeg `-f sbc`) into a band music slot file (.f3sb v1), or an Opus stream into a v2 file.

v1: the band expects 44.1 kHz, joint stereo, 16 blocks, 8 subbands, loudness allocation (frame header byte 1 = 0xBD);
this tool refuses anything else, and checks that every frame has the same length and sync byte.
v2 (Opus, docs/music-opus.md "File format v2"): input is an Ogg Opus file or an F3OC packet file (codec-study/opuspack.py: 48 kHz stereo CELT-only 20 ms packets, TOC 0xFC);
the packets are stored as u16 length + packet, and the header names the SBC stream the band encodes from them (0xFD: 48 kHz, joint, 16 blocks, 8 subbands, loudness, bitpool --bitpool, default 35).
Layout: watch/sbc_file.h. Usage: sbcpack.py IN OUT.f3sb --title T --artist A   (IN: .sbc = v1, Ogg Opus or .f3oc = v2, told apart by the first bytes)
Encode example: ffmpeg -i in.mp3 -ar 44100 -ac 2 -c:a sbc -b:a 229k -f sbc in.sbc (check the bitpool it picked);
  ffmpeg -i in.mp3 -ar 48000 -ac 2 -c:a libopus -b:a 96k -vbr constrained -application audio -frame_duration 20 in.opus"""
import argparse, struct, sys
from pathlib import Path

OUR_B1 = 0xBD
OPUS_B1 = 0xFD          # 48 kHz, 16 blocks, joint stereo, loudness, 8 subbands: what the band encodes the decoded Opus to
OPUS_TOC = 0xFC
OPUS_PKT_MAX = 2000     # sbc_file.h SBF_OPUS_PKT_MAX
SLOT_BYTES = 32 * 1024 * 1024
HEADER = 80


def frame_len(b1, bitpool):
    blocks = (4, 8, 12, 16)[(b1 >> 4) & 3]
    mode = (b1 >> 2) & 3
    sb = 8 if b1 & 1 else 4
    ch = 1 if mode == 0 else 2
    bits = blocks * bitpool * (2 if mode == 1 else 1) + (sb if mode == 3 else 0)
    return 4 + sb * ch // 2 + (bits + 7) // 8


def pack(data, title, artist):
    if len(data) < 4 or data[0] != 0x9C:
        raise ValueError("not an SBC stream (no 0x9C sync byte)")
    b1, bitpool = data[1], data[2]
    if b1 != OUR_B1:
        raise ValueError(f"unsupported SBC parameters, header byte 1 is {b1:#04x}, need {OUR_B1:#04x}")
    flen = frame_len(b1, bitpool)
    if len(data) % flen:
        data = data[: len(data) - len(data) % flen]       # drop a trailing partial frame
    frames = len(data) // flen
    for i in range(frames):
        o = i * flen
        if data[o] != 0x9C or data[o + 1] != b1 or data[o + 2] != bitpool:
            raise ValueError(f"frame {i} does not match the first frame (stream is not constant)")
    if HEADER + len(data) > SLOT_BYTES:
        raise ValueError(f"{HEADER + len(data)} bytes exceed the {SLOT_BYTES} byte slot cap")
    head = b"F3SB" + bytes([1, b1, bitpool, 0]) + struct.pack("<IHH", frames, flen, 0)
    head += title.encode("ascii", "replace")[:32].ljust(32, b"\0") + artist.encode("ascii", "replace")[:32].ljust(32, b"\0")
    assert len(head) == HEADER
    return head + data


def f3oc_packets(data):
    """-> (packets, pre_skip) from an F3OC file (watch/codec-study/opuspack.py); refuses anything but 48 kHz stereo CELT-only 20 ms packets"""
    if len(data) < 32 or data[:4] != b"F3OC":
        raise ValueError("not an F3OC file")
    ver, ch, toc = data[4], data[5], data[6]
    rate, frame, pre_skip, n, nbytes = struct.unpack_from("<IHHII", data, 8)
    if ver != 1 or ch != 2 or toc != OPUS_TOC or rate != 48000 or frame != 960:
        raise ValueError("need stereo 48 kHz CELT-only 20 ms packets (TOC 0xFC)")
    if nbytes != len(data) - 32 or n == 0:
        raise ValueError("F3OC sizes do not match the file")
    pk, pos = [], 32
    for i in range(n):
        if pos + 2 > len(data):
            raise ValueError("F3OC ends inside packet %d" % i)
        l = struct.unpack_from("<H", data, pos)[0]; pos += 2
        if l < 2 or pos + l > len(data) or data[pos] != toc:
            raise ValueError("F3OC packet %d is empty, truncated or not TOC 0xFC" % i)
        pk.append(data[pos:pos + l]); pos += l
    if pos != len(data):
        raise ValueError("trailing bytes after the last F3OC packet")
    return pk, pre_skip


def pack_opus(packets, pre_skip, title, artist, bitpool=35):
    """-> the bytes of a v2 .f3sb: header (sbc_file.h) + u16 length + packet per record"""
    if not packets:
        raise ValueError("no packets")
    if not 2 <= bitpool <= 53:
        raise ValueError("bitpool must be 2..53 (the frame must fit a 120 byte ring slot)")
    if pre_skip >= 960:
        raise ValueError("pre-skip must be under one packet")
    big = max(len(p) for p in packets)
    if big > OPUS_PKT_MAX or min(len(p) for p in packets) < 2 or any(p[0] != OPUS_TOC for p in packets):
        raise ValueError("packets must be 2..%d bytes and start with TOC 0xFC" % OPUS_PKT_MAX)
    body = b"".join(struct.pack("<H", len(p)) + p for p in packets)
    if HEADER + len(body) > SLOT_BYTES:
        raise ValueError(f"{HEADER + len(body)} bytes exceed the {SLOT_BYTES} byte slot cap")
    head = b"F3SB" + bytes([2, OPUS_B1, bitpool, 1]) + struct.pack("<IHH", len(packets), big, pre_skip)
    head += title.encode("ascii", "replace")[:32].ljust(32, b"\0") + artist.encode("ascii", "replace")[:32].ljust(32, b"\0")
    assert len(head) == HEADER
    return head + body


def pack_any(data, title, artist, bitpool=35):
    if data[:4] == b"OggS" or data[:4] == b"F3OC":
        if data[:4] == b"OggS":
            sys.path.insert(0, str(Path(__file__).resolve().parent / "codec-study"))
            import opuspack
            data = opuspack.pack(data)[0]
        pk, skip = f3oc_packets(data)
        return pack_opus(pk, skip, title, artist, bitpool)
    return pack(data, title, artist)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("src"); ap.add_argument("dst")
    ap.add_argument("--title", default="Untitled"); ap.add_argument("--artist", default="")
    ap.add_argument("--bitpool", type=int, default=35, help="Opus input only: the bitpool of the SBC the band encodes (default 35, the same as the companion)")
    a = ap.parse_args()
    try:
        out = pack_any(open(a.src, "rb").read(), a.title, a.artist, a.bitpool)
    except ValueError as e:
        sys.exit(f"sbcpack: {e}")
    open(a.dst, "wb").write(out)
    print(f"{a.dst}: {len(out)} bytes")


if __name__ == "__main__":
    main()
