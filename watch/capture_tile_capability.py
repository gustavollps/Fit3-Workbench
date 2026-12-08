#!/usr/bin/env python3
"""Exercise capability hook through the real stock RFCOMM 061/062 handler.

The flash package is supplied by capture-watch; no device is accessed. Filesystem,
SPP, ROM and RTOS functions are substituted; real dispatcher and hook ARM run.
"""
import argparse, sys
from pathlib import Path
parser = argparse.ArgumentParser()
parser.add_argument("--package", type=Path, required=True)
parser.add_argument("--stock", type=Path, default=Path(".research/fit3-flasher/firmware/stock-aza3.bin"))
parser.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
args = parser.parse_args()
for part in ("src/emu", "src/firmware"):
    sys.path.insert(0, str(args.toolkit / part))
import fwx
from fw_emu import FwEmu, STACK_TOP
from unicorn.arm_const import UC_ARM_REG_R1, UC_ARM_REG_SP
private = Path("build/watch-emulator-private")
private.mkdir(parents=True, exist_ok=True)
stock_main = private / "capability-stock-main.bin"
patched_main = private / "capability-patched-main.bin"
stock_main.write_bytes(fwx.components(args.stock)[fwx.MAIN])
patched_main.write_bytes(fwx.components(args.package)[fwx.MAIN])
B = 0x2c080000
FS_FREE, FS_TOTAL, HAS_USER = 0x2c29b792, 0x2c29b858, 0x2010c9fc
OPEN, READ, WRITE, CLOSE, SIZE = 0x2c142cdc, 0x2c142dcc, 0x2c142ee0, 0x2c142c24, 0x2c143144
checks = []
def check(ok, what): checks.append(bool(ok)); print(("ok   " if ok else "FAIL ") + what, flush=True)

def make(image, files, fake=None, has_user=1, fail_write=False, real_fs=False):
    e = FwEmu(image)
    img = e.img
    init = img[0x2c3a03a4 - B: 0x2c3a03a4 - B + (0x200fe2dc - 0x200e7688)]       # the reset entry's .data copy
    e.write(0x200e7688, init)
    e.uc.mem_map(0x3ce00000, 0x100000); e._pages.add(0x3ce00000)
    e.w32(0x20107c60 + 0x18, 0x1180); e.w32(0x20107c60 + 0x1c, 0x1184)      # block size / packet size, set by the stock SPP-open code at 0x2c0c2816
    e.write(HAS_USER, bytes([has_user]))
    st = dict(files=files, fd={}, nxt=100, log=[], sent=[], fs=[], minsp=[STACK_TOP], writes=[])
    def mon(em):                                    # stack watermark, sampled at every hooked fs call
        st['minsp'][0] = min(st['minsp'][0], em.reg(UC_ARM_REG_SP))
    for a in (0x2c2974f8, 0x2c14ae34, 0x2c14aee4, 0x2c14e4bc, 0x2c14e4b0, 0x2c2be068, 0x2c1430a4): e.stub(a, 0)
    e.hook(0x2c2bd8f8, lambda em: (em.write(em.arg(0), bytes([em.arg(1) & 0xff]) * em.arg(2)), em.arg(0))[1])   # memset
    e.hook(0x2c2be678, lambda em: (em.write(em.arg(0), em.read(em.arg(1), em.arg(2))), em.arg(0))[1])          # memcpy
    def send(em): st['sent'].append(em.read(em.arg(0), em.arg(1))); return 0
    e.hook(0x2c0c2838, send)
    def op(em):
        mon(em); path, flags = em.cstr(em.arg(0)), em.arg(1)
        st['log'].append(('open', path, hex(flags)))
        if flags == 0:
            if path not in st['files']: return 0xfffffff7
            fd = st['nxt']; st['nxt'] += 1; st['fd'][fd] = [path, 0, None]; return fd
        if flags == 0x242:
            if fail_write: return 0xfffffff7
            fd = st['nxt']; st['nxt'] += 1; st['fd'][fd] = [path, 0, bytearray()]; return fd
        raise AssertionError(flags)
    def rd(em):
        mon(em); ent = st['fd'][em.arg(0)]; data = st['files'][ent[0]]; n = em.arg(2)
        chunk = data[ent[1]:ent[1] + n]; em.write(em.arg(1), chunk); ent[1] += len(chunk); return len(chunk)
    def wr(em):
        mon(em); ent = st['fd'][em.arg(0)]; ent[2].extend(em.read(em.arg(1), em.arg(2))); return em.arg(2)
    def cl(em):
        mon(em); ent = st['fd'].pop(em.arg(0), None)
        if ent and ent[2] is not None: st['files'][ent[0]] = bytes(ent[2]); st['writes'].append((ent[0], bytes(ent[2])))
        return 0
    def sz(em):
        mon(em); ent = st['fd'][em.arg(0)]; v = len(st['files'][ent[0]]); em.uc.reg_write(UC_ARM_REG_R1, 0); return v
    for a, f in ((OPEN, op), (READ, rd), (WRITE, wr), (CLOSE, cl), (SIZE, sz)): e.hook(a, f)
    if not real_fs and fake is not None:
        def ans(idx):
            def f(em):
                mon(em); p = em.cstr(em.arg(0)); st['fs'].append((idx, p)); v = fake[p][idx] & 0xffffffffffffffff
                em.uc.reg_write(UC_ARM_REG_R1, v >> 32); return v & 0xffffffff
            return f
        e.hook(FS_FREE, ans(0)); e.hook(FS_TOTAL, ans(1))
    return e, st

