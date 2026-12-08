#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and launch our installed app from its Hub.

Private stock firmware and extracted/patched firmware never leave ignored build/.
Samsung language-pack fonts substitute for unavailable watch-only Roboto files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

from emu_harness import ROOT, PIN, STOCK_HASH, Harness, make_parser, prepare, hub_virtual, children
parser = make_parser(__doc__)
parser.add_argument("--source-preview", action="store_true", help="also export a source-object approximation")
args = parser.parse_args()
env = prepare(args)
toolkit, stock, output, package = env.toolkit, env.stock, env.output, env.package
from probe_lvgl import A
from rig import Rig

class Capture(Harness):
    def __init__(self):
        super().__init__(env, hub_virtual(args))
        self.hook_notice_transport()

s = Capture(); e = s.e; loaded = s.boot_fonts()
hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
# Reuse the test rig's real label traversal, not a reconstructed UI.
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
assert ["Home controls"] in names, names
print("Actual AppHub rows:", names, flush=True)

def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    assert s.flushes, "No real framebuffer flush"
    rendered = s.png(str(output / name), scale=1)
    if name in ("watch-hub.png", "watch-hub-unmodified.png", "watch-hub-return.png"):
        # Memory labels survive renderer failures. Check visible white glyphs in
        # each name region too, excluding the colored icons and heading.
        for top, bottom in ((85, 125), (185, 225), (275, 330))[:len(rows)]:
            white = sum(min(pixel) > 220 for pixel in
                        rendered.crop((84, top, 252, bottom)).getdata())
            assert white > 30, f"Hub row text vanished in {name} at y={top}"
    print("Captured", name, "real RGB565 framebuffer", flush=True)

# The unmodified Hub (rounded rows) is the first frame. Until fidelity step 4 the harness drew the rows square and rendered the unmodified Hub in a separate
# process: without the boot-ROM models (memset, memcpy, heap) the renderer's rounded-mask state was garbage, corrupted rounded cards and erased later labels.
# With them (the default) the rounded Hub renders cleanly and later frames are unaffected (2026-12-01: raw, then square rows, Home controls, back: the square
# Hub captures use rounded rows with startup enabled; --no-startup uses square rows.
if s.startup:
    shot(hub, "watch-hub-unmodified.png")
    (output / "watch-hub.png").write_bytes((output / "watch-hub-unmodified.png").read_bytes())
    print("Captured watch-hub.png (= the unmodified Hub)", flush=True)
else:
    for item in rows:
        e.call(0x2c27d6f6, item, 0, 0)
    shot(hub, "watch-hub.png")
row = rows[names.index(["Home controls"])]
e.call(A["event_send"], row, 1, 0)
e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
argument = s.opens[-1][2]
assert argument == 0x100
record = 0x200fb4e4 + 0x10 * 0x30
e.max_insns = 400_000_000          # building the circle grid (8 buttons with icons) takes more than the default 3 M instructions
app = e.call(e.u32(record + 0x1c) & ~1, argument)
e.w32(record + 0x10, app)
e.call(e.u32(record + 0x24) & ~1, 0, 0, 0)
texts = labels(app)
assert all(name in texts for name in ("Kitchen", "Living room", "Pool", "Porch", "Climbing wall", "Bedroom", "Office")), texts
def visible_controls():
    """the 8 round buttons: children of the scrolling grid, which is the app screen's only child (watch/home_controls.c)"""
    (grid,) = children(e, app)
    return [o for o in children(e, grid) if not Rig.hidden(s, o)]
def visible_text():
    return [text for o in visible_controls() for text in labels(o)]
