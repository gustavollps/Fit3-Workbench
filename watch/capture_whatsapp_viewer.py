#!/usr/bin/env python3
"""Exercise WhatsApp viewer selection, response matching, the images stacked in one notification, the cache and History.

Run CAPTURE_SCRIPT=watch/capture_whatsapp_viewer.py scripts/capture-watch.
Notifications and transferred photos are synthetic; this does not test Bluetooth,
Android URI permissions, native notification buttons, or physical gestures/panning.
"""
import io
import re
import struct
import zlib
from emu_harness import Harness, make_parser, prepare, hub_virtual, children
from PIL import Image
from probe_lvgl import A
from rig import Rig

parser = make_parser(__doc__, hub_options=False)
parser.add_argument("--appdata-present", action="store_true", help="start with the app data folder already on the band: no open may call mkdir_p")
args = parser.parse_args(); args.install = []
env = prepare(args, kind="project-hub")

CAMERA = "\U0001F4F7 Photo"
class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args, "whatsapp_viewer"), writable=lambda p: p == "/user/noticedump.txt" or p.startswith("/user/appdata/whatsapp/wac"))
        self.notices = [(1, 11, "com.whatsapp", "First", 1700000000123, CAMERA),
                        (2, 12, "com.whatsapp", "Second", 1700000001456, CAMERA),        # three records of one band stack (same key and title)
                        (2, 8, "com.whatsapp", "Second", 1700000000456, CAMERA),
                        (2, 7, "com.whatsapp", "Second", 1700000000056, CAMERA),
                        (4, 13, "com.whatsapp", "Chat", 1700000002000, "hello"),          # no camera emoji: not listed
                        (3, 50, "dev.fit3.home", "Fit 3 Link", 0, "")]
        self.sent = []; self.point = (128, 200)
        self.e.hook(0x2c0e6ef4, lambda em: 1)
        self.e.hook(0x2c0ed1f8, self.fetch_notice)
        self.e.hook(0x2c0eb840, self.list_notice)
        self.e.hook(0x2c112f58, lambda em: self.sent.append((em.arg(0), self.e.cstr(em.arg(1), 120)[:em.arg(2)])) or 1)
        self.e.hook(0x2c224f2c, lambda em: 0)
        self.e.hook(0x2c279310, lambda em: self.e.write(em.arg(1), struct.pack("<ii", *self.point)) or 0)
    def put_notice(self, rec, n):
        key, seq, pkg, title, timestamp, text = n
        self.e.write(rec, bytes([0x20, 1])); self.e.w32(rec + 0x118, key); self.e.w32(rec + 0x124, seq)
        self.e.write(rec + 0x1b0, struct.pack("<Q", timestamp))
        for off, value in ((0x1b8, title), (0x25a, text), (0x524, pkg)):
            self.e.write(rec + off, value.encode() + b"\0")
    def fetch_notice(self, em):
        group = [n for n in self.notices if n[0] == em.arg(2)]
        self.e.write(em.arg(4), bytes([len(group)]))
        if em.arg(3) < len(group): self.put_notice(em.arg(0), group[em.arg(3)])
        return 0
    def list_notice(self, em):
        self.e.write(em.arg(5), bytes([len(self.notices)]))
        if em.arg(4) >= len(self.notices): return 0
        self.put_notice(em.arg(0), self.notices[em.arg(4)]); return 1

