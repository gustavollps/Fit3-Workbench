#!/usr/bin/env python3
"""Emulator test of the GPS pin check app (watch/gps_pin_check.c, gpspinchk.h, docs/gps-pin-patch.md "Pointer check app"). Same harness as capture_flag_probe.py.

The app runs from the real Hub; its report /user/gpspinchk.txt is compared with the emulated memory. The LVGL heap and the app heap are moved into the band's PSRAM span (as capture_gps_pin.py does),
so real LVGL objects pass CHKPTR here. Cases (FACE_PTR 0x20116298 set by this script before each open; the emulator never boots, so no real face exists):
  no face (FACE_PTR 0); a face tree of real LVGL objects (dot + an lv_img + an lv_obj under one parent); hostile FACE_PTR / dot / child values whose page is UNMAPPED for the open (any access by any
  code traps into the emulator's lazy mapper and fails the case); a stale dot (not among its parent's children). Each open: three file versions (stage 1, 2, 3), END only in the last; the own lv_img
  (class 0x2c388b94 = pin.S IMG_CLASS), lv_obj, label, app block and lv_mem block in the PSRAM span; the throwaway objects are gone from root's children afterwards; FACE_PTR, the arming flag and the
  face structures are byte-identical before/after. Emulator evidence only: it says nothing about where the real band's LVGL heap is.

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
import fw_emu
from unicorn import UcError
from screenshot import Screen, children
from probe_lvgl import A
from rig import Rig

run = lambda *items: subprocess.run([str(x) for x in items], check=True, cwd=ROOT)
run("python3", ROOT / "watch/build.py", "--toolkit", toolkit)
package = args.package.resolve()
run("python3", "-I", toolkit / "src/firmware/validate_fwd.py", package)
parts = fwx.components(package)
main = private / "main-gpspinchk.bin"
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

FACE_PTR, ARM_FLAG = 0x20116298, 0x200f6be4
IMG_CLASS, IMG_CREATE = 0x2c388b94, 0x2c2905ac
LV_HEAP = (0x3c400000, 0x3cc00000)        # LVGL (firmware heap) inside the real PSRAM span [0x3c000000,0x3cf23820): the emulator's own bump heap 0x20400000.. is outside the band's RAM
APP_HEAP = (0x3cc00000, 0x3cd00000)       # app_malloc (Screen's own allocator) likewise
ok_ptr = lambda p: p & 3 == 0 and (0x20000000 <= p < 0x20140000 or 0x3c000000 <= p < 0x3cf23820)
rng = lambda p: "S" if 0x20000000 <= p < 0x20140000 else "P" if 0x3c000000 <= p < 0x3cf23820 else "-"
val = lambda p: "%08x %s %s" % (p, rng(p), "ok" if ok_ptr(p) else "REJ")

class Capture(Screen):
    def __init__(self):
        super().__init__(str(main), str(fonts))
        e = self.e
        e.uc.mem_map(LV_HEAP[0], LV_HEAP[1] - LV_HEAP[0]); e.heap = LV_HEAP[0]; fw_emu.HEAP_END = LV_HEAP[1]
        e.uc.mem_map(APP_HEAP[0], APP_HEAP[1] - APP_HEAP[0]); self.heap = APP_HEAP[0]
        self.virtual = {"/user/hub/a00.f3x": (ROOT / "build/watch/home_controls.f3x").read_bytes(),
                        "/user/hub/a01.f3x": (ROOT / "build/watch/gps_pin_check.f3x").read_bytes()}
        self.fd = {}; self.nextfile = 100; self.writes = []; self.chunks = []; self.opens = []; self.mem = []
        e.hook(0x2c0c575c, self.file_open)
        e.hook(0x2c142dcc, self.file_read)
        e.hook(0x2c142c24, self.file_close)
        e.hook(0x2c142ee0, self.file_write)
        e.hook(0x2c1435e0, lambda em: 0)
        e.hook(0x2c225ddc, lambda em: self.opens.append(tuple(em.arg(i) for i in range(4))) or 0)
        e.hook(0x2c28a668, self.mem_free)             # lv_mem_free: record (the emulator's free is a no-op anyway)
    def mem_free(self, em): self.mem.append(em.arg(0)); return 0
    def file_open(self, em):
        path, mode = self.e.cstr(em.arg(0)), self.e.cstr(em.arg(1))
        self.nextfile += 1
        if path == "/user/gpspinchk.txt" and mode == "w": self.fd[self.nextfile] = [bytearray(), -1]; return self.nextfile
        if path not in self.virtual or mode != "r": return 0xfffffffe
        self.fd[self.nextfile] = [self.virtual[path], 0]; return self.nextfile
    def file_close(self, em):
        entry = self.fd.pop(em.arg(0), None)
        if entry and entry[1] == -1: self.writes.append(bytes(entry[0]).decode("ascii"))
        return 0
    def file_write(self, em):
        entry = self.fd.get(em.arg(0))
        if not entry or entry[1] != -1: return 0xffffffff
        self.chunks.append(em.arg(2)); entry[0].extend(self.e.read(em.arg(1), em.arg(2))); return em.arg(2)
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
assert ["GPS pin check"] in names, names
for item in rows: e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["GPS pin check"])]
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
kids_of = lambda o: [e.u32(e.u32(e.u32(o + 8)) + 4 * i) for i in range(e.u32(e.u32(o + 8) + 4))] if e.u32(o + 8) else []

def case(name, face_ptr, unmap=(), watch=()):
    """open the app with FACE_PTR = face_ptr; pages in `unmap` are unmapped for the open; `watch` = (addr, len) spans that must be byte-identical afterwards. Returns (stage files, app obj)."""
    print("--- case:", name, flush=True)
    e.w32(FACE_PTR, face_ptr)
    spans = [(FACE_PTR, 4), (ARM_FLAG, 4)] + list(watch)
    before = [e.read(a, n) for a, n in spans]
    saved = {}
    for pg in unmap:
        try: saved[pg] = e.read(pg, 0x1000); e.uc.mem_unmap(pg, 0x1000)
        except UcError: saved[pg] = None
    m0 = len(e.mmio_log); w0 = len(s.writes); s.chunks.clear(); s.mem.clear(); s.tick += 1000
    try: app = open_app()
    finally:
        touched = sorted({pg for pg, _, _ in e.mmio_log[m0:] if pg in saved})
        for pg, sv in saved.items():
            try: e.uc.mem_unmap(pg, 0x1000)
            except UcError: pass
            e._pages.discard(pg)
            if sv is not None: e.uc.mem_map(pg, 0x1000); e.write(pg, sv)
    files = s.writes[w0:]
    print(files[-1] if files else "(no file)", flush=True)
    print("screen:", labels(app), flush=True)
    check(not touched, "%s: no access to the unmapped page(s) %s" % (name, " ".join("%#x" % p for p in unmap) or "(none)"))
    check([e.read(a, n) for a, n in spans] == before, "%s: FACE_PTR, the arming flag and the face structures unchanged by the app" % name)
    check(len(files) == 3 and [f.split("\n")[0].split()[1] for f in files] == ["stage=1", "stage=2", "stage=3"] and all("END" not in f for f in files[:2]) and files[2].endswith("END\n"),
          "%s: three file versions stage 1/2/3, END only in the last" % name)
    rep = files[-1] if files else ""
    check(rep.startswith("GPSPINCHK1 stage=3 tick=%d\n" % s.tick) and len(rep) < 4096 and all(c <= 512 for c in s.chunks), "%s: header with the (fake) tick %d, < 4 KB, chunks <= 512" % (name, s.tick))
    check("\nface@20116298 %s\n" % val(face_ptr) in rep, "%s: face pointer logged as %s" % (name, val(face_ptr)))
    own(name, app, rep)
    close_app(app)
    return rep

def own(name, app, rep):
    """the app's own objects: lines match the emulated memory, all inside the PSRAM span, throwaway objects deleted"""
    lines = {l.split(" ")[0]: l for l in rep.split("\n") if l}
    img = int(lines["img"].split()[1], 16); obj = int(lines["obj"].split()[1], 16); root = int(lines["root"].split()[1], 16); lab = int(lines["label"].split()[1], 16)
    mem = int(lines["lv_mem_alloc16"].split()[1], 16); blk = int(lines["app_malloc"].split()[1], 16)
    check(LV_HEAP[0] <= img < LV_HEAP[1] and LV_HEAP[0] <= obj < LV_HEAP[1] and LV_HEAP[0] <= root < LV_HEAP[1] and LV_HEAP[0] <= lab < LV_HEAP[1] and LV_HEAP[0] <= mem < LV_HEAP[1]
          and APP_HEAP[0] <= blk < APP_HEAP[1], "%s: img/obj/root/label/lv_mem in the emulator's LVGL heap, app block in its app heap" % name)
    check(all(" P ok" in lines[k].split(" cls=")[0] for k in ("img", "obj", "root", "label", "app_malloc", "lv_mem_alloc16")), "%s: all own addresses logged P ok" % name)
    check(" cls=%08x par=%s " % (IMG_CLASS, val(root)) in lines["img"], "%s: img logged with class %08x (= pin.S IMG_CLASS), parent = root" % (name, IMG_CLASS))
    check(" par=%s " % val(root) in lines["obj"] and " par=%s " % val(root) in lines["label"] and lab in kids_of(root), "%s: obj and label are children of root" % name)
    rk = kids_of(root); spec = e.u32(root + 8)
    rkids = lines["root"].split(" kids=")[1].split(" n=")[0] if " kids=" in lines["root"] else ""   # the array itself may have moved since (the emulator's realloc always moves)
    check(" spec=%s kids=" % val(spec) in lines["root"] and rkids.endswith(" P ok") and lines["root"].endswith(" n=%d" % (len(rk) + 1)),
          "%s: root line = memory (spec, children array P ok, count = %d now + the img at that time)" % (name, len(rk)))
    check(img not in rk and obj not in rk and "\ndeleted img=1 obj=1\n" in rep, "%s: throwaway img and obj deleted (not among root's %d children)" % (name, len(rk)))
    check(s.mem.count(mem) == 1 and lines["lv_mem_alloc16"].endswith(" freed"), "%s: the lv_mem block (%#x) freed once (%d lv_mem_free calls in the open)" % (name, mem, len(s.mem)))

