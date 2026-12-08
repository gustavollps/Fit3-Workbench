import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import sbcpack

assert sbcpack.frame_len(0xBD, 35) == 83 and sbcpack.frame_len(0xBD, 53) == 119
frame = bytes([0x9C, 0xBD, 35, 0]) + bytes(79)
out = sbcpack.pack(frame * 5 + frame[:10], "Song", "Band")           # trailing partial frame dropped
assert out[:4] == b"F3SB" and out[4:8] == bytes([1, 0xBD, 35, 0])
assert out[8:12] == (5).to_bytes(4, "little") and out[12:14] == (83).to_bytes(2, "little")
assert out[16:20] == b"Song" and out[48:52] == b"Band" and len(out) == 80 + 5 * 83
for bad, why in ((b"\x00" * 100, "sync"), (bytes([0x9C, 0x7D, 35, 0]) + bytes(200), "params"),
                 (frame + bytes([0x9C, 0xBD, 36, 0]) + bytes(79), "constant")):
    try:
        sbcpack.pack(bad, "t", "a"); raise SystemExit("accepted bad " + why)
    except ValueError:
        pass
print("sbcpack_test ok")

# ---- v2 (Opus): the packer, its refusals, and the fixture the C test opusengine_test reads ----
import struct
VEC = os.path.join(os.path.dirname(__file__), "..", "codec-study", "tests", "vec12.f3oc")
pk, skip = sbcpack.f3oc_packets(open(VEC, "rb").read())
assert len(pk) == 12 and skip == 312 and all(p[0] == 0xFC for p in pk)
out = sbcpack.pack_opus(pk, skip, "Opus", "Band")
big = max(len(p) for p in pk)
assert out[:4] == b"F3SB" and out[4:8] == bytes([2, 0xFD, 35, 1]) and struct.unpack_from("<IHH", out, 8) == (12, big, 312)
assert out[16:20] == b"Opus" and out[48:52] == b"Band" and len(out) == 80 + sum(2 + len(p) for p in pk)
assert struct.unpack_from("<H", out, 80)[0] == len(pk[0]) and out[82] == 0xFC
assert sbcpack.pack_any(open(VEC, "rb").read(), "Opus", "Band") == out         # an F3OC file is told apart from SBC by its magic
for bad, why in (([], "empty"), ([b"\xf8" + bytes(10)], "toc"), ([b"\xfc"], "one byte"), ([b"\xfc" + bytes(2000)], "too big")):
    try:
        sbcpack.pack_opus(bad, 0, "t", "a"); raise SystemExit("accepted bad opus " + why)
    except ValueError:
        pass
for kw in ({"bitpool": 54}, {"bitpool": 1}):
    try:
        sbcpack.pack_opus(pk, 0, "t", "a", **kw); raise SystemExit("accepted bad bitpool")
    except ValueError:
        pass
try:
    sbcpack.pack_opus(pk, 960, "t", "a"); raise SystemExit("accepted a pre-skip of a whole packet")
except ValueError:
    pass
f3oc = open(VEC, "rb").read()
for off, val, why in ((6, 0xF8, "toc"), (5, 1, "channels"), (8, 44100 & 0xFF, "rate"), (4, 2, "version")):
    b = bytearray(f3oc); b[off] = val
    try:
        sbcpack.f3oc_packets(bytes(b)); raise SystemExit("accepted a bad F3OC (" + why + ")")
    except ValueError:
        pass
try:
    sbcpack.f3oc_packets(f3oc + b"\0"); raise SystemExit("accepted trailing bytes")
except ValueError:
    pass
if len(sys.argv) == 3 and sys.argv[1] == "--write-fixture":       # the host engine test: vec12's packets 40 times over (480 packets = 9.6 s), as a v2 file
    os.makedirs(os.path.dirname(sys.argv[2]), exist_ok=True)
    open(sys.argv[2], "wb").write(sbcpack.pack_opus(pk * 40, skip, "Opus loop", "vec12"))
print("sbcpack_test v2 ok")
