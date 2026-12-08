#!/usr/bin/env python3
"""Run the installed probe's read-only sampling code against pinned stock AZA3.

The emulator supplies reset-initialized topic RAM and synthetic PSRAM, not real
step updates or scheduler concurrency. No device access or firmware writes.
Run: CAPTURE_SCRIPT=watch/capture_step_observe.py scripts/capture-watch
"""
import hashlib
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOLKIT = Path('/opt/fit3-toolkit')
STOCK = ROOT / '.research/fit3-flasher/firmware/stock-aza3.bin'
assert subprocess.check_output(['git', '-C', str(TOOLKIT), 'rev-parse', 'HEAD'], text=True).strip() == 'c9ecea8a3278553c3e768d648dc090fc4725de4f'
assert hashlib.sha256(STOCK.read_bytes()).hexdigest() == '25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a'
for part in ('src/emu', 'src/firmware'):
    sys.path.insert(0, str(TOOLKIT / part))
import fwx
from fw_emu import FwEmu

private = ROOT / 'build/watch-emulator-private'
private.mkdir(parents=True, exist_ok=True)
main = private / 'step-observe-stock.bin'
main.write_bytes(fwx.components(STOCK)[fwx.MAIN])
obj, raw = private / 'step-observe.elf', private / 'step-observe.bin'
subprocess.run(['arm-none-eabi-gcc', '-mcpu=cortex-m4', '-mthumb', '-Os', '-nostdlib', '-Wl,-Ttext=0x20180000', '-Wl,-e,observe_step', '-o', str(obj), str(ROOT / 'watch/tests/step_observe_arm.c')], check=True)
subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', str(obj), str(raw)], check=True)
e = FwEmu(str(main))
e.write(0x200e7688, e.img[0x2c3a03a4-0x2c080000:0x2c3a03a4-0x2c080000+(0x200fe2dc-0x200e7688)])
e.uc.mem_map(0x3ce00000, 0x100000); e._pages.add(0x3ce00000)
e.write_code(0x20180000, raw.read_bytes())
topic, record = 0x200f7bc0, 0x3ce7d1ec
out = e.alloc(4, 0)
e.w32(record, 42); e.w32(record + 4, 1234)
before = e.read(record, 8)
assert e.call(0x20180000, out) == 3 and e.u32(out) == 1234
assert e.read(record, 8) == before, 'record changed during observation'
e.w32(topic, 0); e.w32(out, 99)
assert e.call(0x20180000, out) == 1 and e.u32(out) == 99
print('ARM emulator: stock firmware fingerprint and count pass; absent topic rejected; record unmodified')
