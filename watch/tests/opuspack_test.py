"""opuspack.py (Ogg Opus -> F3OC): layout, the CELT-only 20 ms stereo check, packet reassembly across Ogg pages. Run from watch/: python3 -I tests/opuspack_test.py"""
import os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "codec-study"))
import opuspack


def page(packets, serial=1, seq=0, continued=False, last_partial=False):
    """one Ogg page holding whole packets (lacing computed here); last_partial: the last packet does not end on this page (lacing ends with 255)"""
    lacing = bytearray()
    for i, p in enumerate(packets):
        n = len(p)
        while n >= 255:
            lacing.append(255); n -= 255
        if not (last_partial and i == len(packets) - 1):
            lacing.append(n)
    body = b"".join(packets)
    return b"OggS" + bytes([0, 1 if continued else 0]) + bytes(8) + struct.pack("<II", serial, seq) + bytes(4) + bytes([len(lacing)]) + bytes(lacing) + body


def head(ch=2, pre_skip=312, family=0):
    return b"OpusHead" + bytes([1, ch]) + struct.pack("<HIhB", pre_skip, 48000, 0, family)


def stream(packets, **kw):
    return page([head(**kw)]) + page([b"OpusTags" + bytes(8)], seq=1) + page(packets, seq=2)


good = [bytes([0xFC]) + bytes(range(i, i + 60 + i)) for i in range(5)]
out, rate, n = opuspack.pack(stream(good))
assert n == 5 and rate == 48000 and out[:4] == b"F3OC" and out[4] == 1 and out[5] == 2 and out[6] == 0xFC
assert struct.unpack_from("<IHHII", out, 8) == (48000, 960, 312, 5, len(out) - 32) and out[24:32] == bytes(8)
pos = 32
for p in good:
    l = struct.unpack_from("<H", out, pos)[0]; assert out[pos + 2:pos + 2 + l] == p; pos += 2 + l
assert pos == len(out)
assert opuspack.pack(stream(good), max_packets=2)[2] == 2

# a packet longer than 255 bytes (several lacing values) and one continued across two pages
big = bytes([0xFC]) + bytes(range(256)) * 3
two = page([head()]) + page([b"OpusTags" + bytes(8)], seq=1) + page([good[0], big[:510]], seq=2, last_partial=True) + page([big[510:], good[1]], seq=3, continued=True)
out2, _, n2 = opuspack.pack(two)
assert n2 == 3 and big in out2

for bad, why in ((stream([bytes([0xF8]) + bytes(40)]), "mono TOC in a stereo stream"), (stream([bytes([0xFD]) + bytes(40)]), "two-frame code"),
                 (stream([bytes([0x78]) + bytes(40)]), "SILK TOC"), (stream(good, ch=1), "mono stream with stereo packets"), (stream(good, family=1), "mapping family 1"),
                 (stream(good, ch=3), "3 channels"), (page([b"junk"]) * 3, "not Ogg Opus"), (b"x" * 40, "no Ogg sync")):
    try:
        opuspack.pack(bad); raise SystemExit("accepted: " + why)
    except ValueError:
        pass
out3, _, _ = opuspack.pack(stream([bytes([0xF8]) + bytes(30)], ch=1))                 # a mono CELT 20 ms stream is accepted with its own TOC
assert out3[5] == 1 and out3[6] == 0xF8
print("opuspack_test ok")
