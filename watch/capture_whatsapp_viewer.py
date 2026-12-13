#!/usr/bin/env python3
"""Exercise WhatsApp viewer selection, response matching and picture navigation.

Run CAPTURE_SCRIPT=watch/capture_whatsapp_viewer.py scripts/capture-watch.
Notifications and transferred photos are synthetic; this does not test Bluetooth,
Android URI permissions, native notification buttons, or physical gestures/panning.
"""
import io
import struct
import zlib
from emu_harness import Harness, make_parser, prepare, hub_virtual, children
from PIL import Image
from probe_lvgl import A
from rig import Rig

parser = make_parser(__doc__, hub_options=False)
args = parser.parse_args(); args.install = []
env = prepare(args, kind="project-hub")

class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args, "whatsapp_viewer"), writable=lambda p: p == "/user/noticedump.txt")
        self.notices = [(1, 11, "com.whatsapp", "First", 1700000000123),
                        (2, 12, "com.whatsapp", "Second", 1700000001456),
                        (3, 50, "dev.fit3.home", "Fit 3 Link", 0)]
        self.sent = []; self.point = (128, 200)
        self.e.hook(0x2c0e6ef4, lambda em: 1)
        self.e.hook(0x2c0ed1f8, self.fetch_notice)
        self.e.hook(0x2c0eb840, self.list_notice)
        self.e.hook(0x2c112f58, lambda em: self.sent.append((em.arg(0), self.e.cstr(em.arg(1), 120)[:em.arg(2)])) or 1)
        self.e.hook(0x2c224f2c, lambda em: 0)
        self.e.hook(0x2c279310, lambda em: self.e.write(em.arg(1), struct.pack("<ii", *self.point)) or 0)
    def put_notice(self, rec, n):
        key, seq, pkg, title, timestamp = n
        self.e.write(rec, bytes([0x20, 1])); self.e.w32(rec + 0x118, key); self.e.w32(rec + 0x124, seq)
        self.e.write(rec + 0x1b0, struct.pack("<Q", timestamp))
        for off, value in ((0x1b8, title), (0x524, pkg)):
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
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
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

# Stock firmware must not be armed, even on a deliberate tap.
e.w32(0x200f6be0,0)
click(find("Enable notification button"))
assert e.u32(0x200f6be0)==0

def fingerprint(value):
    h = 2166136261
    for b in value.encode("utf-8"): h = ((h ^ b) * 16777619) & 0xffffffff
    return f"{h:08x}"
def command(timestamp, title): return f"WA PHOTO {timestamp} {fingerprint(title)} {fingerprint('')}"
def back(): e.call(A["event_send"], app, 12, 0, max_insns=400_000_000)
def bubble(image): return bool(e.u32(image + 0x24) & (1 << 15))
# Picture is the last root child, with image, status and two zoom targets.
picture = children(e, app)[-1]; image, message, minus, plus = children(e, picture)
assert hidden(picture)
click(find("Second")); assert s.sent[-1] == (50, command(1700000001456, "Second")), s.sent
assert not hidden(picture) and "Requesting photo..." in labels(picture)
s.virtual["/user/photo0.bin"] = photo(1)
s.virtual["/user/waphotost.bin"] = status(1, 1700000000123); pump()
assert "Requesting photo..." in labels(picture), "response for another timestamp must be ignored"
s.virtual["/user/waphotost.bin"] = status(1, 1700000001456); pump()
assert hidden(message), "matched response should load the photo"
assert bubble(image); click(plus); assert not bubble(image), "zoom must retain pan gestures"
back(); assert hidden(picture), "back from picture returns to the list"
click(find("First")); assert s.sent[-1] == (50, command(1700000000123, "First")), s.sent
s.virtual["/user/photo0.bin"] = photo(2); s.virtual["/user/waphotost.bin"] = status(2, 1700000000123); pump()
assert hidden(message) and bubble(image), "reopening after zoom must restore back gestures at 1x"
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
click(find("Enable notification button"))
assert e.u32(0x200f6be0)==0x57414732, "explicit tap must keep recognized firmware armed"
assert s.sent[-1] == (50, command(1700000001456, "Second")), s.sent
assert "Requesting photo..." in labels(app)
e.call(0x2c27b164, app, max_insns=400_000_000)
s.assert_clean("WhatsApp viewer")
print("WhatsApp viewer selection, matching, zoom and back checks passed")
