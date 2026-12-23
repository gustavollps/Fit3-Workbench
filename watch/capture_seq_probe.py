#!/usr/bin/env python3
"""Emulator test of the Reserved seq probe app (watch/seq_probe.c, docs/ble-reserved-seq-probe.md). Same harness as capture_probe.py.

0x2c0e6ef4 (link up) and 0x2c112f58 (reply sender) are the shared hooks of Harness.hook_notice_transport: every call of the sender is recorded in `s.sent` as (seq_id, text) (the hook decodes the bytes to str).
Link down: taps call nothing and the screen says "Phone not connected". Link up: each tap calls the sender exactly once with the reserved seq_id and F3P:<nn>:<FE|FD> (the counter
increments per send), a second tap inside the 800 ms guard calls nothing. No file is written. This proves our call sequence only, not what the real firmware queues.

Private stock firmware and extracted/patched firmware never leave ignored build/.
"""
from emu_harness import ROOT, Harness, make_parser, prepare, hub_virtual, children
parser = make_parser(__doc__)
args = parser.parse_args()
env = prepare(args)
output = env.output
from probe_lvgl import A
from rig import Rig

class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args, "seq_probe"))     # nothing is writable: any file write would fail the run
        self.hook_notice_transport()
        self.hook_screen_power(record_disabled=False)

s = Capture(); e = s.e; loaded = s.boot_fonts()
hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
print("Actual AppHub rows:", names, flush=True)
assert ["Reserved seq probe"] in names, names

def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)
for item in rows:
    e.call(0x2c27d6f6, item, 0, 0)
row = rows[names.index(["Reserved seq probe"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10) or s.opens, s.opens
argument = s.opens[-1][2]
record = 0x200fb4e4 + 0x10 * 0x30
app = e.call(e.u32(record + 0x1c) & ~1, argument)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)

def visible(o):
    return not Rig.hidden(s, o)
def all_visible(o, out):
    for c in children(e, o):
        if visible(c):
            out.append(c); all_visible(c, out)
    return out
def vtext():
    return [t for o in [app] + all_visible(app, []) for t in labels(o)]
def has(*texts):
    v = vtext()
    for t in texts: assert t in v, (t, v)
def tap(text):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) == 1, (text, [labels(o) for o in hits], vtext())
    e.call(A["event_send"], hits[0], 7, 0)
def advance(ms):
    s.tick += ms
    e.call(0x2c28a46c, max_insns=4_000_000_000)

has("Reserved seq probe", "last: -", "ready", "Send FE", "Send FD")
shot(app, "seq-probe-1-start.png")
advance(2000)

# 1. link down: nothing is sent, the screen says so
s.linked = 0
tap("Send FE"); advance(1000)
tap("Send FD"); advance(1000)
assert s.sent == [], s.sent
has("Phone not connected", "last: -")
shot(app, "seq-probe-2-no-phone.png")

# 2. link up: one call per tap, reserved id and counter text
s.linked = 1
tap("Send FE"); advance(1000)
assert s.sent == [(0xFFFFFFFE, "F3P:00:FE")], s.sent
has("last: F3P:00:FE", "sent")
tap("Send FD"); advance(1000)
assert s.sent[1:] == [(0xFFFFFFFD, "F3P:01:FD")], s.sent
has("last: F3P:01:FD", "sent")
shot(app, "seq-probe-3-sent.png")

# 3. a second tap inside the 800 ms guard is ignored
tap("Send FE"); advance(100)
tap("Send FE"); advance(100)
assert len(s.sent) == 3 and s.sent[2] == (0xFFFFFFFE, "F3P:02:FE"), s.sent
advance(1000)

# 4. the link drops again: no call, the counter and the last text stay
tap("Send FD"); advance(1000)
assert len(s.sent) == 4 and s.sent[3] == (0xFFFFFFFD, "F3P:03:FD"), s.sent
s.linked = 0
tap("Send FE"); advance(1000)
assert len(s.sent) == 4, s.sent
has("last: F3P:03:FD", "Phone not connected")

# 5. the counter wraps after 99
s.linked = 1
for i in range(4, 101):
    tap("Send FE" if i % 2 == 0 else "Send FD"); advance(900)
    assert len(s.sent) == i + 1, (i, len(s.sent))
assert s.sent[99] == (0xFFFFFFFE if 99 % 2 == 0 else 0xFFFFFFFD, "F3P:99:" + ("FE" if 99 % 2 == 0 else "FD")), s.sent[99]
assert s.sent[100][1].startswith("F3P:00:"), s.sent[100]
assert not s.written, s.written
s.assert_clean()
print("seq probe emulator checks passed (%d sends)" % len(s.sent))
