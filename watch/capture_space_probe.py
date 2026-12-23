#!/usr/bin/env python3
"""Emulator test of the Storage manager app (formerly the Space probe) (a normal hub app: apps total + two usage bars) (watch/space_probe.c, docs/space-probe.md). Same harness as capture_flag_probe.py.

Three opens of the app in the toolkit emulator (the real AZA3 main image of the package; the emulator never runs the firmware's file-system init):
1. Nothing hooked on the free-space path: the app's guard must pass on the real image, it must call yaffs_freespace/yaffs_totalspace (0x2c29b792 / 0x2c29b858)
   for "/user" and "/nand" and the real firmware code must answer -1 (no yaffs device is registered in the emulator), shown as n/a.
2. Those two functions replaced by fake answers (made-up numbers) and the part byte 0x2010c9fc set to 1: the screen must show the formatted values.
3. One guard word changed in emulated flash: the screen must say "unsupported firmware" and neither function may be called.
Every run: at most one file opened for writing, /user/space.txt (the result file the companion reads; none when the guard fails), no other file, no call of the NAND-querying "remain space" functions 0x2c29895c / 0x2c29897c, the app's screen exists.
Emulator evidence only: the numbers are fake and say nothing about the band's free space.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
import argparse
import struct
import zlib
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

FS_FREE, FS_TOTAL, HAS_USER = 0x2c29b792, 0x2c29b858, 0x2010c9fc
NAND_QUERY = (0x2c29895c, 0x2c29897c)     # firmware "remain space" (query the NAND driver): must never run

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/space_probe.f3x").read_bytes()}
        self.fd = {}; self.nextfile = 100; self.writes = []; self.wopens = []; self.opens = []; self.fs = []; self.nandq = []
        self.e.hook(0x2c0c575c, self.file_open)
        self.e.hook(0x2c142dcc, self.file_read)
        self.e.hook(0x2c142c24, self.file_close)
        self.e.hook(0x2c142ee0, self.file_write)
        self.saved = []; self.stm = []; self.dcalls = []; self.dh = {}; self.dmax = 0; self.dnext = 1; self.dtree = {}
        self.e.hook(0x2c1435e0, lambda em: 0)
        self.e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        # observers (they do not replace the code): every entry of the free-space functions and of the NAND-querying ones
        for a in (FS_FREE, FS_TOTAL, *NAND_QUERY):
            for x in (a & ~1, (a & ~1) - 0x20000000):
                self.e.uc.hook_add(UC_HOOK_CODE, self.observe, begin=x, end=x)
        self.fake = None
    def observe(self, uc, addr, size, _):
        a = addr | 0x20000000 if addr < 0x20000000 else addr
        if a in NAND_QUERY: self.nandq.append(a); return
        if a in (FS_FREE, FS_TOTAL) and not self.fake: self.fs.append((a, self.e.cstr(self.e.arg(0))))
    def file_open(self, em):
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        self.nextfile += 1
        if mode == "w" and path in ("/user/space.txt", "/user/stm.res"): self.wopens.append((path, mode)); self.fd[self.nextfile] = [bytearray(), -1, path]; return self.nextfile
        if mode != "r": self.wopens.append((path, mode)); return 0xfffffffe
        if path not in self.virtual: return 0xfffffffe
        self.fd[self.nextfile] = [self.virtual[path], 0]; return self.nextfile
    # in-memory file tree for the Storage manager's walker (section 4); the unlink function is never hooked: a call would run the real firmware code and the run would show it
    def kids(self, path):
        if path not in self.dtree or not self.dtree[path][0]: return None
        return sorted(q.rsplit("/", 1)[1] for q in self.dtree if q != path and q.rsplit("/", 1)[0] == path)
    def m_open(self, em):
        p = em.cstr(em.arg(0)); self.dcalls.append(("opendir", p)); k = self.kids(p)
        if k is None: return 0xfffffffe
        h = self.dnext * 0xb4; self.dnext += 1; self.dh[h] = [k, 0, p]; self.dmax = max(self.dmax, len(self.dh)); return h
    def m_close(self, em):
        h = em.arg(0)
        if h not in self.dh: return 0xfffffff7
        del self.dh[h]; return 0
    def m_read(self, em):
        h = em.arg(0)
        if h not in self.dh: return 0xfffffff7
        k, i, p = self.dh[h]
        if i >= len(k): em.w32(em.arg(1), 0); return 0xfffffffc
        self.dh[h][1] += 1; em.write(self.entbuf, bytes(11) + k[i].encode() + b"\0"); em.w32(em.arg(1), self.entbuf); return 0
    def m_stat(self, em):
        p = em.cstr(em.arg(0)); self.dcalls.append(("stat", p)); b = em.arg(1)
        if p not in self.dtree: return 0xfffffffe
        d, sz = self.dtree[p]; em.write(b, bytes(0x40)); em.w32(b + 8, 0x41ed if d else 0x81a4); em.w32(b + 0x20, sz); return 0
    def m_dirsize(self, em):
        p = em.cstr(em.arg(0)); self.dcalls.append(("dirsize", p)); em.uc.reg_write(UC_ARM_REG_R1, 0)
        return sum(sz for q, (d, sz) in self.dtree.items() if not d and q.rsplit("/", 1)[0] == p)
    def file_close(self, em):
        entry = self.fd.pop(em.arg(0), None)
        if entry and len(entry) == 3: (self.stm if entry[2] == "/user/stm.res" else self.saved).append(bytes(entry[0]))
        return 0
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or len(entry) != 3: self.writes.append(em.arg(2)); return 0xffffffff
        self.writes.append(em.arg(2)); entry[0].extend(self.e.read(em.arg(1), em.arg(2))); return em.arg(2)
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
assert ["Storage manager"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Storage manager"])]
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
    # this harness never runs the app's destroy: delete its poll timer by hand (lv_timer_del 0x2c28a448) so a later section sees only its own app. lv_timer: period
    # u32 at +0, callback at +8 (thumb), user_data at +12 (the app state); the 400 ms period is unique to this app's timer.
    lo = 0x20000000; blob = e.read(lo, 0x600000); w = memoryview(blob).cast("I")
    for i in range(len(w) - 4):
        if w[i] == 400 and w[i + 2] & 1 and w[i + 3] >> 24 == 0x20 and w[i + 2] >> 24 == 0x20: e.call(0x2c28a448, lo + 4 * i)
def clean(what, saved=None):
    s.wopens[:] = [w for w in s.wopens if w[0] != "/user/stm.res"]
    check(all(w == ("/user/space.txt", "w") for w in s.wopens) and len(s.wopens) == (0 if saved is None else 1), "%s: only /user/space.txt is opened for writing, and only when expected (%r)" % (what, s.wopens))
    check(s.saved == ([] if saved is None else [saved]), "%s: result file content %r (expected %r)" % (what, s.saved, saved))
    s.wopens.clear(); s.writes.clear(); s.saved.clear()
    check(not s.nandq, "%s: the NAND-querying functions 0x2c29895c/0x2c29897c were not called (%r)" % (what, s.nandq))

# 1. the real firmware path. The emulator never runs the reset copy of .data, so the yaffs device list head 0x200fd89c (literal at 0x2c2998a8, read by the path
# resolver 0x2c299774) holds no list. Give it its .data initial value from the image (flash = RAM + 0x0c2b8d1c), which is the empty list (head points to itself):
# the state before the firmware's file-system init registers the devices.
img = parts[fwx.MAIN]; BASE, DELTA, HEAD = 0x2c080000, 0x0c2b8d1c, 0x200fd89c
init = img[HEAD + DELTA - BASE:HEAD + DELTA - BASE + 8]
check(init == HEAD.to_bytes(4, "little") * 2, "image .data initial value of the yaffs device list head 0x200fd89c is the empty list")
e.write(HEAD, init)
print("part byte 0x2010c9fc in the emulator: %d; yaffs lock 0x20137e40: %#x" % (e.u8(HAS_USER), e.u32(0x20137e40)), flush=True)
APPS_BYTES = sum(len(v) for v in s.virtual.values())
kb = lambda v: "%d.%d KB" % (v >> 10, (v & 1023) * 10 >> 10)
APPS = kb(APPS_BYTES) + ", 2 apps"
app = open_app(); scr = labels(app); print("screen 1:", scr, flush=True)
check(scr and scr[0] == "Storage manager" and "unsupported firmware" not in scr, "guard passes on the real image; title shown")
check(sorted(s.fs) == sorted([(FS_FREE, "/user"), (FS_TOTAL, "/user"), (FS_FREE, "/nand"), (FS_TOTAL, "/nand")]), "exactly four calls: free/total of /user and /nand (%r)" % [(hex(a), p) for a, p in s.fs])
check(APPS in scr and "not on this band" in scr, "no yaffs device in the emulator: the firmware answers -1, shown as 'not on this band' (%r)" % scr)
clean("real path", b"SP1 %d\nuser -1 -1\nnand -1 -1\n" % e.u8(HAS_USER))
close_app(app)

# 2. fake answers (made-up numbers) on a 256 MB part
nominal = 984 * 64 * 2048
fake = {"/user": (61440000, nominal), "/nand": (20000000, nominal)}
def answer(idx):
    def f(em):
        v = fake[em.cstr(em.arg(0))][idx] & 0xffffffffffffffff
        s.fs.append(((FS_FREE, FS_TOTAL)[idx], em.cstr(em.arg(0)))); em.uc.reg_write(UC_ARM_REG_R1, v >> 32); return v & 0xffffffff
    return f
s.fake = True; s.fs.clear(); keep = e.u8(HAS_USER); e.write(HAS_USER, b"\x01")
e.hook(FS_FREE, answer(0)); e.hook(FS_TOTAL, answer(1))
KA = {"on": 0, "hold": []}
e.hook(0x2c224f2c, lambda em: KA.__setitem__("on", KA["on"] + 1) or 0)
e.hook(0x2c224d60, lambda em: KA["hold"].append(em.arg(0)) or 0)
app = open_app(); scr = labels(app); print("screen 2:", scr, flush=True)
check(KA["hold"] == [1], "opening takes the screen-off hold exactly once (%r)" % KA["hold"])
coords = lambda o: tuple(e.i32(o + 0x14 + 4 * k) for k in range(4))
try: s.show(app); s.png(str(ROOT / "build/space-probe.png"), scale=1)
except Exception as ex: print("no screenshot:", ex)
boxes = [(coords(l), s.text(l)) for l in s.labels(app) if s.text(l)]
hs = sorted(set(c[3] - c[1] + 1 for c, _ in boxes[2:] if c[2] - c[0] < 250))
print("label heights:", hs, flush=True)
check(all(h <= 27 for h in hs), "every small text line is a single row (<= 27 px: no wrapping; heights %r)" % hs)
check(all(len(x) <= 27 for x in scr), "every text fits TXT_MAX - 1 characters")
check(scr[0] == "Storage manager" and APPS in scr, "title and apps total shown (%r)" % scr)
check("58.5 of 123.0 MiB free" in scr and "19.0 of 123.0 MiB free" in scr and "84.4% used" in scr and "52.3% used" in scr, "fake values formatted for both devices (%r)" % scr)
clean("fake values", b"SP1 1\nuser 61440000 128974848\nnand 20000000 128974848\n")
close_app(app)
fake["/user"] = (-1, -1); fake["/nand"] = (0xffffffff, 0x100000000)
app = open_app(); scr = labels(app); print("screen 2b:", scr, flush=True)
check("not on this band" in scr and "4095.9 of 4096.0 MiB free" in scr and "0.0% used" in scr, "-1 is n/a; 64-bit values above 2^32 survive the r0:r1 return (%r)" % scr)
clean("big values", b"SP1 1\nuser -1 -1\nnand 4294967295 4294967296\n")
close_app(app)

# 3. guard mismatch: no call at all
KA["on"] = 0; KA["hold"].clear(); s.fs.clear(); word = e.read(0x2c29b790, 4); e.write(0x2c29b790, b"\0\0\0\0")
app = open_app(); scr = labels(app); print("screen 3:", scr, flush=True)
check("unsupported firmware" in scr and "nothing was called" in scr and not s.fs, "a changed guard word: 'unsupported firmware', no free-space call (%r)" % s.fs)
clean("guard mismatch")
check(KA["hold"] == [] and KA["on"] == 0, "unsupported firmware: no keep-awake call at all (%r, %d)" % (KA["hold"], KA["on"]))
close_app(app)
e.write(0x2c29b790, word); e.write(HAS_USER, bytes([keep]))

# 4. the request/result files: a made-up file tree behind the fs functions, requests served through /user/stm.req. fs_unlink and mkdir_p are modelled in section 5 only;
# before that they must never run (a call would run the real firmware code or the boot-time stub and the run would show it).
FS = {"opendir": 0x2c143428, "closedir": 0x2c143530, "readdir": 0x2c143680, "stat": 0x2c1432a8, "dirsize": 0x2c143b68}
s.entbuf = e.put_cstr("." * 63)
for name, fn in (("opendir", s.m_open), ("closedir", s.m_close), ("readdir", s.m_read), ("stat", s.m_stat), ("dirsize", s.m_dirsize)): e.hook(FS[name], fn)
s.dtree = {"/user": (1, 0), "/user/hub": (1, 0), "/user/hub/a00.f3x": (0, 1000), "/user/hub/a01.f3x": (0, 2000), "/user/space.txt": (0, 300),
          "/user/deep": (1, 0), "/user/deep/l1": (1, 0), "/user/deep/l1/f1": (0, 5), "/nand": (1, 0), "/nand/log.txt": (0, 4096), "/nand/empty": (1, 0)}
def req(seq, op, off, path, crc_ok=True):
    b = bytearray(b"STQ1" + struct.pack("<IBBH", seq, op, 0, off) + path.encode().ljust(60, b"\0"))
    b += struct.pack("<I", zlib.crc32(bytes(b)) ^ (0 if crc_ok else 1)); assert len(b) == 76; return bytes(b)
def parse(b):
    assert b[:4] == b"STR1" and zlib.crc32(b[:-4]) == struct.unpack("<I", b[-4:])[0] and len(b) <= 40 + 32 * 46 + 4, b
    seq, st, op, off, cnt, tot, fl, code, dlo, dhi, rs, rv = struct.unpack("<IBBHHHHhIIII", b[4:36]); ents = []; q = 40
    for _ in range(cnt):
        f, n, sz = struct.unpack("<BBI", b[q:q + 6]); ents.append((b[q + 6:q + 6 + n].decode(), f, sz)); q += 6 + n
    assert q == len(b) - 4
    return dict(seq=seq, st=st, op=op, off=off, cnt=cnt, tot=tot, fl=fl, code=code, ds=dlo | dhi << 32, rs=rs, rv=rv, ents=ents)
def ticks(ms):
    for _ in range(ms // 100): s.tick += 100; e.call(0x2c28a46c, max_insns=4_000_000_000)
def serve(rq, what):
    s.stm.clear(); s.virtual["/user/stm.req"] = rq; ticks(1000)
    check(len(s.stm) == 1, "%s: exactly one result written (%d)" % (what, len(s.stm)))
    return parse(s.stm[-1]) if s.stm else None
s.fake = False; s.fs.clear(); s.stm.clear(); s.wopens.clear(); s.saved.clear(); s.virtual.pop("/user/stm.req", None)
s.stm.clear(); s.virtual["/user/stm.req"] = req(99, 1, 0, "/user"); ticks(600); s.stm.clear(); s.virtual.pop("/user/stm.req")
app = open_app(); scr = labels(app); print("screen 4:", scr, flush=True)
ticks(1000); check(not s.stm and not s.dcalls, "no request file: nothing answered, no fs call (%r)" % s.dcalls)
r = serve(req(1, 1, 0, "/user"), "LIST /user")
check(r and r["seq"] == 1 and r["st"] == 0 and r["op"] == 1 and r["tot"] == 3 and r["ds"] == 300 and sorted(r["ents"]) == [("deep", 1, 0), ("hub", 1, 3000), ("space.txt", 0, 300)], "LIST /user: three entries, directory sizes, dir_size 300 (%r)" % r)
s.stm.clear(); ticks(1000); check(not s.stm, "the same request is not answered twice")
r = serve(req(2, 1, 0, "/nand"), "LIST /nand")
check(r and sorted(r["ents"]) == [("empty", 1, 0), ("log.txt", 0, 4096)], "LIST /nand lists both entries (%r)" % r)
r = serve(req(3, 2, 0, "/user"), "SIZE /user")
check(r and r["st"] == 0 and r["rs"] == 3305 and r["rv"] == 7 and r["fl"] == 0, "SIZE /user: recursive sum 3305 over 7 entries (%r)" % r)
r = serve(req(4, 1, 0, "/user/../nand"), "LIST dotdot")
check(r and r["st"] == 2, "a '..' path is refused (status 2) (%r)" % r)
r = serve(req(5, 1, 0, "/etc"), "LIST /etc")
check(r and r["st"] == 2, "a path outside /user and /nand is refused (%r)" % r)
r = serve(req(6, 1, 0, "/user/missing"), "LIST missing")
check(r and r["st"] == 3 and r["code"] == -2, "a missing directory: open failed, code -2 (%r)" % r)
r = serve(req(7, 9, 0, "/user"), "bad op")
check(r and r["st"] == 4, "an unknown op is refused (%r)" % r)
bad = req(8, 1, 0, "/user", crc_ok=False); s.stm.clear(); s.virtual["/user/stm.req"] = bad; ticks(300)
check(not s.stm, "a request with a bad CRC is not answered on the first poll (it may be half written)")
KA["on"] = 0; ticks(1000); check(KA["on"] >= 2, "every poll tick calls keep_screen_on (%d in 1 s)" % KA["on"]); check(KA["hold"] == [1], "one hold from this open, none added while polling (%r)" % KA["hold"])
check(len(s.stm) == 1 and parse(s.stm[-1])["st"] == 1 and parse(s.stm[-1])["seq"] == 8, "the same bad request on the next poll is answered BAD_REQ")
check(s.dmax == 1, "never more than one directory handle open (%d)" % s.dmax)
check(all(c[1].startswith(("/user", "/nand")) for c in s.dcalls if len(c) > 1 and isinstance(c[1], str)), "every fs call is on /user or /nand")
check(all(w[0] in ("/user/space.txt", "/user/stm.res") and w[1] == "w" for w in s.wopens), "only /user/space.txt and /user/stm.res are opened for writing (%r)" % s.wopens)
check(not s.dh, "no handle is left open")
close_app(app)

# 5. DELETE and MKUP: fs_unlink (0x2c1430a4, returns 0 whatever happened) and mkdir_p (0x2c1435e0) modelled over the same tree; replay protection; the mkdir_p guard
s.dcalls.clear(); s.wopens.clear(); s.unlink_noop = False; s.mk_ret = 0
def m_unlink(em):
    p = em.cstr(em.arg(0)); s.dcalls.append(("unlink", p))
    if not s.unlink_noop: s.dtree.pop(p, None)
    return 0
def m_mkdir(em):
    p = em.cstr(em.arg(0)); s.dcalls.append(("mkdir_p", p))
    if s.mk_ret: return s.mk_ret & 0xffffffff
    s.dtree[p] = (1, 0); return 0
e.hook(0x2c1430a4, m_unlink); e.hook(0x2c1435e0, m_mkdir)
s.dtree["/user/up.bin"] = (0, 10); s.dtree["/user/deep/l1/f1"] = (0, 5)
unl = lambda: [c[1] for c in s.dcalls if c[0] == "unlink"]
mks = lambda: [c[1] for c in s.dcalls if c[0] == "mkdir_p"]
# replay protection: a delete request left in the file by an earlier session is not executed when the app opens
s.stm.clear(); s.virtual["/user/stm.req"] = req(500, 3, 0, "/user/up.bin")
app = open_app(); ticks(1500)
check(not s.stm and not unl() and "/user/up.bin" in s.dtree, "a request already in /user/stm.req when the app opens is not executed (%r, %r)" % (s.stm, unl()))
close_app(app)
s.virtual["/user/stm.req"] = b"STQ1" + struct.pack("<I", 501) + b"\x03" * 20     # damaged file: only the header and seq readable
app = open_app(); ticks(1500)
check(not s.stm and not s.dcalls, "a damaged request with a readable seq at open is neither executed nor answered (%r)" % s.dcalls)
r = serve(req(502, 3, 0, "/user/up.bin"), "DELETE up.bin")
check(r and r["st"] == 0 and r["op"] == 3 and r["cnt"] == 0 and unl() == ["/user/up.bin"] and "/user/up.bin" not in s.dtree, "DELETE of a file written after open: answered OK, one unlink, file gone (%r %r)" % (r, unl()))
s.dcalls.clear()
r = serve(req(503, 3, 0, "/user/up.bin"), "DELETE again")
check(r and r["st"] == 6 and not unl(), "DELETE of a missing file: STM_NOT_FILE, no unlink (%r)" % r)
r = serve(req(504, 3, 0, "/user/deep"), "DELETE dir")
check(r and r["st"] == 6 and not unl() and "/user/deep" in s.dtree, "DELETE of a directory: STM_NOT_FILE, no unlink (%r)" % r)
for seq, path in ((505, "/user/hub/a00.f3x"), (506, "/user/hub"), (507, "/user/ota/R390_WEB_FOTA.bin"), (508, "/user/stm.req"), (509, "/user/stm.res"), (510, "/user/space.txt"),
                  (511, "/nand/log.txt"), (512, "/user"), (513, "/user/../nand/log.txt")):
    r = serve(req(seq, 3, 0, path), "DELETE " + path)
    check(r and r["st"] == 2 and not unl(), "DELETE %s: denied, no unlink (%r)" % (path, r))
s.dtree["/user/up.bin"] = (0, 10); s.unlink_noop = True
r = serve(req(514, 3, 0, "/user/up.bin"), "DELETE with a no-op unlink")
check(r and r["st"] == 7 and unl() == ["/user/up.bin"] and "/user/up.bin" in s.dtree, "unlink that does nothing: STM_DEL_FAIL, exactly one unlink (%r %r)" % (r, unl()))
s.unlink_noop = False; s.dcalls.clear()
r = serve(req(515, 4, 0, "/user/uploads2"), "MKUP wrong path")
check(r and r["st"] == 2 and not mks(), "MKUP with another path: denied, no mkdir (%r)" % r)
s.mk_ret = -5
r = serve(req(516, 4, 0, "/user/uploads"), "MKUP failing")
check(r and r["st"] == 8 and r["code"] == -5 and mks() == ["/user/uploads"] and "/user/uploads" not in s.dtree, "mkdir_p failing: STM_MK_FAIL with its return value (%r)" % r)
s.mk_ret = 0; s.dcalls.clear()
r = serve(req(517, 4, 0, "/user/uploads"), "MKUP")
check(r and r["st"] == 0 and r["op"] == 4 and mks() == ["/user/uploads"] and "/user/uploads" in s.dtree, "MKUP creates /user/uploads (%r)" % r)
s.dcalls.clear()
r = serve(req(518, 4, 0, "/user/uploads"), "MKUP again")
check(r and r["st"] == 0 and not mks(), "MKUP when the folder exists: OK without calling mkdir_p (%r)" % r)
# MKDIR (op 5): only below /user/uploads, safe names, existing parent, idempotent
s.dcalls.clear()
for seq, path in ((530, "/user/uploads"), (531, "/user/uploads/.x"), (532, "/user/uploads/a b"), (533, "/user/uploads/a/b/c/d"), (534, "/user/hub/x"), (535, "/nand/x")):
    r = serve(req(seq, 5, 0, path), "MKDIR " + path)
    check(r and r["st"] == 2 and not mks(), "MKDIR %s: denied, no mkdir_p (%r)" % (path, r))
r = serve(req(536, 5, 0, "/user/uploads/new/in"), "MKDIR no parent")
check(r and r["st"] == 3 and not mks(), "MKDIR with a missing parent: STM_OPEN_FAIL, no mkdir_p (%r)" % r)
r = serve(req(537, 5, 0, "/user/uploads/new"), "MKDIR new")
check(r and r["st"] == 0 and r["op"] == 5 and mks() == ["/user/uploads/new"] and "/user/uploads/new" in s.dtree, "MKDIR creates /user/uploads/new (%r)" % r)
s.dcalls.clear()
r = serve(req(538, 5, 0, "/user/uploads/new"), "MKDIR again")
check(r and r["st"] == 0 and not mks(), "MKDIR of an existing folder: OK without mkdir_p (%r)" % r)
r = serve(req(539, 5, 0, "/user/uploads/new/in"), "MKDIR nested")
check(r and r["st"] == 0 and mks() == ["/user/uploads/new/in"], "MKDIR one level deeper (%r)" % r)
s.dcalls.clear()
check(all(w[0] in ("/user/space.txt", "/user/stm.res") and w[1] == "w" for w in s.wopens) and s.dmax == 1 and not s.dh, "still only the two fixed files written, one handle at a time, none left open")
close_app(app)
# the mkdir_p guard: one changed word of mkdir_p refuses MKUP only
mword = e.read(0x2c1435e0, 4); e.write(0x2c1435e0, b"\0\0\0\0"); [s.dtree.pop(k, None) for k in ("/user/uploads", "/user/uploads/new", "/user/uploads/new/in")]; s.dcalls.clear()
app = open_app(); scr = labels(app)
check("unsupported firmware" not in scr, "a changed mkdir_p word does not stop the app (%r)" % scr)
r = serve(req(519, 4, 0, "/user/uploads"), "MKUP no guard")
check(r and r["st"] == 5 and not mks(), "MKUP with a failing mkdir_p guard: STM_NO_GUARD, no call (%r)" % r)
r = serve(req(520, 1, 0, "/nand"), "LIST without mkdir guard")
check(r and r["st"] == 0 and len(r["ents"]) == 2, "LIST still works (%r)" % r)
s.dtree["/user/up.bin"] = (0, 10); s.dcalls.clear()
r = serve(req(521, 3, 0, "/user/up.bin"), "DELETE without mkdir guard")
check(r and r["st"] == 0 and unl() == ["/user/up.bin"], "DELETE still works (%r)" % r)
close_app(app)
e.write(0x2c1435e0, mword)

# 6. MOVE (op 6, STQ2 request): fs_rename (0x2c1432c6, Thumb, halfword aligned; docs/storage-manager.md "MOVE") modelled over the same tree. Refused requests never
# call it; one changed guard word refuses MOVE only. s.mv_mode: "ok" renames, "fail" returns -1 and does nothing, "zero" returns 0 and does nothing.
s.mv_mode = "ok"
def m_rename(em):
    a, b = em.cstr(em.arg(0)), em.cstr(em.arg(1)); s.dcalls.append(("rename", a, b))
    if s.mv_mode == "fail": return 0xffffffff
    if s.mv_mode == "ok" and a in s.dtree: s.dtree[b] = s.dtree.pop(a)
    return 0
e.hook(0x2c1432c6, m_rename)
def req2(seq, old, new, op=6):
    b = bytearray(b"STQ2" + struct.pack("<IBBH", seq, op, 0, 0) + old.encode().ljust(60, b"\0") + new.encode().ljust(60, b"\0"))
    b += struct.pack("<I", zlib.crc32(bytes(b))); assert len(b) == 136; return bytes(b)
mvs = lambda: [c[1:] for c in s.dcalls if c[0] == "rename"]
s.dtree.update({"/user/old.bin": (0, 42), "/user/taken.bin": (0, 9), "/user/appdata": (1, 0), "/user/appdata/music": (1, 0)}); s.dcalls.clear()
app = open_app()
for seq, old, new in ((600, "/user/hub/a00.f3x", "/user/x"), (601, "/user/old.bin", "/user/hub/a09.f3x"), (602, "/user/old.bin", "/user/ota/R390_WEB_FOTA.bin"),
                      (603, "/user/old.bin", "/nand/x"), (604, "/user/old.bin", "/user/../hub/x"), (605, "/user/old.bin", "/user/stm.res"), (606, "/user/old.bin", "/user/old.bin")):
    r = serve(req2(seq, old, new), "MOVE %s %s" % (old, new))
    check(r and r["st"] == 2 and r["op"] == 6, "MOVE %s -> %s: denied (%r)" % (old, new, r))
r = serve(req(607, 6, 0, "/user/old.bin"), "MOVE in STQ1"); check(r and r["st"] == 2, "MOVE in a one-path request: denied (%r)" % r)
r = serve(req2(608, "/user/nothing", "/user/new.bin"), "MOVE missing"); check(r and r["st"] == 6, "MOVE of a missing file: STM_NOT_FILE (%r)" % r)
r = serve(req2(609, "/user/old.bin", "/user/taken.bin"), "MOVE onto existing"); check(r and r["st"] == 9 and s.dtree["/user/taken.bin"] == (0, 9), "MOVE onto an existing file: STM_EXISTS, target kept (%r)" % r)
r = serve(req2(610, "/user/old.bin", "/user/nodir/x.bin"), "MOVE no parent"); check(r and r["st"] == 3, "MOVE into a missing folder: STM_OPEN_FAIL (%r)" % r)
check(not mvs(), "no refused MOVE called fs_rename (%r)" % mvs())
s.mv_mode = "fail"; r = serve(req2(611, "/user/old.bin", "/user/appdata/music/idx.bin"), "MOVE failing")
check(r and r["st"] == 10 and r["code"] == -1 and "/user/old.bin" in s.dtree, "fs_rename returning -1: STM_MOVE_FAIL, code -1 (%r)" % r)
s.mv_mode = "zero"; r = serve(req2(612, "/user/old.bin", "/user/appdata/music/idx.bin"), "MOVE no effect")
check(r and r["st"] == 10 and r["code"] == 0, "fs_rename returning 0 without effect: STM_MOVE_FAIL (%r)" % r)
s.mv_mode = "ok"; s.dcalls.clear(); r = serve(req2(613, "/user/old.bin", "/user/appdata/music/idx.bin"), "MOVE")
check(r and r["st"] == 0 and r["op"] == 6 and mvs() == [("/user/old.bin", "/user/appdata/music/idx.bin")] and s.dtree.get("/user/appdata/music/idx.bin") == (0, 42) and "/user/old.bin" not in s.dtree,
      "MOVE: one fs_rename, verified by stat (%r %r)" % (r, mvs()))
r = serve(req2(614, "/user/old.bin", "/user/appdata/music/idx.bin"), "MOVE replay"); check(r and r["st"] == 6 and len(mvs()) == 1, "a second MOVE of the same file finds nothing (%r)" % r)
r = serve(req(615, 1, 0, "/user/appdata/music") + b"STALE-TAIL" * 6, "LIST over a longer old file")
check(r and r["st"] == 0 and [x[0] for x in r["ents"]] == ["idx.bin"], "a one-path request followed by stale bytes of a longer one still parses (%r)" % r)
close_app(app)
# the fs_rename guard: one changed word refuses MOVE only (word 0x2c1432c8; 0x2c1432c4 also holds fs_stat's last instruction)
vword = e.read(0x2c1432c8, 4); e.write(0x2c1432c8, b"\0\0\0\0"); s.dtree["/user/old.bin"] = (0, 42); s.dcalls.clear()
app = open_app(); scr = labels(app)
check("unsupported firmware" not in scr, "a changed fs_rename word does not stop the app (%r)" % scr)
r = serve(req2(620, "/user/old.bin", "/user/new.bin"), "MOVE no guard")
check(r and r["st"] == 5 and not mvs() and "/user/old.bin" in s.dtree, "MOVE with a failing fs_rename guard: STM_NO_GUARD, no call (%r)" % r)
r = serve(req(621, 1, 0, "/nand"), "LIST without rename guard"); check(r and r["st"] == 0, "LIST still works (%r)" % r)
r = serve(req(622, 3, 0, "/user/old.bin"), "DELETE without rename guard"); check(r and r["st"] == 0, "DELETE still works (%r)" % r)
s.dtree.pop("/user/uploads", None); r = serve(req(623, 4, 0, "/user/uploads"), "MKUP without rename guard"); check(r and r["st"] == 0, "MKUP still works (%r)" % r)
check(not mvs(), "no fs_rename call at all without its guard")
close_app(app)
e.write(0x2c1432c8, vword)
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
