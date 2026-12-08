#!/usr/bin/env python3
"""Offline firmware probe: stock topic 0x219 with a *simulated* RTOS mutex.

The stock topic lookup, getter and setter are actual AZA3 instructions. RTOS
mutex calls, memcpy, and PSRAM are modelled: these checks do NOT validate real
ROM return codes, object lifetime, scheduler races, or physical step updates.
The test candidate is intentionally NOT production code or an installable app.
Run: CAPTURE_SCRIPT=watch/capture_step_counter.py scripts/capture-watch
"""
import argparse
import hashlib
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PIN = 'c9ecea8a3278553c3e768d648dc090fc4725de4f'
STOCK_HASH = '25e692badec82afe111c517c19c5dbdb1d28c8558c2b027143c43f5c8d05998a'
parser = argparse.ArgumentParser()
parser.add_argument('--toolkit', type=Path, default=Path('/opt/fit3-toolkit'))
parser.add_argument('--stock', type=Path, default=ROOT / '.research/fit3-flasher/firmware/stock-aza3.bin')
a = parser.parse_args()
assert subprocess.check_output(['git', '-C', str(a.toolkit), 'rev-parse', 'HEAD'], text=True).strip() == PIN, 'Wrong toolkit revision'
assert hashlib.sha256(a.stock.read_bytes()).hexdigest() == STOCK_HASH, 'Wrong private stock input'
for p in ('src/emu', 'src/firmware'): sys.path.insert(0, str(a.toolkit / p))
import fwx
from fw_emu import FwEmu

private = ROOT / 'build/watch-emulator-private'
private.mkdir(parents=True, exist_ok=True)
main = private / 'step-stock-main.bin'
main.write_bytes(fwx.components(a.stock)[fwx.MAIN])
obj = private / 'step-probe.elf'
raw = private / 'step-probe.bin'
subprocess.run(['arm-none-eabi-gcc', '-mcpu=cortex-m4', '-mthumb', '-Os', '-nostdlib',
                '-Wl,-Ttext=0x20180000', '-Wl,-e,step_probe', '-o', str(obj),
                str(ROOT / 'watch/tests/step_topic_probe.c')], check=True)
subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', '-j', '.text', str(obj), str(raw)], check=True)
e = FwEmu(str(main)); base = 0x2c080000
# Reset entry's flash-to-RAM .data copy; no kernel or peripherals are initialized.
e.write(0x200e7688, e.img[0x2c3a03a4-base:0x2c3a03a4-base+(0x200fe2dc-0x200e7688)])
e.uc.mem_map(0x3ce00000, 0x100000); e._pages.add(0x3ce00000) # synthetic PSRAM
e.write_code(0x20180000, raw.read_bytes())
TOPIC, DATA, OS = 0x200f7bc0, 0x3ce7d1ec, 0x200f7320
TAKE, GIVE, MUTEX = 0x20010000, 0x20010010, 0x20170000
# Replace missing ROM RTOS calls with a deliberately explicit test model.
e.w32(OS + 0x44, TAKE | 1); e.w32(OS + 0x48, GIVE | 1)
e.w32(TOPIC + 8, MUTEX)
e.hook(0x2c2be678, lambda m: (m.write(m.arg(0), m.read(m.arg(1), m.arg(2))), m.arg(0))[1])
st = {'locked': False, 'busy': False, 'takes': [], 'gives': 0, 'mutate': False}
def take(m):
    h, timeout = m.arg(0), m.arg(1); st['takes'].append((h, timeout))
    if h != MUTEX or st['busy'] or st['locked']: return 1 # modelled failure, NOT verified ROM ABI
    st['locked'] = True
    if st['mutate']: m.w32(TOPIC, DATA + 8)
    return 0 # modelled success, NOT verified ROM ABI
def give(m):
    assert m.arg(0) == MUTEX and st['locked']
    st['locked'] = False; st['gives'] += 1; return 0
e.hook(TAKE, take); e.hook(GIVE, give)
out = e.alloc(8, 0); inp = e.alloc(8, 0)
checks = 0
def check(ok, text):
    global checks
    assert ok, text
    checks += 1; print('ok  ' + text, flush=True)
def read():
    e.w32(out, 0xdeadbeef); r = e.call(0x20180000, out); return r, e.u32(out)
check(e.call(0x2c0cb524, 0x219) == TOPIC, 'real stock lookup returns expected topic descriptor')
check(e.u32(TOPIC) == DATA, 'stock reset data points at fixed step record')
check(e.u32(e.call(0x2c0cb524, 0x210)) == DATA + 8, 'adjacent stock backing address is eight bytes later')
# Stock writer and reader both call the same mutex through actual firmware instructions.
e.write(inp, struct.pack('<II', 42, 1234)); e.call(0x2c0cb860, 0x219, inp, 8)
check(e.read(DATA, 8) == struct.pack('<II', 42, 1234), 'stock setter publishes record under model mutex')
e.write(out, b'\x00' * 8); e.call(0x2c0cb8a8, 0x219, out, 8)
check(e.read(out, 8) == struct.pack('<II', 42, 1234), 'stock getter reads the same eight-byte record')
check(not st['locked'] and st['gives'] == 2 and all(x[1] == 0xffffffff for x in st['takes']), 'stock lock calls balanced and use infinite timeout')
check(read() == (1, 1234), 'candidate reads count field under model mutex with zero timeout')
check(st['takes'][-1] == (MUTEX, 0) and not st['locked'], 'candidate uses zero-timeout acquire and releases')
st['busy'] = True; before = st['gives']; check(read() == (0, 0xdeadbeef) and st['gives'] == before, 'modelled busy mutex skips without reading/releasing'); st['busy'] = False
e.w32(TOPIC, 0); before = len(st['takes']); check(read() == (0, 0xdeadbeef) and len(st['takes']) == before, 'missing topic backing skips before lock')
e.w32(TOPIC, DATA); e.w32(TOPIC+8, 0); check(read() == (0, 0xdeadbeef), 'missing mutex skips before lock')
e.w32(TOPIC+8, 0x20000001); check(read() == (0, 0xdeadbeef), 'unaligned mutex is rejected')
e.w32(TOPIC+8, MUTEX); st['mutate'] = True; before = st['gives']; check(read() == (0, 0xdeadbeef) and st['gives'] == before+1, 'backing pointer changed under lock is rejected and lock released'); st['mutate'] = False
e.w32(TOPIC, DATA); e.write(DATA, struct.pack('<II', 0, 0)); check(read() == (1, 0), 'a legitimate zero step count is accepted')
print('%d checks passed; RTOS behavior and PSRAM are simulated, not proof of hardware safety.' % checks)