NAMES = ("Kitchen", "Living room", "Climbing wall", "Porch", "Pool", "Office", "Bedroom", "All off")
# Logical ID order must equal the Android companion's slot order (Backend.kt defaultSelectors).
ANDROID = ROOT / "android/app/src/main/java/dev/fit3/home/Backend.kt"
import re as _re
_sel = _re.search(r'defaultSelectors = listOf\(([^)]*)\)', ANDROID.read_text()).group(1)
assert [x.strip().strip('"') for x in _sel.split(",")] == ["KITCHEN_LIGHTS", "LIVING_ROOM_LIGHTS", "BUG_TRAP", "PORCH_LIGHTS", "POOL_LIGHTS", "OFFICE_LIGHTS", "BEDROOM_LIGHTS"], _sel
assert all(name in visible_text() for name in NAMES), visible_text()
# Two columns, every control on one screen, every label inside its button.
e.call(A["update_layout"], app)
coords = lambda o: tuple(e.u32(o + 0x14 + 4 * k) - (1 << 32) * (e.u32(o + 0x14 + 4 * k) >> 31) for k in range(4))
buttons = [o for o in visible_controls() if any(n in labels(o) for n in NAMES)]
assert len(buttons) == 8, len(buttons)
columns = sorted({coords(b)[0] for b in buttons})
assert len([x for x in columns if x < 128]) >= 1 and len([x for x in columns if x >= 128]) >= 1, columns
layout = []
for b in buttons:
    bx1, by1, bx2, by2 = coords(b)
    assert 0 <= bx1 and bx2 <= 255 and 0 <= by1, (labels(b), coords(b))   # the grid scrolls: the 4th row lies below the 402 px display
    icon, name_label, line_label = children(e, b)
    for label in (name_label, line_label):
        lx1, ly1, lx2, ly2 = coords(label)
        assert bx1 <= lx1 and lx2 <= bx2 and by1 <= ly1 and ly2 <= by2, ("label outside button", labels(b), coords(b), coords(label))
    lines = labels(b)[0].count("\n") + 1
    assert (coords(name_label)[3] - coords(name_label)[1] + 1) < 32 * lines, ("unexpected wrap", labels(b), coords(name_label))
    # the name and the result line share the lower half of the circle: a result replaces the name (home_render), so they overlap by design
    layout.append({"text": labels(b)[0], "button": coords(b)})
for LONGEST in ("No notice", "64/99/99"):   # the widest result texts must fit the line without wrapping
  for b in buttons:
    line_label = children(e, b)[2]
    e.call(A["label_set_text"] if "label_set_text" in A else 0x2c28e98c, line_label, e.put_cstr(LONGEST))
  e.call(A["update_layout"], app)
  for b in buttons:
    lx1, ly1, lx2, ly2 = coords(children(e, b)[2]); bx1, by1, bx2, by2 = coords(b)
    assert by1 <= ly1 and ly2 <= by2 and (ly2 - ly1 + 1) < 32, ("result line does not fit", labels(b), coords(b), (lx1, ly1, lx2, ly2))
    e.call(A["label_set_text"] if "label_set_text" in A else 0x2c28e98c, children(e, b)[2], e.put_cstr(""))
if args.source_preview:
    from source_preview import save_preview
    e.call(A["update_layout"], app)
    save_preview(s, app, output / "source-home.png", children, A)
shot(app, "watch-controls.png")
# Real touch and timer handlers run from the relocated .f3x against the emulated
# phone side. The app timer runs inside lv_timer_handler (0x2c28a46c). A button's name label is
# replaced by its result line while one shows, so the buttons are looked up once, by name.
BY_NAME = {labels(b)[0]: b for b in buttons}
assert sorted(BY_NAME) == sorted(NAMES), sorted(BY_NAME)
def press(name):
    e.call(A["event_send"], BY_NAME[name], 7, 0)
def pump(ms):
    s.tick += ms
    e.call(0x2c28a46c, max_insns=4_000_000_000)
def line(name):
    return labels(BY_NAME[name])[1:]
def shown():
    return {n: l[0] for n in NAMES for l in [line(n)] if l and l[0]}
RESULT_FILE = "/user/home_result.bin"   # the companion's status file (watch/notice.h): {seq, status} per device, never written by the band
file_seq = [0] * 8
def answer(name, status):
    """the companion finished a command for `name`: bump its seq in the status file and set the status"""
    d = NAMES.index(name); file_seq[d] = file_seq[d] % 255 + 1
    raw = bytearray(s.virtual.get(RESULT_FILE, bytes(48))); raw[2 * d], raw[2 * d + 1] = file_seq[d], status
    s.virtual[RESULT_FILE] = bytes(raw)
# 1. Phone link down: nothing is sent.
press("Kitchen"); assert shown() == {"Kitchen": "No phone"}, shown(); assert not s.sent
# 2. Link up, no companion notice on the band (another app's and the PING test's only).
s.linked = 1
s.notices = [(1003, 50, "com.whatsapp", "Alice", "KITCHEN accepted"),
             (70009, 70, "dev.fit3.home", "Fit3 safe PING test", "On the Fit3, reply PING.")]
press("Pool"); assert line("Pool") == ["2/2/1"], shown(); assert not s.sent   # in place of "No notice": groups, records, companion records
shot(app, "watch-controls-unavailable.png")
# 3. Every control, companion notice present (results through the status file): exact label to the newest
#    notice, "Sending" until the companion's file entry for that device changes, then its status.
LABELS = ["KITCHEN", "LIVING", "CLIMB", "PORCH", "POOL", "OFFICE", "BED", "ALL OFF"]
s.notices.append((70009, 40, "dev.fit3.home", "Fit 3 Link", ""))
seq = 40
transport_log = []
for name, label in zip(NAMES, LABELS):
    press(name)
    assert s.sent[-1] == (seq, label), (s.sent[-1], seq, label)
    assert line(name) == ["Sending"], (name, shown())
    pump(500); assert line(name) == ["Sending"], shown()   # no answer yet
    if name == "Kitchen": shot(app, "watch-controls-sent.png")
    answer(name, 5)
    pump(500); assert line(name) == ["Accepted"], (name, shown())
    transport_log.append({"control": name, "sent": label, "to_seq": s.sent[-1][0], "answer": "status file entry %d = accepted" % NAMES.index(name)})
