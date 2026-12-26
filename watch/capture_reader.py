#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and drive the Reader app (watch/reader_app.c) from its Hub: empty folder, home, library, storage popup, delete popup, reading
overlay, page turn, theme, back order, and the state file it saves. Documents are made here (meta files and chunks as watch/readermeta.h describes them).
Run with CAPTURE_SCRIPT=watch/capture_reader.py scripts/capture-watch. Private stock firmware never leaves ignored build/."""
import io
import struct
import zlib

from emu_harness import Harness, make_parser, prepare, hub_virtual, children
parser = make_parser(__doc__, hub_options=False)
args = parser.parse_args(); args.install = []
env = prepare(args, kind="project-hub", only=("home_controls", "reader_app"))
output = env.output
from probe_lvgl import A
from rig import Rig
from unicorn.arm_const import UC_ARM_REG_R1
from PIL import Image, ImageDraw, ImageFont

DIR = "/user/appdata/reader"
TEXT, PDF, IMAGE = 1, 2, 3
CLICK, PRESSED, LONG, RELEASED = 7, 1, 5, 8


def lz4_literals(b):                               # one literal-only sequence: valid LZ4
    n = len(b); out = bytearray([min(n, 15) << 4])
    if n >= 15:
        r = n - 15
        while r >= 255: out.append(255); r -= 255
        out.append(r)
    return bytes(out) + b


def page(n, w=256, h=402):
    im = Image.new("L", (w, h)); d = ImageDraw.Draw(im); font = ImageFont.load_default(20)
    for i, t in enumerate(["Page %d" % n, "", "The river ran past", "the old mill and on", "to the sea, slow and", "brown after the rain.", "", "Nobody had opened", "the gate since the", "spring, and the grass", "stood high on both", "sides of the path."]):
        d.text((12, 14 + i * 30), t, 255, font=font)
    px = [p >> 4 for p in im.tobytes()]; raw = bytes(px[i] << 4 | px[i + 1] for i in range(0, len(px), 2)); z = lz4_literals(raw)
    return struct.pack("<BBHHHII", 1, 0, w, h, 0, len(z), zlib.crc32(z)) + z


def lz4(b):                                         # greedy matches, for pages too large as literals
    out = bytearray(); seen = {}; i = anchor = 0; n = len(b)
    def ext(v):
        while v >= 255: out.append(255); v -= 255
        out.append(v)
    def seq(lit, off=0, m=0):
        out.append(min(len(lit), 15) << 4 | (min(m - 4, 15) if off else 0))
        if len(lit) >= 15: ext(len(lit) - 15)
        out.extend(lit)
        if off:
            out.extend(struct.pack("<H", off))
            if m - 4 >= 15: ext(m - 19)
    while i < n - 12:
        k = b[i:i + 4]; j = seen.get(k, -1); seen[k] = i
        if j < 0 or i - j > 65535: i += 1; continue
        m = 4
        while i + m < n - 5 and b[j + m] == b[i + m]: m += 1
        seq(b[anchor:i], i - j, m); i += m; anchor = i
    seq(b[anchor:]); return bytes(out)
def packed(kind, w, h, z): return struct.pack("<BBHHHII", kind, 0, w, h, 0, len(z), zlib.crc32(z)) + z
def a4(w=1184, h=1672):                            # a whole A4 page without its margins: about 2.4 pixels per point, text of 10, 8 and 7 points
    im = Image.new("L", (w, h)); d = ImageDraw.Draw(im); y = 0
    words = "The tenant shall keep the rooms in good repair and return them at the end of the lease in the state in which they were received, fair wear excepted. ".split()
    for pt, rows in ((10, 22), (8, 26), (7, 24)):
        font = ImageFont.load_default(round(pt * 2.4)); at = 0
        for i in range(rows):
            line = "%d pt  " % pt if i == 0 else ""
            while d.textlength(line + words[at % len(words)], font=font) < w: line += words[at % len(words)] + " "; at += 1
            d.text((0, y), line, 255, font=font); y += round(pt * 2.4 * 1.2)
    px = [(p * 3 + 127) // 255 for p in im.tobytes()]
    return packed(3, w, h, lz4(bytes(px[i] << 6 | px[i + 1] << 4 | px[i + 2] << 2 | px[i + 3] for i in range(0, len(px), 4))))
def photo(w=512, h=800):                           # the Photo app's scheme: 256 colours, the RGB444 lookup, a baseline JPEG
    im = Image.new("RGB", (w, h)); im.putdata([(x * 255 // w, y * 255 // h, 128) for y in range(h) for x in range(w)]); d = ImageDraw.Draw(im); d.ellipse((156, 300, 356, 500), fill=(255, 255, 255))
    pal = struct.pack("<256H", *((c >> 5) * 31 // 7 << 11 | (c >> 2 & 7) * 63 // 7 << 5 | (c & 3) * 31 // 3 for c in range(256)))
    lut = bytes((k >> 8) * 7 // 15 << 5 | (k >> 4 & 15) * 7 // 15 << 2 | (k & 15) * 3 // 15 for k in range(4096))
    f = io.BytesIO(); im.save(f, "JPEG", quality=88); return packed(2, w, h, pal + lut + f.getvalue())
def crc8(b): return struct.pack("<I", zlib.crc32(b))
def meta(gen, added, pages, kind, title, size=None, ppc=2):
    chunks = (pages + ppc - 1) // ppc
    d = struct.pack("<IIIHBBBBBB44s", gen, size or pages * 52000, added, pages, ppc, chunks, chunks, kind, 0, 0, title.encode())
    return b"RDM1" + crc8(d) + d
def chunk(gen, first, n): return pack(gen, first, [page(first + i + 1) for i in range(n)])
def pack(gen, first, p):
    n = len(p); at = 12 + 4 * (n + 1); off = [at]
    for x in p: off.append(off[-1] + len(x))
    return struct.pack("<4sIHH", b"RDC1", gen, first, n) + struct.pack("<%dI" % (n + 1), *off) + b"".join(p)
def state(rows, clock=9):                          # rows: slot -> (gen, opened, page, flags)
    b = struct.pack("<II", clock, 0) + b"".join(struct.pack("<IIHBB", *rows.get(i, (0, 0, 0, 0)), 0) for i in range(20))
    return b"RDS1" + crc8(b) + b


class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args, "reader_app"), writable=lambda p: p.startswith(DIR + "/"))
        self.hook_screen_power(record_disabled=False); self.point = (0, 0)


s = Capture(); e = s.e; s.boot_fonts()
e.hook(0x2c279310, lambda em: e.write(em.arg(1), struct.pack("<ii", *s.point)) or 0)
def fs(n):                                          # yaffs_freespace / yaffs_totalspace: long long in r0:r1
    def f(em): em.uc.reg_write(UC_ARM_REG_R1, 0); return n
    return f
e.hook(0x2c29b792, fs(71_000_000)); e.hook(0x2c29b858, fs(118_000_000))
hub = e.call(0x2c1ecc64, 0, 0, max_insns=400_000_000); e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
s.children = lambda o: children(e, o); s.labels = lambda o: Rig.labels(s, o); s.text = lambda o: Rig.text(s, o)
rows = children(e, children(e, hub)[1]); names = [Rig.alltext(s, o) for o in rows]; assert ["Reader"] in names, names


row = rows[names.index(["Reader"])]; e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
record, argument = 0x200fb4e4 + 0x10 * 0x30, s.opens[-1][2]
def start():
    global app
    app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000); e.w32(record + 0x10, app); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0); s.show(app)
def close(): e.call(0x2c27b164, app, max_insns=400_000_000)
def pump(ms=120):
    for _ in range(ms // 60): s.tick += 60; e.call(0x2c28a46c, max_insns=4_000_000_000)
def shot(name): e.call(0x2c2782a8, app); pump(60); s.png(str(output / name), scale=1); print("Captured", name, flush=True)
def shown(o, out):
    for c in children(e, o):
        if not Rig.hidden(s, c): out.append(c); shown(c, out)
    return out
def texts(): return [s.text(o) for o in shown(app, []) if e.u32(o) == A["label_class"]]
def owner(text):                                   # the clickable object that carries the label
    o = next(o for o in shown(app, []) if e.u32(o) == A["label_class"] and s.text(o) == text)
    while not e.u32(o + 0x24) & 2: o = e.u32(o + 4)
    return o
def send(o, *codes):
    for c in codes: e.call(A["event_send"], o, c, 0, max_insns=2_000_000_000)
    pump()
def tap(text): send(owner(text), PRESSED, CLICK)
def back(): e.call(A["event_send"], app, 12, 0, max_insns=2_000_000_000); pump()
def has(*w):
    v = texts()
    for t in w: assert t in v, (t, v)

s.absent_dirs.add(DIR); start(); has("No documents", "Send one from the phone"); assert s.mkdirs[-1] == DIR; assert "Library" not in texts(); shot("reader-0-empty.png")

# the phone sends documents while the app is open: the folder scan picks them up
v = s.virtual
v[DIR + "/m00.bin"] = meta(101, 3, 40, TEXT, "The Old Mill"); v[DIR + "/m01.bin"] = meta(102, 5, 6, PDF, "Boarding pass and hotel booking")
v[DIR + "/m02.bin"] = meta(103, 4, 1, IMAGE, "Office map"); v[DIR + "/m03.bin"] = meta(104, 2, 212, TEXT, "Field guide"); v[DIR + "/m04.bin"] = meta(105, 1, 12, TEXT, "Recipes")
for c in range(20): v[DIR + "/s00%03d.bin" % c] = chunk(101, c * 2, 2)
v[DIR + "/s02000.bin"] = chunk(103, 0, 1)
v[DIR + "/state.bin"] = state({0: (101, 9, 11, 0), 3: (104, 1, 105, 0)})
back(); assert s.opens[-1][0] == 3, "back on home leaves"; close(); start(); pump()
has("The Old Mill", "12 / 40", "Library", "5", "Continue"); shot("reader-1-home.png")
tap("Library"); has("The Old Mill", "Boarding pass and hotel booking", "6 pages", "1 page", "106 / 212"); assert "Continue" not in texts(); shot("reader-2-library.png")
s.opens.clear(); back(); has("Continue"); assert not s.opens

icons = [o for o in shown(app, []) if e.u32(o + 0x24) & 2 and len(children(e, o)) in (1, 2) and not Rig.alltext(s, o)]
storage = [o for o in icons if e.i32(o + 0x14) == 132][0]; theme = [o for o in icons if e.i32(o + 0x14) == 8][0]
send(storage, CLICK); has("Storage", "Documents", "Other", "Free", "14.1 MB", "32.9 MB", "71.0 MB"); shot("reader-3-storage.png"); back(); assert "Storage" not in texts() and not s.opens

tap("Continue"); has(); assert "Library" not in texts(); shot("reader-4-page.png")
image = next(o for o in shown(app, []) if e.i32(o + 0x14) == 0 and e.i32(o + 0x1c) == 255 and e.u32(o + 0x24) & 2 and e.u32(o) != e.u32(app))
s.point = (128, 200); send(image, PRESSED, RELEASED); has("12 / 40"); shot("reader-5-controls.png")
buttons = [o for o in shown(app, []) if e.i32(o + 0x18) == 330 and e.i32(o + 0x1c) - e.i32(o + 0x14) == 59]; assert len(buttons) == 4, len(buttons)
s.tick += 500; send(buttons[3], PRESSED, RELEASED, CLICK); has("13 / 40")
pill = owner("13 / 40"); s.point = (30, 30); send(pill, PRESSED); s.point = (232, 30); send(pill, 2); has("40 / 40"); send(pill, RELEASED); has("40 / 40")
back(); has("Continue", "40 / 40"); saved = bytes(s.written[DIR + "/state.bin"]); assert saved[4:8] == crc8(saved[8:]) and struct.unpack_from("<H", saved, 24)[0] == 39, "last page saved"

send(theme, CLICK); tap("Continue"); shot("reader-6-light.png"); back(); send(theme, CLICK)

tap("Library"); more = [o for o in shown(app, []) if e.i32(o + 0x14) == 208 and e.u32(o + 0x24) & 2 and e.i32(o + 0x1c) == 255]; assert len(more) == 5, len(more)
send(more[1], CLICK); has("Cancel", "Delete"); shot("reader-7-delete.png"); tap("Cancel"); assert "Delete" not in texts()
send(owner("Office map"), PRESSED, LONG); has("Delete"); back(); assert "Delete" not in texts(); has("Library", "Office map")
send(more[1], CLICK); tap("Delete"); pump(); assert "Boarding pass and hotel booking" not in texts(); has("Office map")
tap("Office map"); back(); has("Library", "Office map"); back(); has("Read", "Office map", "4")      # back to where it was opened; a one-page document has nothing to continue
s.opens.clear(); back(); assert s.opens and s.opens[-1][0] == 3; close()

# a whole page kept as it looks, and a colour picture: the two largest unpacked pages
for i in range(20): v.pop(DIR + "/m%02d.bin" % i, None)
whole = a4(); print("whole page packed", len(whole)); assert len(whole) < 220_000
v[DIR + "/m00.bin"] = meta(301, 9, 2, PDF, "Lease"); v[DIR + "/s00000.bin"] = pack(301, 0, [page(1), whole])     # the second page is reached by reading past the first
v[DIR + "/m01.bin"] = meta(302, 8, 1, IMAGE, "Sunset", ppc=1); v[DIR + "/s01000.bin"] = pack(302, 0, [photo()])
v[DIR + "/state.bin"] = state({0: (301, 9, 1, 0)})
def reading():
    global image
    image = next(o for o in shown(app, []) if e.i32(o + 0x14) == 0 and e.i32(o + 0x1c) == 255 and e.u32(o + 0x24) & 2 and e.u32(o) != e.u32(app))
def touch(x, y): s.point = (x, y); send(image, PRESSED, RELEASED)
def zoom(which): send([o for o in shown(app, []) if e.i32(o + 0x18) == 330 and e.i32(o + 0x1c) - e.i32(o + 0x14) == 59][which], CLICK)
start(); pump(); tap("Continue"); reading(); assert "Page damaged" not in texts() and "Not enough memory" not in texts(); shot("reader-10-whole-page.png")
touch(80, 60); touch(80, 60); shot("reader-11-whole-page-double-tap.png")      # a double tap goes where the finger is
s.tick += 1000; touch(128, 200); s.tick += 1000                                 # the buttons ignore a press within 400 ms of a tap
zoom(2); shot("reader-12-whole-page-x6.png"); zoom(2); shot("reader-13-whole-page-x8.png"); zoom(2); shot("reader-13b-whole-page-limit.png")
same = lambda a, b: Image.open(output / a).tobytes() == Image.open(output / b).tobytes()
assert not same("reader-12-whole-page-x6.png", "reader-13-whole-page-x8.png") and same("reader-13-whole-page-x8.png", "reader-13b-whole-page-limit.png")
s.tick += 1000; touch(128, 200)
s.point = (200, 300); send(image, PRESSED); s.point = (20, 20); send(image, 2); send(image, RELEASED); shot("reader-14-whole-page-panned.png")
back(); tap("Library"); tap("Sunset"); reading(); assert "Page damaged" not in texts() and "Not enough memory" not in texts(); shot("reader-15-picture.png"); back(); back(); close()
bad = bytearray(whole); bad[-9] ^= 1; v[DIR + "/s00000.bin"] = pack(301, 0, [page(1), bytes(bad)]); start(); pump(); tap("Continue"); has("Page damaged"); back(); close()      # the check still sees one wrong byte
report = s.heap_report(); print("after the largest pages:", report)
peak = int(report.split("app heap")[1].split("peak live ")[1].split()[0]); assert peak <= 738_304, peak      # HG_MAP_BUDGET_OPUS (watch/heapguard.h)

# worst case: 20 documents, titles that fill the meta field, the largest page count
name = "Boarding pass and hotel booking confirmatio"; assert len(name) == 43
for i in range(20): v[DIR + "/m%02d.bin" % i] = meta(200 + i, 50 + i, 4000, i % 3 + 1, name, size=4_000_000, ppc=16)
v[DIR + "/state.bin"] = state({19: (219, 90, 3999, 0)})
start(); pump(); has(name, "4000 / 4000", "20"); shot("reader-8-full-home.png"); tap("Library"); assert texts().count(name) == 20
labels = [o for o in shown(app, []) if e.u32(o) == A["label_class"]]
tall = [(s.text(o), e.i32(o + 0x20) - e.i32(o + 0x18) + 1) for o in labels if e.i32(o + 0x20) - e.i32(o + 0x18) + 1 > 40]; assert not tall, ("wrapped", tall)
print(s.lvgl_heap.report()); shot("reader-9-full-library.png"); back(); s.opens.clear(); back(); assert s.opens; close()
print(s.heap_report()); s.assert_clean(); print("Reader capture passed", flush=True)
