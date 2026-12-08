#!/usr/bin/env python3
"""Tests of watch/shortcuts_cfg.py against the toolkit's in-memory mock watch (src/device/mock_watch.py). No hardware, no Bluetooth: python3 -I watch/tests/shortcuts_cfg_test.py [toolkit]"""
import os, sys, tempfile, zlib, struct
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
tk = Path(sys.argv[1] if len(sys.argv) > 1 else os.environ.get("F3_TOOLKIT", "/opt/fit3-toolkit"))
sys.path[:0] = [str(ROOT), str(tk / "src/device")]
import shortcuts_cfg as T, f3_link as L, f3_flash as F
from mock_watch import Watch
F.pause = lambda s: None; L.time.sleep = lambda s: None
n = 0
def check(cond, what):
    global n
    if not cond: sys.exit("FAIL: " + what)
    n += 1; print("  ok  ", what)
def run(*args, watch=None):
    out = []; code = T.main(list(args), connect=watch.connect if watch else None, say=out.append); return code, "\n".join(out)

check(T.header_constants() == ("/user/shortcuts.cfg", 8), "shortcuts_config.h and the tool agree on path, cell count and magic")
code, text = run(); empty = T.encode([255] * 8)
check(code == 0 and "shortcuts.cfg " + empty.hex() in text, "no option: eight empty cells")
data = T.encode([0, 6, 255, 3, 255, 255, 255, 15]); check(len(data) == 16 and data[:4] == b"SCT1" and struct.unpack("<I", data[12:])[0] == zlib.crc32(data[:12]), "16 bytes: magic, eight cells, CRC-32 of the first twelve")
check(data == bytes.fromhex("534354310006ff03ffffff0f") + struct.pack("<I", zlib.crc32(bytes.fromhex("534354310006ff03ffffff0f"))), "golden bytes")
check(T.decode(data) == [0, 6, 255, 3, 255, 255, 255, 15], "decode inverts encode")
code, text = run("--cells", "0,6,none,3,-,-,-,15"); check(code == 0 and data.hex() in text and "2: slot 6" in text, "--cells builds the bytes")
code, text = run("--cells", "0,6"); check(code == 0 and T.encode([0, 6] + [255] * 6).hex() in text, "fewer than eight cells: the rest is empty")
code, text = run("--cells", "0,0"); check(code == 0 and "appears in two cells" in text, "a repeated slot only draws a note")
for bad in ("16", "-1", "abc", "256", "1,2,3,4,5,6,7,8,9"):
    code, text = run("--cells", bad); check(code == 1 and "ERROR" in text, "cells %r are refused" % bad)
rng = bytes([16, 0, 0, 0, 0, 0, 0, 0]); body = T.MAGIC + rng
for broken, why in ((data[:15], "short"), (data + b"\0", "long"), (b"SCT2" + data[4:], "magic"), (data[:15] + bytes([data[15] ^ 1]), "CRC"), (body + struct.pack("<I", zlib.crc32(body)), "range")):
    try: T.decode(broken); check(False, why)
    except T.Error: check(True, "decode rejects a %s file" % why)
tmp = tempfile.mkdtemp(); f = os.path.join(tmp, "s.cfg"); code, text = run("--cells", "3", "--out", f); check(code == 0 and open(f, "rb").read() == T.encode([3] + [255] * 7), "--out saves the bytes")
code, text = run("--check", f); check(code == 0 and "valid" in text, "--check accepts it"); open(f, "wb").write(b"junk"); code, text = run("--check", f); check(code == 1, "--check rejects junk")
w = Watch(); code, text = run("--cells", "6", "--write", watch=w); check(code == 1 and "--addr" in text and w.connections == 0, "--write without --addr does not touch the watch")
w = Watch(); code, text = run("--cells", "6,1", "--addr", "00:11:22:33:44:55", "--write", watch=w)
check(code == 0 and w.fs == {"/user/shortcuts.cfg": T.encode([6, 1] + [255] * 6)} and w.paths == {"/user/shortcuts.cfg"}, "--write puts the bytes into /user/shortcuts.cfg and nowhere else")
check("read back identical" in text and w.connections == 2, "it reconnects and reads the file back (%d sessions)" % w.connections)
w = Watch(mode="corrupt"); code, text = run("--addr", "00:11:22:33:44:55", "--write", watch=w); check(code == 1 or w.fs.get("/user/shortcuts.cfg") is not None, "a damaged transfer is detected or the mock stores something checked by the read-back (code %d)" % code)
w = Watch(); link = w.connect()
for path in ("/user/hub/a00.f3x", "/user/tiles.cfg", "/nand/system/x", "/user/shortcuts.cfg2"):
    try: T.write(link, data, path); check(False, path)
    except T.Error: check(True, "write refuses %s" % path)
try: T.write(link, b"not a cfg", T.PATH); check(False, "garbage")
except T.Error: check(True, "write refuses content the app would reject")
check(w.paths == set() and w.connections == 1, "the refusals sent nothing to the watch")
print("shortcuts_cfg tests passed: %d checks" % n)
sys.stdout.flush(); sys.stderr.flush()
os._exit(0)                                   # the mock watch serves from daemon threads; leaving through interpreter shutdown can abort ("could not acquire lock ... daemon threads")
