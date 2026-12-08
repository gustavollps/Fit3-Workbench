#!/usr/bin/env python3
"""Probe of the toolkit's lazy page mapper (FwEmu._unmapped): a word load through the pointer 0xffffffff, the instruction at stock 0x2c284e9a (`ldr r1,[r0]`, label drawing), on a fresh emulator.
Needs the private main image of the tile test: run after `CAPTURE_SCRIPT=watch/capture_tile.py ./scripts/capture-watch`, inside the watch emulator image:
    docker run --rm -v $PWD:/workspace -w /workspace --entrypoint python3 fit3-home-control-watch-emulator:local watch/tests/top_page_probe.py
Result observed 2026-11-30: UC_ERR_MAP when the top page 0xfffff000 was not touched before (12 of 12 runs with different hash seeds, code in RAM, flash or its alias); fine when it was."""
import sys
for part in ("src/emu", "src/firmware", "src/assets", "src/f3x"): sys.path.insert(0, "/opt/fit3-toolkit/" + part)
from fw_emu import FwEmu
CODE = 0x20700000
def fresh():
    e = FwEmu("/workspace/build/watch-emulator-private/main-tile.bin"); e.uc.mem_write(CODE, bytes.fromhex("0168" "7047")); return e      # ldr r1,[r0] ; bx lr
def read(e, a):
    try: e.call(CODE, a); return "ok"
    except Exception as ex: return "FAIL " + str(ex)[:34]
for name, before in (("fresh emulator", []), ("after 60 low pages", [0x1000 * i for i in range(1, 61)]), ("after wild pages elsewhere", [0x02f859d5, 0xf8d50695, 0x03a4c284, 0xf6cfcc88]),
                     ("after page 0 and the poison page", [0x8, 0xa5a5a5a5]), ("after the page below the top", [0xffffe000]), ("after 0xfffffffc (top page)", [0xfffffffc]), ("after 0xfffff000 (top page)", [0xfffff000])):
    e = fresh()
    for a in before: read(e, a)
    print("%-36s word load at 0xffffffff -> %s" % (name, read(e, 0xffffffff)))
