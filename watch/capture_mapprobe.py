#!/usr/bin/env python3
"""Run the pinned firmware/LVGL emulator and drive the Map probe from its Hub: the whole benchmark at coarse emulated time steps.

Private stock firmware and extracted/patched firmware never leave ignored build/.
Samsung language-pack fonts substitute for unavailable watch-only Roboto files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib
import subprocess
import sys

from emu_harness import ROOT, PIN, STOCK_HASH, Harness, make_parser, prepare, hub_virtual, run, children
parser = make_parser(__doc__)
parser.add_argument("--heap-only", action="store_true", help="stop after validating initial heap measurements")
parser.add_argument("--heap-total", action="store_true", help="after the initial heap checks, run only the two-tap heap total test")
args = parser.parse_args()
env = prepare(args)
toolkit, stock, output, package = env.toolkit, env.stock, env.output, env.package
from probe_lvgl import A
from rig import Rig


class Capture(Harness):
    def __init__(self):
        self.snapshots = []                # the probe log after every write: the heap search rewrites its last line, so a step shows only in between
        super().__init__(env, hub_virtual(args, "map_probe"), writable=lambda path: path == "/user/mapprobe.txt")
        self.screen_off_calls = []
        self.hook_screen_power(record_disabled=False)
        self.e.hook(0x2c224d60, lambda em: self.screen_off_calls.append(em.arg(0)) or 0)
    @property
    def pos(self): return self.virtual.get("/user/mapprobe.pos")
    @pos.setter
    def pos(self, data):               # /user/mapprobe.pos, set by the test
        if data is None: self.virtual.pop("/user/mapprobe.pos", None)
        else: self.virtual["/user/mapprobe.pos"] = data
    @property
    def log(self): return self.written.get("/user/mapprobe.txt", bytearray())
    def file_write(self, em):
        n = super().file_write(em)
        h = self.fd.get(em.arg(0))
        if h is not None and h.path == "/user/mapprobe.txt": self.snapshots.append(bytes(self.log))
        return n
    @property
    def saves(self): return self.write_opens.get("/user/mapprobe.txt", 0)

s = Capture(); e = s.e; loaded = s.boot_fonts()
# The benchmark makes and frees LVGL memory on every frame: with the old bump allocator the leaked total grew by ~1.6 MB over its 72 s and LVGL wrote objects over
# the app's code (seen at 10 Hz: an event callback read from overwritten memory, "invalid instruction" inside the app image). The band frees and reuses that memory, so does
# the harness's LVGL heap (watch/emu_heap.py, first fit with a working free). Live bytes before and after the benchmark tell a real leak from the harness's.
fw_heap = s.lvgl_heap

hub = e.call(0x2c1ecc64, 0, 0)
e.w32(0x200fbd04, hub); e.write(0x200fbcf7, bytes([4]))
rows = children(e, children(e, hub)[1])
labels = lambda o: Rig.alltext(s, o)
s.children = lambda o: children(e, o)
s.labels = lambda o: Rig.labels(s, o)
s.text = lambda o: Rig.text(s, o)
names = [labels(row) for row in rows]
print("Actual AppHub rows:", names, flush=True)
assert ["Home controls"] in names and ["Map probe"] in names, names   # the demo Hub also lists Counter and Dice
def shot(screen, name):
    s.show(screen)
    e.call(0x2c2782a8, screen)
    s.tick += 30
    e.call(0x2c28a46c, max_insns=4_000_000_000)
    s.png(str(output / name), scale=1)
    print("Captured", name, flush=True)
if not s.startup:                  # emulator-only square Hub rows, needed only without the boot-ROM models (docs/watch-emulator.md, "Rounded cards")
    for item in rows:
        e.call(0x2c27d6f6, item, 0, 0)
shot(hub, "mapprobe-hub.png")
row = rows[names.index(["Map probe"])]
e.call(A["event_send"], row, 1, 0); e.call(A["event_send"], row, 7, 0)
assert s.opens and s.opens[-1][:2] == (2, 0x10), s.opens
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
def tap(text):
    hits = [o for o in all_visible(app, []) if labels(o) == [text] and len(children(e, o)) == 1]
    assert len(hits) == 1, (text, [labels(o) for o in hits], vtext())
    e.call(A["event_send"], hits[0], 7, 0)
def run(ms, step=50):
    for _ in range(ms // step):
        s.tick += step
        try: e.call(0x2c28a46c, max_insns=4_000_000_000)
        except Exception:
            print('Probe log at failure:', bytes(s.log).decode('ascii', 'replace'), flush=True)
            raise
def snap(name):
    s.show(app); s.png(str(output / name), scale=1); print("Captured", name, flush=True)
def logtext():
    return bytes(s.log).decode("latin-1")
import time
t0 = time.time()
# the app starts: heap is measured on the first ticks, then config 1 runs
run(300)
assert s.screen_off_calls == [1], s.screen_off_calls
text = logtext(); print(text, flush=True)
assert "map_probe 4" in text and "start heap: app block >=" in text and "start heap: lvgl block >=" in text, text
assert "start bitmap held: app block >=" in text and "start bitmap and map held: app block >=" in text, text
assert "start heap: app block >= 524288 B" in text and "start bitmap and map held: app block >= 524288 B" in text, text
assert "start heap: lvgl block >= 131072 B" in text, text
assert any(b"app last freed 0 B; allocating 32768 B" in s for s in s.snapshots)
assert any(b"app last freed 0 B; freeing 32768 B" in s for s in s.snapshots)
assert any(b"app last freed 32768 B; allocating 65536 B" in s for s in s.snapshots)
if args.heap_only:
    print("Map probe initial heap checks passed", flush=True)
    sys.exit(0)
if args.heap_total:
    # app_malloc with a chosen limit: NULL past it (the harness heap itself would raise)
    limit = {"n": 64}; held = lambda: len([1 for n in blocks.values() if n == 32768]); blocks = {}
    def alloc(em):
        n = em.arg(0)
        if n == 32768 and held() >= limit["n"]: return 0
        a = s.app_heap.alloc(n); blocks[a] = n; return a
    def free(em): blocks.pop(em.arg(0), None); s.app_heap.free(em.arg(0)); return 0
    e.hook(0x2c0eb00c, alloc); e.hook(0x2c0eb018, free)
    limit["n"] = 40
    tap("Heap"); run(300); assert "Sure" in vtext() and "heap total" not in logtext(), "one tap must not start it"
    snap("mapprobe-heap-armed.png")
    run(6000); tap("Sure"); run(300); assert "heap total" not in logtext(), "a late second tap must only arm it again"
    tap("Sure"); run(1000); assert "map_probe 4 heap total test" in logtext() and held() > 0, logtext()
    tap("Next"); tap("Drag"); assert held() > 0
    snap("mapprobe-heap-running.png")
    run(9000); print(logtext(), flush=True)
    assert "RESULT: NULL returned, held 1310720 B, overlaps 0\nall freed" in logtext(), logtext()
    assert held() == 0 and any("end 1280 KiB" in t for t in vtext()), vtext()
    assert any(b"held 1277952 B; allocating one more" in x for x in s.snapshots)      # a reset leaves the last good total in the file
    snap("mapprobe-heap-done.png")
    s.opens.clear(); tap("Exit"); assert s.opens and s.opens[-1][0] == 3, s.opens
    s.opens.clear(); e.call(A["event_send"], app, 12, 0)
    print("Heap total test passed", flush=True); sys.exit(0)
# a file written under the running app: the log notices it, with the sequence number
s.pos = b"POS1" + (7).to_bytes(4, "little") + bytes(8)
run(1300)
assert "pos file: seq 7, 16 B" in logtext(), logtext()
assert "c1 bpp4 256x256 inv 32832 B: ok" in logtext(), logtext()      # 64 palette + 256*128 pixels
s.pos = b"POS1" + (8).to_bytes(4, "little") + bytes(8)
run(1300)
assert "pos file: seq 8, 16 B" in logtext(), logtext()
snap("mapprobe-1-running.png")
# the whole benchmark: 7 configs x (4 s + 4 s) of emulated time
live0, allocs0, frees0 = fw_heap.live_bytes, fw_heap.allocs, fw_heap.frees
run(7 * 10000 + 2000, step=50)
print("emulator LVGL heap: high-water %#x, live %d B before the benchmark, %d B after; the benchmark made %d allocs and %d frees; peak live %d B, %d free ranges, largest %d B"
      % (e.heap, live0, fw_heap.live_bytes, fw_heap.allocs - allocs0, fw_heap.frees - frees0, fw_heap.peak_live, len(fw_heap.sizes), max(fw_heap.sizes, default=0)), flush=True)
text = logtext(); print(text, flush=True)
for k in range(1, 8):
    assert "c%d bpp" % k in text, (k, text)
assert text.count("   max: made") == 7 and text.count("   10hz: made") == 7 and text.count("   dot: moves") == 7, text
import re
for m in re.finditer(r"   (max|10hz): made (\d+) \(([\d.]+)/s\) drawn (\d+)", text):
    assert int(m.group(2)) > 0 and int(m.group(4)) > 0, ("a config made no frame or LVGL drew none", m.group(0))
assert "end heap: app block >=" in text and text.rstrip().endswith("done"), text
assert s.screen_off_calls == [1], s.screen_off_calls          # restored only at destroy
snap("mapprobe-2-done-drag.png")
assert "done" in vtext() or any("x" in t for t in vtext()), vtext()
# the benchmark again on config 1 (the first run's numbers for it were odd in the emulator: warm-up or real?)
n_before = len(logtext())
tap("Auto"); assert "Drag" in vtext(), vtext(); run(10500)
print("SECOND PASS of config 1:\n" + logtext()[n_before:], flush=True)
tap("Auto") if "Auto" in vtext() else None
# buttons: Drag/Auto toggles and the pictures follow
tap("Drag") if "Drag" in vtext() else None
run(500)
assert "Auto" in vtext(), vtext()
tap("Next"); run(500); snap("mapprobe-3-next.png")
# the Exit button leaves like the back gesture (the map keeps its own swipes)
s.opens.clear(); tap("Exit"); assert s.opens and s.opens[-1][0] == 3, ("Exit should leave", s.opens)
# the app closes cleanly: destroy restores the screen timeout and frees everything
s.opens.clear()
e.call(A["event_send"], app, 12, 0)
assert s.opens and s.opens[-1][0] == 3, ("back from the probe should leave", s.opens)
s.assert_clean()
print("Map probe capture passed in %.0f s of host time" % (time.time() - t0), flush=True)
