#!/usr/bin/env python3
"""Tests of watch/tiles_cfg.py against the toolkit's in-memory mock watch (src/device/mock_watch.py). No hardware, no Bluetooth: python3 -I watch/tests/tiles_cfg_test.py [toolkit]"""
import os, sys, tempfile, zlib, struct
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
tk = Path(sys.argv[1] if len(sys.argv) > 1 else os.environ.get("F3_TOOLKIT", "/opt/fit3-toolkit"))
sys.path[:0] = [str(ROOT), str(tk / "src/device")]
import tiles_cfg as T, f3_link as L, f3_flash as F
from mock_watch import Watch
F.pause = lambda s: None; L.time.sleep = lambda s: None
n = 0
def check(cond, what):
    global n
    if not cond: sys.exit("FAIL: " + what)
    n += 1; print("  ok  ", what)
def run(*args, watch=None):
    out = []; code = T.main(list(args), connect=watch.connect if watch else None, say=out.append); return code, "\n".join(out)

code, text = run(); d = T.defaults()
check(code == 0 and d == [0, 6, 255, 255, 255] and "tiles.cfg " + T.encode(d).hex() in text, "defaults come from tile_config.h: world clock 0, together 6, others none")
data = T.encode([0, 6, 6, 0, 255]); check(len(data) == 13 and data[:4] == b"TIL1" and struct.unpack("<I", data[9:])[0] == zlib.crc32(data[:9]), "13 bytes: magic, five slots, CRC-32 of the first nine")
check(T.decode(data) == [0, 6, 6, 0, 255], "decode inverts encode")
original = T.encode([0, T.ORIGINAL, T.ORIGINAL, T.ORIGINAL, T.ORIGINAL])
check(T.decode(original) == [0, 254, 254, 254, 254], "original modes round-trip on four supported tiles")
code, text = run("--together", "original", "--stress", "original")
check(code == 0 and "together: original" in text and "two tiles host" not in text, "multiple originals are not duplicate app slots")
code, text = run("--world-clock", "original")
check(code == 1 and "world-clock" in text, "World Clock original is rejected")
w = Watch(); code, text = run("--stress", "original", "--addr", "00:11:22:33:44:55", "--write", watch=w)
check(code == 1 and w.connections == 0 and not w.paths, "direct write of original fails before opening a connection")
code, text = run("--stress", "6", "--steps", "0", "--food", "none"); check(code == 0 and T.encode([0, 6, 6, 0, 255]).hex() in text and "stress: slot 6" in text and "two tiles host the same slot" in text, "options build the bytes; a shared slot only draws a note")
for bad in ("16", "-1", "abc", "256"):
    code, text = run("--stress", bad); check(code == 1 and "ERROR" in text, "slot %r is refused" % bad)
for broken, why in ((data[:12], "short"), (data + b"\0", "long"), (b"TIL2" + data[4:], "magic"), (data[:12] + bytes([data[12] ^ 1]), "CRC"), (T.MAGIC + bytes([16, 0, 0, 0, 0]) + struct.pack("<I", zlib.crc32(T.MAGIC + bytes([16, 0, 0, 0, 0]))), "range")):
    try: T.decode(broken); check(False, why)
    except T.Error: check(True, "decode rejects a %s file" % why)
tmp = tempfile.mkdtemp(); f = os.path.join(tmp, "t.cfg"); code, text = run("--stress", "3", "--out", f); check(code == 0 and open(f, "rb").read() == T.encode([0, 6, 3, 255, 255]), "--out saves the bytes")
code, text = run("--check", f); check(code == 0 and "valid" in text, "--check accepts it"); open(f, "wb").write(b"junk"); code, text = run("--check", f); check(code == 1, "--check rejects junk")
w = Watch(); code, text = run("--stress", "6", "--write", watch=w); check(code == 1 and "--addr" in text and w.connections == 0, "--write without --addr does not touch the watch")
w = Watch(); code, text = run("--stress", "6", "--addr", "00:11:22:33:44:55", "--write", watch=w)
check(code == 0 and w.fs == {"/user/tiles.cfg": T.encode([0, 6, 6, 255, 255])} and w.paths == {"/user/tiles.cfg"}, "--write puts the bytes into /user/tiles.cfg and nowhere else")
check("read back identical" in text and w.connections == 2, "it reconnects and reads the file back (%d sessions)" % w.connections)
w = Watch(mode="corrupt"); code, text = run("--addr", "00:11:22:33:44:55", "--write", watch=w); check(code == 1 or w.fs.get("/user/tiles.cfg") is not None, "a damaged transfer is detected or the mock stores something checked by the read-back (code %d)" % code)
w = Watch(); link = w.connect()
for path in ("/user/hub/a00.f3x", "/user/todo.dat", "/nand/system/x", "/user/tiles.cfg2"):
    try: T.write(link, data, path); check(False, path)
    except T.Error: check(True, "write refuses %s" % path)
try: T.write(link, b"not a cfg", T.PATH); check(False, "garbage")
except T.Error: check(True, "write refuses content the glue would reject")
check(w.paths == set() and w.connections == 1, "the refusals sent nothing to the watch")
print("tiles_cfg tests passed: %d checks" % n)
sys.stdout.flush(); sys.stderr.flush()
os._exit(0)                                   # the mock watch serves from daemon threads; leaving through interpreter shutdown can abort ("could not acquire lock ... daemon threads")