# 1. no face: FACE_PTR 0 (the emulator never boots, so this is its natural state)
rep = case("no face", 0)
check("\nface@20116298 00000000 - REJ\nwalk stop=1 face pointer dot_seen=0 imgs=0\n" in rep, "no face: walk stops at the face pointer, nothing else read")

# 2. a face tree of real LVGL objects: parent (a screen) with an lv_obj, the dot, an lv_img
par = e.call(A["obj_create"], 0)
o1 = e.call(A["obj_create"], par); dot = e.call(A["obj_create"], par); im = e.call(IMG_CREATE, par)
check(e.u32(im) == IMG_CLASS, "lv_img_create gives class word %08x (pin.S IMG_CLASS) in this firmware image" % IMG_CLASS)
face = e.alloc(0x60, fill=0); e.w32(face + 0x24, dot); e.w32(face + 0x2c, 0x00010002)
spec = e.u32(par + 8); kids = e.u32(spec)
check(all(LV_HEAP[0] <= x < LV_HEAP[1] for x in (par, o1, dot, im, face, spec, kids)), "tree: parent/obj/dot/img/face/spec/children array in the emulator's PSRAM heap")
tree_watch = [(face, 0x60), (par, 0x30), (dot, 0x30), (o1, 0x30), (im, 0x60), (spec, 8), (kids, 12)]
rep = case("real tree", face, watch=tree_watch)
want = "".join(["\nface@20116298 %s\nmode word +2c 00010002\ndot %s\ndot cls %08x\nparent %s\nparent cls %08x\nspec %s\ncount 3\nkids %s\n" % (val(face), val(dot), e.u32(dot), val(par), e.u32(par), val(spec), val(kids)),
                "k0 %s cls=%08x\nk1 %s =dot\nk2 %s cls=%08x img src=%08x\n" % (val(o1), e.u32(o1), val(dot), val(im), IMG_CLASS, e.u32(im + 0x58)),
                "walk stop=0 passed (pin.S would go on to find or create its pin) dot_seen=1 imgs=1\n"])