def photo(seq):
    im = Image.new("RGB", (256, 341))
    for y in range(341):
        for x in range(256): im.putpixel((x, y), (x, y * 255 // 340, 80))
    buf = io.BytesIO(); im.save(buf, format="JPEG", quality=75); jpeg = buf.getvalue()
    pal = [(((i >> 5) * 31 // 7) << 11) | ((((i >> 2) & 7) * 63 // 7) << 5) | ((i & 3) * 31 // 3) for i in range(256)]
    lut = bytes((((i >> 9) & 7) << 5) | (((i >> 5) & 7) << 2) | ((i >> 2) & 3) for i in range(4096))
    body = struct.pack("<256H", *pal) + lut + jpeg
    return b"PHJ1" + bytes([seq, 1]) + struct.pack("<HHHII", 256, 341, 0, len(jpeg), zlib.crc32(body)) + body

def status(seq, timestamp): return b"PST1" + bytes([seq, 0, 0, 1]) + struct.pack("<Q", timestamp)
s = Capture(); e = s.e; s.boot_fonts()
s.children = lambda o: children(e, o); s.labels = lambda o: Rig.labels(s, o); s.text = lambda o: Rig.text(s, o)
labels = lambda o: Rig.alltext(s, o)
hub = e.call(0x2c1ecc64, 0, 0, max_insns=400_000_000); e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1]); names = [labels(row) for row in rows]
row = rows[names.index(["WhatsApp viewer"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
argument = s.opens[-1][2]; record = 0x200fb4e4 + 0x10 * 0x30
mailbox=0x200f6bf4; site=0x2c1d17f2; hook=0x2c3a1000
e.write(mailbox, struct.pack("<IIII", 0x31484157, 1, 11, s.tick))
e.w32(0x200f6be0, 0)
# App data folder: missing on the first open unless --appdata-present; the app creates it with exactly one mkdir_p, and no later open calls it again.
APPDATA = "/user/appdata/whatsapp"
if args.appdata_present: s.dirs.add(APPDATA)
else: s.absent_dirs.add(APPDATA)
mk_before = len(s.mkdirs)   # the launcher boot already ensured /user/hub
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
assert s.mkdirs[mk_before:] == ([] if args.appdata_present else [APPDATA]), s.mkdirs[mk_before:]
print("appdata folder", "present: no mkdir_p" if args.appdata_present else "missing: mkdir_p once", flush=True)
assert e.u32(mailbox) == 0x31484157 and not s.sent, "stock firmware must not consume a mailbox"
e.w32(record + 0x10, app); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
def click(o): e.call(A["event_send"], o, 7, 0, max_insns=400_000_000)
def pump():
    s.tick += 300; e.call(0x2c28a46c, max_insns=4_000_000_000)
def hidden(o): return Rig.hidden(s, o)
def find(text):
    def walk(o):
        for c in children(e, o):
            if not hidden(c):
                if labels(c) == [text] and len(children(e, c)) in (1, 2): return c
                found = walk(c)
                if found: return found
    result = walk(app); assert result, (text, labels(app)); return result

# Opening on stock firmware must not arm the unsupported hook.
assert e.u32(0x200f6be0)==0
assert "Enable notification button" not in labels(app)

def fingerprint(value):
    h = 2166136261
    for b in value.encode("utf-8"): h = ((h ^ b) * 16777619) & 0xffffffff
    return f"{h:08x}"
def command(timestamp, title, text=CAMERA): return f"WA PHOTO {timestamp} {fingerprint(title)} {fingerprint(text)}"
def back(): e.call(A["event_send"], app, 12, 0, max_insns=400_000_000)
def bubble(image): return bool(e.u32(image + 0x24) & (1 << 15))
def deliver(seq, timestamp):
    s.virtual["/user/appdata/whatsapp/waphoto.bin"] = photo(seq); s.virtual["/user/appdata/whatsapp/waphotost.bin"] = status(seq, timestamp); pump()
    for path, data in s.written.items():                       # the band's cache copies become readable
        if path.startswith("/user/appdata/whatsapp/wac") and path != "/user/appdata/whatsapp/wacidx.bin": s.virtual[path] = bytes(data)
def sent(): return len(s.sent)
def is_req(entry, cmd): return entry[0] == 0xFFFFFFFE and re.fullmatch(r"F3C2:[0-9A-F]{2}:" + re.escape(cmd), entry[1]) is not None   # BLE reserved-seq text frame; the command id varies
# Picture is the last root child: image, status, zoom out, zoom in, previous, next.
picture = children(e, app)[-1]; image, message, minus, plus, older, newer = children(e, picture)
assert hidden(picture)
assert "Chat" not in labels(app) and "Fit 3 Link" not in labels(app), "only notifications with the camera emoji are listed"
click(find("First")); assert is_req(s.sent[-1], command(1700000000123, "First")), s.sent
deliver(1, 1700000000123)
assert hidden(message) and hidden(older) and hidden(newer), "a picture alone in its band stack has no arrows"
back(); assert hidden(picture), "back from picture returns to the list"
# "Second": the newest of three band records stacked in one notification (056, 456, 1456).
T = 1700000001456
click(find("Second")); assert is_req(s.sent[-1], command(T, "Second")), s.sent
assert not hidden(picture) and "Requesting photo..." in labels(picture)
s.virtual["/user/appdata/whatsapp/waphotost.bin"] = status(2, 1700000000123); pump()
assert "Requesting photo..." in labels(picture), "response for another timestamp must be ignored"
deliver(2, T)
assert hidden(message) and not hidden(older) and hidden(newer), "the stack's newest picture: only the previous arrow"
assert bubble(image); click(plus); assert not bubble(image), "zoom must retain pan gestures"
s.tick += 1000; click(older); assert is_req(s.sent[-1], command(T - 1000, "Second")), "a step asks for that band record's own picture"
deliver(3, T - 1000)
assert hidden(message) and not hidden(older) and not hidden(newer) and bubble(image), "the middle picture: both arrows, back at full view"
n = sent(); click(newer); assert sent() == n and hidden(newer) and not hidden(older), "stepping back to a seen picture uses the band's copy"
click(older); assert sent() == n and not hidden(newer), "and so does stepping forward again"
click(older); assert is_req(s.sent[-1], command(T - 1400, "Second")), s.sent
deliver(4, T - 1400)
assert hidden(older) and not hidden(newer), "the stack's oldest picture: only the next arrow"
n = sent(); click(newer); click(newer); assert sent() == n and hidden(newer), "the whole stack is cached"
back(); assert hidden(picture)
# History: the stack on top in message order (1456, 456, 056), then First; arrows cross notifications only here.
click(find("History")); assert not hidden(picture) and hidden(newer) and not hidden(older)
for _ in range(3): assert not hidden(older); click(older)
assert hidden(older) and not hidden(newer) and sent() == n, "four cached pictures, walked without a request"
back(); assert hidden(picture)
e.call(0x2c27b164, app, max_insns=400_000_000)
# A BL with a destination outside the loader must not be dereferenced.
e.write(site, struct.pack("<HH", 0xf000, 0xd000))
e.write(mailbox, struct.pack("<IIII", 0x31484157, 2, 12, s.tick))
previous=len(s.sent)
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
assert e.u32(mailbox)==0x31484157 and len(s.sent)==previous
e.call(0x2c27b164, app, max_insns=400_000_000)
# Simulate the firmware signature and a freshly selected live record. This checks
# the handoff contract end to end, but not a real window-manager transition.
e.write(site, struct.pack("<HH", 0xf1cf, 0xfc05))
e.write(hook-8, struct.pack("<II", 0x32434157, 0xcdbcbea8))
e.write(mailbox, struct.pack("<IIII", 0x31484157, 2, 12, s.tick))
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
assert e.u32(mailbox)==0, "fresh handoff must be consumed"
assert e.u32(0x200f6be0)==0x57414732, "opening the viewer must arm recognized firmware"
assert is_req(s.sent[-1], command(1700000001456, "Second")), s.sent     # the new instance's cache index is empty (the index file is not handed back)
assert "Requesting photo..." in labels(app)
e.call(0x2c27b164, app, max_insns=400_000_000)
assert s.mkdirs[mk_before:] == ([] if args.appdata_present else [APPDATA]), ("a later open created the folder again", s.mkdirs[mk_before:])
s.assert_clean("WhatsApp viewer")
print("WhatsApp viewer selection, matching, stack steps, cache, History, zoom and back checks passed")