def request(e, st, path):
    st['sent'].clear(); st['log'].clear(); st['fs'].clear(); st['writes'].clear()
    pkt = b"061" + path.encode()
    p = e.alloc(0x100, 0); e.write(p, pkt)
    e.call(0x2c0c3748, p, len(pkt))
    fd = e.i32(0x20107c60)
    if st['sent']:                                   # 062 = ask for the next block
        q = e.alloc(16, 0); e.write(q, b"062"); e.call(0x2c0c3748, q, 3)
    # collect: first reply 0x40+size, then data blocks 0x40+len+data+sum
    sent = list(st['sent']); size = None; data = b""
    if sent and sent[0][0] == 0x40 and len(sent[0]) == 5: size = int.from_bytes(sent[0][1:5], 'big'); sent = sent[1:]
    return size, sent, fd


nonce = "0123456789abcdef0123456789abcdef"
path = "/user/tilecap/" + nonce
response = ("TC1 " + nonce + " 00\n").encode()
fixed = "/user/tilecap.bin"

def body(sent):
    return b"".join(s[5:] for s in sent if s and s[0] == 0x40 and len(s) >= 5)

e, st = make(str(stock_main), {fixed: b"stale"})
size, sent, fd = request(e, st, path)
check(size is None and not st["writes"], "stock firmware cannot answer virtual request or write response")

e, st = make(str(patched_main), {fixed: b"stale"})
size, sent, fd = request(e, st, path)
check(size == 40 and body(sent).startswith(response), "patched handler returns current nonce and mask")
check(st["writes"] == [(fixed, response)] and [x[1:] for x in st["log"]] == [(fixed, "0x242"), (fixed, "0x0")], "only fixed response path is created and opened")
size, sent, fd = request(e, st, "/user/tilecap/" + "f" * 32)
check(size == 40 and body(sent).startswith(("TC1 " + "f" * 32 + " 00\n").encode()), "subsequent request has fresh nonce")
e, st = make(str(patched_main), {fixed: b"stale"}, fail_write=True)
size, sent, fd = request(e, st, path)
check(size is None and not st["writes"], "failed response write does not return stale file")
e, st = make(str(patched_main), {"/user/example": b"hello"})
size, sent, fd = request(e, st, "/user/example")
check(size == 5 and body(sent).startswith(b"hello") and not st["writes"], "ordinary file reads are unchanged")
print("%d/%d checks passed" % (sum(checks), len(checks)))
sys.exit(0 if all(checks) else 1)