check(want in rep, "real tree: every pointer, class word, count and child equals the emulated memory; walk passes")

# 3. hostile FACE_PTR values; the page is unmapped for the open (0x20140000 is RAM in the emulator, 0x3d000000 is not mapped at all)
for v in (0x20140000, 0x3d000000, 0x3cf23820):
    rep = case("FACE_PTR %#x" % v, v, unmap=(v & ~0xfff,))
    check("\nwalk stop=1 face pointer " in rep, "FACE_PTR %#x: rejected, walk stops" % v)

# 4. hostile dot in a valid face (page unmapped), and an unaligned dot
for v, stop in ((0x3cf23820, 2), (0x20140000, 2), (0, 2)):
    e.w32(face + 0x24, v)
    rep = case("dot %#x" % v, face, unmap=(v & ~0xfff,) if v else (), watch=tree_watch[1:])
    check("\ndot %s\nwalk stop=2 dot pointer " % val(v) in rep, "dot %#x: rejected, walk stops at the dot" % v)
e.w32(face + 0x24, dot + 2)
rep = case("dot unaligned", face, watch=tree_watch[1:])
check("\ndot %s\nwalk stop=2 " % val(dot + 2) in rep, "dot+2 (unaligned, in the heap): rejected")

# 5. stale dot: an object whose parent field is the real parent but which is not among its children
stale = e.alloc(0x40, fill=0); e.w32(stale, e.u32(dot)); e.w32(stale + 4, par); e.w32(face + 0x24, stale)
rep = case("stale dot", face, watch=tree_watch[1:] + [(face, 0x60), (stale, 0x40)])
check("\nk1 %s cls=%08x\n" % (val(dot), e.u32(dot)) in rep and "walk stop=10 dot not among its parent's children (stale face) dot_seen=0 imgs=1\n" in rep, "stale dot: all 3 children scanned, stop=10")

# 6. a bad child pointer in a raw (fake) parent: pin.S aborts there; the page is unmapped
fp = e.alloc(0x40, fill=0); fs = e.alloc(8, fill=0); fa = e.alloc(12, fill=0); fd = e.alloc(0x40, fill=0)
e.w32(fp, e.u32(par)); e.w32(fp + 8, fs); e.w32(fs, fa); e.w32(fs + 4, 3); e.w32(fa, fd); e.w32(fa + 4, 0x3d001000); e.w32(fa + 8, im)
e.w32(fd, e.u32(dot)); e.w32(fd + 4, fp); e.w32(face + 0x24, fd)
rep = case("bad child", face, unmap=(0x3d001000,), watch=[(face, 0x60), (fp, 0x40), (fs, 8), (fa, 12), (fd, 0x40)])
check("\ncount 3\nkids %s\nk0 %s =dot\nk1 3d001000 - REJ\nwalk stop=9 a child pointer dot_seen=1 imgs=0\n" % (val(fa), val(fd)) in rep, "bad child: k1 rejected, walk stops (k2 not read)")

e.w32(FACE_PTR, 0)
print("%d/%d checks passed" % (sum(checks), len(checks)), flush=True)
sys.exit(0 if all(checks) else 1)