shot(app, "watch-controls-accepted.png")
# 3b. Every button stays pressable while others are waiting: three presses in a row, three answers.
sent_count = len(s.sent)
for name in ("Kitchen", "Porch", "Office"): press(name)
assert [x[1] for x in s.sent[sent_count:]] == ["KITCHEN", "PORCH", "OFFICE"] and all(line(n) == ["Sending"] for n in ("Kitchen", "Porch", "Office")), (s.sent[sent_count:], shown())
press("Porch"); assert len(s.sent) == sent_count + 3, "a second press on a waiting button is ignored"
answer("Office", 5); pump(500); assert line("Office") == ["Accepted"] and line("Kitchen") == ["Sending"], shown()
# 4. A failure result and a missing answer.
answer("Porch", 3); answer("Kitchen", 5); pump(500); assert line("Porch") == ["Failed"] and line("Kitchen") == ["Accepted"], shown()
shot(app, "watch-controls-failed.png")
press("Pool"); pump(15_100); assert line("Pool") == ["No reply"], shown()
sent_count = len(s.sent); pump(1000); assert len(s.sent) == sent_count, "no automatic retry"
# 5. Unrelated companion notices cannot replace the current reply target.
current_seq = s.notices[-1][1]
seq += 100
s.notices.append((70009, seq, "dev.fit3.home", "Unrelated status", "Control lights"))
press("Bedroom"); assert s.sent[-1] == (current_seq, "BED"), s.sent[-1]
assert line("Bedroom") == ["Sending"], shown()
answer("Bedroom", 5); pump(500); assert line("Bedroom") == ["Accepted"], shown()
assert s.fetches < 64 * 200, s.fetches
# Back uses our app's real handler and the Hub's native window contract.
s.opens.clear()
e.call(A["event_send"], app, 12, 0)
assert s.opens and s.opens[-1][0] == 3, s.opens
# Replay the manager without deleting the active LVGL screen: first restore the
# retained Hub, then delete the departing app. Upstream test_host.py only tests
# callbacks, so it does not establish a safe rendering order for the transition.
e.call(0x2c275b16, hub)
e.call(A["obj_del"], app)
e.w32(record + 0x10, 0)
e.call(0x2c1ecd68, 0, 0, 0)
assert ["Home controls"] in [labels(row) for row in children(e, children(e, hub)[1])]
shot(hub, "watch-hub-return.png")
metadata = {
    "toolkit_commit": PIN, "stock_sha256": STOCK_HASH,
    "package": str(package), "package_sha256": hashlib.sha256(package.read_bytes()).hexdigest(),
    "renderer": "Actual AZA3 firmware LVGL code in upstream Unicorn emulator, RGB565 flush framebuffer",
    "hub_rows": names, "native_window_argument": argument,
    "verified_flow": ["initial Hub contains Home controls", "real Hub loads installed f3x",
                      "seven toggles and All off on one screen in two columns, each label inside its button",
                      "link down and missing notice send nothing",
                      "every control replies its exact companion label to the newest companion notice and reads the result file",
                      "failure result and missing answer reported; no automatic retry",
                      "results off: reply sent, button shows Sent, no polling",
                      "one result line under the pressed button; names and the widest result word fit inside each button",
                      "back returns to Hub"],
    "transport_log": transport_log,
    "hub_style": "Unmodified Hub (rounded rows) with the boot-ROM models on (default); watch-hub.png equals watch-hub-unmodified.png. With --no-startup the rows are drawn square (old rounded-mask corruption) and there is no unmodified capture.",
    "font_note": "Genuine Samsung OTA language-pack fonts substitute for absent watch-only Roboto font files; matching20/24/32 pixel sizes are used. Font weight/glyph subsets can differ from hardware.",
    "limits": "No RTOS, hardware Bluetooth, real touch/display or window-manager animation. Native window-manager opening is replayed as upstream test_host.py does. No device accessed or firmware flashed.",
    "installed_slots": sorted(s.virtual), "app_text": texts, "control_layout": layout,
}
s.assert_clean()
(output / "watch-capture.json").write_text(json.dumps(metadata, indent=2) + "\n")
print("Watch emulator capture passed", flush=True)
