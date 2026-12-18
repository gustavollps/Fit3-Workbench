#!/usr/bin/env python3
"""Render the WhatsApp viewer's notification list with two synthetic notifications (band catalog image).

Run CAPTURE_SCRIPT=watch/capture_whatsapp_list.py scripts/capture-watch
Writes build/screenshots/whatsapp-viewer-list.png (256 x 402, the firmware LVGL renderer's flush).
The two notifications and their senders are invented; no photo is transferred and no
notification is armed, so this shows the list only.
"""
import struct
from emu_harness import Harness, make_parser, prepare, hub_virtual, children
from probe_lvgl import A
from rig import Rig

parser = make_parser(__doc__, hub_options=False)
args = parser.parse_args(); args.install = []
env = prepare(args, kind="project-hub")

class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args, "whatsapp_viewer"), writable=lambda p: p == "/user/noticedump.txt")
        self.notices = [(1, 11, "com.whatsapp", "Alex", 1700000000123),
                        (2, 12, "com.whatsapp", "Sam", 1700000001456)]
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
        for off, value in ((0x1b8, title), (0x25a, "\U0001F4F7 Photo"), (0x524, pkg)):   # the camera emoji: the list keeps picture messages only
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

s = Capture(); e = s.e; s.boot_fonts()
s.children = lambda o: children(e, o); s.labels = lambda o: Rig.labels(s, o); s.text = lambda o: Rig.text(s, o)
labels = lambda o: Rig.alltext(s, o)
hub = e.call(0x2c1ecc64, 0, 0, max_insns=400_000_000); e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1]); names = [labels(row) for row in rows]
row = rows[names.index(["WhatsApp viewer"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
argument = s.opens[-1][2]; record = 0x200fb4e4 + 0x10 * 0x30
app = e.call(e.u32(record + 0x1c) & ~1, argument, max_insns=400_000_000)
e.w32(record + 0x10, app); e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
s.tick += 300; e.call(0x2c28a46c, max_insns=4_000_000_000)
texts = labels(app)
assert "Alex" in texts and "Sam" in texts, texts
s.show(app); e.call(0x2c2782a8, app)            # make the viewer the visible screen and draw it (as capture_photo.py's snap does)
s.tick += 30; e.call(0x2c28a46c, max_insns=4_000_000_000)
s.png(str(args.out.resolve() / "whatsapp-viewer-list.png"), scale=1); print("Captured whatsapp-viewer-list.png", flush=True)
s.assert_clean("WhatsApp viewer list")
print("WhatsApp viewer list with two notifications rendered:", texts)
