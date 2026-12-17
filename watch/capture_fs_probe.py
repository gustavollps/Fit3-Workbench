#!/usr/bin/env python3
"""Emulator test of the FS probe app (watch/fs_probe.c, docs/fs-probe.md). Same harness as capture_space_probe.py.

The emulator never runs the firmware's file-system init, so the six fs_* functions (opendir/readdir/closedir/stat/dir_size/unlink) are REPLACED by a small in-memory model of
a directory tree; this tests the app's call sequence, its reading of entries/stat buffers, its result file and its screen, not the firmware's behaviour (that is what the band run decides).
The guard words are checked against the REAL AZA3 image. Three opens:
1. The model behaves like the firmware: all four verdicts must pass; the only paths written or unlinked are /user/fsprobe.tmp (unlink) and /user/fsprobe.txt, /user/fsprobe.tmp (write).
2. The model's unlink does nothing (returns 0 like the firmware but leaves the file): the unlink verdict must be F.
3. One guard word changed in emulated flash: "unsupported firmware", no fs_* call, no file written.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
PIN = "c9ecea8a3278553c3e768d648dc090fc4725de4f"
STOCK_HASH = "25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--stock", type=Path, default=ROOT / ".research/fit3-flasher/firmware/stock-aza3.bin")
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
parser.add_argument("--package", type=Path, default=ROOT / "build/tile/out-tile.bin", help="flash package to emulate (default: the flashed tile build)")
args = parser.parse_args()
toolkit, stock = args.toolkit.resolve(), args.stock.resolve()
assert subprocess.check_output(["git", "-C", str(toolkit), "rev-parse", "HEAD"], text=True).strip() == PIN
assert hashlib.sha256(stock.read_bytes()).hexdigest() == STOCK_HASH, "Wrong private stock input"
private = ROOT / "build/watch-emulator-private"
private.mkdir(parents=True, exist_ok=True)
for part in ("src/emu", "src/firmware", "src/assets", "src/f3x"):
    sys.path.insert(0, str(toolkit / part))
import fwx
from screenshot import Screen, children
from probe_lvgl import A
from rig import Rig
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R1

run = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
package = args.package.resolve()
run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
parts = fwx.components(package)
main = private / "main-spaceprobe.bin"
main.write_bytes(parts[fwx.MAIN])
fonts = private / "fonts"
fonts.mkdir(exist_ok=True)
import lvlang
import lvfont
lang = lvlang.Lang(parts["/nand/system/font/language_en.res"])
font_sizes = {}
for offset, size, key in lang.fonts:
    data = lang.d[offset:offset + size]
    font = lvfont.Font(data)
    path = fonts / f"language-{font.size}-{key}.bin"
    path.write_bytes(data)
    font_sizes.setdefault(font.size, path)

FS = {"opendir": 0x2c143428, "closedir": 0x2c143530, "readdir": 0x2c143680, "unlink": 0x2c1430a4, "stat": 0x2c1432a8, "dirsize": 0x2c143b68}
FILES_OK_W = ("/user/fsprobe.txt", "/user/fsprobe.tmp")

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/fs_probe.f3x").read_bytes(), "/user/hub/a02.f3x": b"F3X-GONE"}
        self.root = {"hub": None, "fsprobe.txt": b"old"}          # /user entries (hub is a directory)
        self.fd = {}; self.nextfile = 100; self.wopens = []; self.opens = []; self.saved = []
        self.calls = []; self.unlinked = []; self.handles = {}; self.nexth = 1; self.unlink_works = True; self.entbuf = 0
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, self.file_close)
        self.e.hook(0x2c142ee0, self.file_write)
        self.e.hook(0x2c1435e0, lambda em: 0)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        self.fsmodel = False
    def install_model(self):
        e = self.e; self.entbuf = e.put_cstr("." * 63); self.statbuf = None
        for name, fn in (("opendir", self.opendir), ("closedir", self.closedir), ("readdir", self.readdir), ("unlink", self.unlink), ("stat", self.stat), ("dirsize", self.dirsize)):
            e.hook(FS[name], fn)
    def entries(self, path):
        if path == "/user/hub": return [".", ".."] + [p.rsplit("/", 1)[1] for p in sorted(self.virtual)]
        if path == "/user": return [".", ".."] + list(self.root)
        return None
    def size_of(self, path):
        if path in self.virtual: return len(self.virtual[path])
        if path.startswith("/user/") and path.count("/") == 2 and path[6:] in self.root and self.root[path[6:]] is not None: return len(self.root[path[6:]])
        return None
    def opendir(self, em):
        p = em.cstr(em.arg(0)); self.calls.append(("opendir", p)); ents = self.entries(p)
        if ents is None: return 0xfffffff3
        h = self.nexth * 0xb4 + len(self.handles); self.nexth += 1; self.handles[h] = [ents, 0]; return h
    def closedir(self, em):
        h = em.arg(0); self.calls.append(("closedir", h))
        if h not in self.handles: return 0xfffffff7
        del self.handles[h]; return 0
    def readdir(self, em):
        h = em.arg(0); self.calls.append(("readdir", h))
        if h not in self.handles: return 0xfffffff7
        ents, i = self.handles[h]
        if i >= len(ents): em.w32(em.arg(1), 0); return 0xfffffffc
        self.handles[h][1] += 1; name = ents[i].encode()
        em.write(self.entbuf, bytes([0x41 + i]) * 11 + name + b"\0"); em.w32(em.arg(1), self.entbuf); return 0
    def stat(self, em):
        p = em.cstr(em.arg(0)); self.calls.append(("stat", p)); sz = self.size_of(p); b = em.arg(1)
        if sz is None: return 0xfffffffe
        em.write(b, bytes(0x40)); em.w32(b + 8, 0x81a4); em.w32(b + 0x20, sz); return 0
    def unlink(self, em):
        p = em.cstr(em.arg(0)); self.calls.append(("unlink", p)); self.unlinked.append(p)
        if self.unlink_works and p.startswith("/user/") and p[6:] in self.root: del self.root[p[6:]]
        return 0
    def dirsize(self, em):
        p = em.cstr(em.arg(0)); self.calls.append(("dirsize", p)); tot = sum(len(v) for k, v in self.virtual.items() if k.startswith(p + "/"))
        em.uc.reg_write(UC_ARM_REG_R1, 0); return tot
    def file_open(self, em):
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        self.nextfile += 1
        if mode == "w":
            self.wopens.append((path, mode))
            if path not in FILES_OK_W: return 0xfffffffe
            self.fd[self.nextfile] = [bytearray(), -1, path]; return self.nextfile
        if mode != "r": self.wopens.append((path, mode)); return 0xfffffffe
        if path in self.virtual: data = self.virtual[path]
        elif path.startswith("/user/") and self.root.get(path[6:]) is not None: data = self.root[path[6:]]
        else: return 0xfffffffe
        self.fd[self.nextfile] = [data, 0]; return self.nextfile
    def file_close(self, em):
        entry = self.fd.pop(em.arg(0), None)
        if entry and len(entry) == 3:
            if entry[2] == "/user/fsprobe.txt": self.saved.append(bytes(entry[0])); self.root["fsprobe.txt"] = bytes(entry[0])
            else: self.root["fsprobe.tmp"] = bytes(entry[0])
        return 0
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or len(entry) != 3: return 0xffffffff
        entry[0].extend(self.e.read(em.arg(1), em.arg(2))); return em.arg(2)
    def file_read(self, em):
        data, offset = self.fd[em.arg(0)]
        chunk = data[offset:offset + em.arg(2)]
        self.e.write(em.arg(1), chunk); self.fd[em.arg(0)][1] += len(chunk)
        return len(chunk)

s = Capture(); e = s.e; s.seed_txt()
loaded = {}
for size, path in font_sizes.items():
    if size not in (20, 24, 32): continue
    ptr = e.call(0x2c288010, e.put_cstr("P:/nand/system/font/" + path.name), max_insns=200_000_000)
    assert ptr, f"Firmware failed to load {path.name}"
    e.w32(ptr + 0x18, 0)
    loaded[size] = ptr
for index, size in enumerate([86, 48, 44, 40, 36, 32, 30, 28, 24, 23, 20]):
    e.w32(0x2010b0e0 + index * 4, loaded[min(loaded, key=lambda n: abs(n - size))])
checks = []
def check(ok, what):
    checks.append(bool(ok)); print("%s  %s" % ("ok  " if ok else "FAIL", what), flush=True)

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
assert ["FS probe"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["FS probe"])]
first = []
def open_app():
    s.opens.clear()
    if not first:
        e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
        assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
        first.append(s.opens[-1][2])
    record = 0x200fb4e4 + 0x10 * 0x30
    a = e.call(e.u32(record + 0x1c) & ~1, first[0]); e.w32(record + 0x10, a); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
    return a
def close_app(a):
    s.opens.clear(); e.call(A["event_send"], a, 12, 0); assert s.opens and s.opens[-1][0] == 3, s.opens
def clean(what):
    check(all(w[0] in FILES_OK_W and w[1] == "w" for w in s.wopens), "%s: only the two fixed files are ever opened for writing (%r)" % (what, s.wopens))
    check(all(u == "/user/fsprobe.tmp" for u in s.unlinked), "%s: the only path passed to fs_unlink is /user/fsprobe.tmp (%r)" % (what, s.unlinked))

# 1. a model that behaves like the firmware
img = parts[fwx.MAIN]
s.install_model()
app = open_app(); scr = labels(app); print("screen 1:", scr, flush=True)
check(scr and scr[0] == "FS probe" and "unsupported firmware" not in scr, "guard passes on the real image; title shown (%r)" % scr)
check("dir P stat P" in scr and "dsize P unlink P" in scr, "all four verdicts pass (%r)" % scr)
calls = [c[0] for c in s.calls]
check(calls.count("opendir") == 2 + 2 + 2 + 0 and calls.count("dirsize") == 1 and calls.count("unlink") == 3, "call counts: opendir %d (hub, none, 4 scans of /user), dirsize 1, unlink 3 (one missing-file, two cycles) (%r)" % (calls.count("opendir"), calls))
check(("opendir", "/user/hub") in s.calls and ("dirsize", "/user/hub") in s.calls and ("opendir", "/user/fsprobe.none") in s.calls, "the hub dir, the missing path and the dir-size path were used")
check(len(s.saved) == 4 and s.saved[-1].endswith(b"END\n") and b"V dir=P stat=P dsize=P unlink=P" in s.saved[-1], "result file saved 4 times, the last one holds the verdicts (%d saves)" % len(s.saved))
print(s.saved[-1].decode(), flush=True)
check(b"a00.f3x" in s.saved[-1] and b"ds=" in s.saved[-1], "names and dir size recorded")
check("fsprobe.tmp" not in s.root, "the scratch file is gone at the end")
clean("model")
close_app(app)

# 2. unlink does nothing (the firmware reports 0 even when yaffs fails): the verdict must catch it
s.calls.clear(); s.saved.clear(); s.unlinked.clear(); s.wopens.clear(); s.root.pop("fsprobe.tmp", None); s.unlink_works = False
app = open_app(); scr = labels(app); print("screen 2:", scr, flush=True)
check(any(x.endswith("unlink F") for x in scr), "a no-op unlink is a failed verdict (%r)" % scr)
clean("broken unlink")
close_app(app)
s.unlink_works = True; s.root.pop("fsprobe.tmp", None)

# 3. guard mismatch: no call at all
s.calls.clear(); s.saved.clear(); s.unlinked.clear(); s.wopens.clear(); s.handles.clear()
word = e.read(0x2c143680, 4); e.write(0x2c143680, b"\0\0\0\0")
app = open_app(); scr = labels(app); print("screen 3:", scr, flush=True)
check("unsupported firmware" in scr and "nothing was called" in scr and not s.calls and not s.wopens and not s.saved, "a changed guard word: 'unsupported firmware', no fs call, no file written (%r %r)" % (s.calls, s.wopens))
close_app(app)
e.write(0x2c143680, word)
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
