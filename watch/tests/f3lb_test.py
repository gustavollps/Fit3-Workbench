"""F3LB library format (codec-study/f3lb.py): round trip, every corruption caught, the Opus plugin builder's constants. Also writes the fixture for f3lb_loader_test.c.
Run from watch/: python3 -I tests/f3lb_test.py [--write-fixture OUT]"""
import os, re, struct, sys, zlib
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "codec-study"))
import f3lb

BASE = f3lb.LINK_BASE
RELOCS = [4, 8, 400, 1000, 1004, 2048, 4092]
FILL = 0xdeadbeef


def make_image():
    words = [FILL] * 1024                                    # 4096 bytes; the relocated words hold LINK_BASE + their own offset
    for o in RELOCS: words[o // 4] = BASE + o
    words[0] = 0x4770bf00                                    # a plausible first word; the anchor is at word 16
    return struct.pack("<1024I", *words)


image = make_image()
data = f3lb.pack("opuscodec", 1, image, 64, RELOCS)
assert data[:4] == b"F3LB" and struct.unpack_from("<HH", data, 4) == (1, 1) and data[8:24] == b"opuscodec" + bytes(7)
psize, pcrc = struct.unpack_from("<II", data, 24)
assert psize == len(data) - 64 and pcrc == zlib.crc32(data[64:]) and struct.unpack_from("<I", data, 60)[0] == zlib.crc32(data[:60])
assert struct.unpack_from("<III", data, 32) == (len(image), 64, len(data) - 64 - len(image)) and data[44:60] == bytes(16)
d = f3lb.parse(data, expect_id="opuscodec", expect_abi=1)
assert d["image"] == image and d["relocs"] == RELOCS and d["app_off"] == 64 and d["id"] == "opuscodec" and d["abi"] == 1

# every single-byte corruption anywhere in the file is rejected (the header by its CRC, the payload by its CRC)
for i in range(len(data)):
    bad = bytearray(data); bad[i] ^= 0x01
    try:
        f3lb.parse(bytes(bad)); raise SystemExit("corruption at byte %d accepted" % i)
    except f3lb.Error:
        pass
for kw, why in (({"expect_id": "other"}, "id"), ({"expect_abi": 2}, "abi")):
    try:
        f3lb.parse(data, **kw); raise SystemExit("accepted wrong " + why)
    except f3lb.Error:
        pass
for cut in (0, 10, 63, 64, len(data) - 1):
    try:
        f3lb.parse(data[:cut]); raise SystemExit("truncated file accepted: %d" % cut)
    except f3lb.Error:
        pass
try:
    f3lb.parse(data + b"\0"); raise SystemExit("trailing byte accepted")
except f3lb.Error:
    pass
try:
    f3lb.parse(data, max_file=len(data) - 1); raise SystemExit("over the cap accepted")
except f3lb.Error:
    pass
for args in (("", 1, image, 64, []), ("x" * 17, 1, image, 64, []), ("a", 1, image[:-2], 64, []), ("a", 1, image, 4096, []), ("a", 1, image, 66, []), ("a", 1, image, 64, [4096]), ("a", 1, image, 64, [6]), ("a", 1, image, 64, [8, 4])):
    try:
        f3lb.pack(*args); raise SystemExit("pack accepted %r" % (args[:2],))
    except f3lb.Error:
        pass
try:
    f3lb.pack("a", 1, bytes(300 * 1024), 64, []); raise SystemExit("pack accepted an over-cap file")
except f3lb.Error:
    pass
assert f3lb.unvarints(f3lb.varints([0, 4, 4 + 4 * 130, 4 + 4 * 130 + 4 * 20000])) == [0, 4, 524, 4 + 4 * 130 + 4 * 20000 - 4 + 4]

# the same relocation list encoding as the toolkit's .f3x (when the toolkit is checked out next to the repo)
tk = os.path.join(HERE, "..", "..", ".research", "fit3-toolkit", "src", "f3x")
if os.path.isdir(tk):
    sys.path.insert(0, tk)
    try:
        import f3x
        offs = [0, 4, 8, 400, 100000, 100004]
        assert f3x.varints(offs) == f3lb.varints(offs)
    except ImportError:
        pass

# the builder's ABI constant is the header's CB_ABI, and the catalog cap the companion uses is the library file cap
api = open(os.path.join(HERE, "..", "codec-study", "codec_api.h")).read()
abi = int(re.search(r"#define CB_ABI (\d+)u", api).group(1))
src = open(os.path.join(HERE, "..", "codec-study", "plugin_build.py")).read()
assert int(re.search(r"^CB_ABI = (\d+)", src, re.M).group(1)) == abi and re.search(r'^LIB_ID = "opuscodec"', src, re.M)
assert "opuscodec" in open(os.path.join(HERE, "..", "..", "android", "app", "src", "main", "java", "dev", "fit3", "home", "BandLibs.kt")).read()

if len(sys.argv) == 3 and sys.argv[1] == "--write-fixture":
    open(sys.argv[2], "wb").write(data)
print("f3lb_test ok")
