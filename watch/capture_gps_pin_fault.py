#!/usr/bin/env python3
"""Fault-injection test of the GPS pin patch (watch/gps_pin/, docs/gps-pin-patch.md): hostile notice-store states and hostile face state, run through the real per-tick hook (0x2c1dc2fc ->
face update 0x2c1da72c -> the single hook, pin_update) and through the face builder 0x2c1dab24. pin_update first checks the reset-cleared arming flag (RAM word gps_pin.ARM_FLAG_ADDR must hold exactly ARM_MAGIC,
watch/armflag.h; the flag section proves that a disarmed band runs nothing but two loads, a compare and the stock pop, with a mutant check), then it is gated by uptime (stock lv_tick_get, faked here; GATE_MINUTES from gps_pin.py), then finds or creates the pin among the dot's parent's children;
the gate section proves that below the gate nothing but the clock read runs (with a mutant check). Boot-loop signature, as far as a function-level emulator can see one: EmuFault, EmuTimeout (hang), a hit on the reset entry stubs
0x2c080010/14, a read or write at 0..0xfff, the poison 0xa5a5a5a5, and (strict mode, stricter than the firmware's silent lazy page mapping) any DATA READ by the pin's own code that is not inside the
stack, flash, the notice list head, an LVGL block or one of the records the test built (a wild pointer), any write by the pin's code outside the stack, and an unbalanced notice mutex.
Every hostile case must end with the pin HIDDEN ("no pin"), except the cases that say visible. Exit status 1 on any FAIL.

    CAPTURE_SCRIPT=watch/capture_gps_pin_fault.py ./scripts/capture-watch --package build/gps-pin/out-tile-pin.bin [--ticks 300]
Not modelled: the RTOS (a held mutex is modelled by stopping the emulation at the lock call = a hang), real interrupts, the real notice store beyond the fields the patch reads.
"""
import argparse, random, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument("--package", type=Path, default=ROOT / "build/gps-pin/out-tile-pin.bin")
ap.add_argument("--toolkit", type=Path, default=Path("/opt/fit3-toolkit"))
ap.add_argument("--ticks", type=int, default=300, help="random-store ticks of the fuzz phase")
ap.add_argument("--seed", type=int, default=1)
args = ap.parse_args()
for part in ("src/emu", "src/firmware"): sys.path.insert(0, str(args.toolkit / part))
sys.path.insert(0, str(ROOT / "watch/gps_pin")); import gps_pin                   # GATE_MINUTES: the single constant of the uptime gate (pure Python, no toolchain needed here)
import fwx, fw_emu
from fw_emu import EmuTimeout, EmuFault, STACK_TOP
from screenshot import Screen
from probe_lvgl import A
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_HOOK_CODE, UcError
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_R4, UC_ARM_REG_SP

priv = ROOT / "build/watch-emulator-private"; priv.mkdir(parents=True, exist_ok=True)
FACE_PTR, STRUCT, HEAD = 0x20116298, 0x20116534, 0x20109d80
PIN_CODE = (0x2c3aee00, 0x2c3aee00 + 0x1000)         # the whole pin blob (code, then descriptor and pixels, which are never executed); attribution is by program counter
GATE_MS = gps_pin.GATE_MINUTES * 60 * 1000             # lv_tick_get is in milliseconds (stock: counter * 1000 >> 14)
TICK_GET = 0x2c288ef4
ARM_FLAG_ADDR, ARM_MAGIC = gps_pin.ARM_FLAG_ADDR, gps_pin.ARM_MAGIC   # the emulator runs no reset copy, so the word starts 0 (the flash value = disarmed); armed below for every case that needs the pin
PK = "dev.fit3.home"
HOME = (PK, "Fit 3 Link", "")
GPS = (PK, "GPS transmitting", "GPS transmitting")
NODE = 0x568                                          # the list node of a record lives inside it at +0x568 (next +8, record +0x10), as in the stock layout the patch reads
results = []

main = priv / "main-fault.bin"; MAINIMG = fwx.components(args.package)[fwx.MAIN]; main.write_bytes(MAINIMG)
def bl_target(at):                                     # decode the Thumb-2 BL at flash address `at`
    h1, h2 = struct.unpack_from("<HH", MAINIMG, at - 0x2c080000); sg = (h1 >> 10) & 1
    i1, i2 = ~(((h2 >> 13) & 1) ^ sg) & 1, ~(((h2 >> 11) & 1) ^ sg) & 1
    off = (sg << 24) | (i1 << 23) | (i2 << 22) | ((h1 & 0x3ff) << 12) | ((h2 & 0x7ff) << 1)
    return at + 4 + off - (1 << 25 if sg else 0)
PIN_UPDATE = bl_target(0x2c1da7b6)                    # the hook: where the patched epilogue branches (the b.w has the same offset encoding as bl)
assert PIN_UPDATE - 0x2c3aee00 < 0x1000 and bl_target(0x2c1dac96) == 0x2c1da72c, "stock bl in the face builder must be untouched (only one hook)"
assert MAINIMG[0x2c288ef4 - 0x2c080000:][:len(gps_pin.TICK_GET_BYTES)] == gps_pin.TICK_GET_BYTES, "the gate's clock is not the stock lv_tick_get"
s = Screen(str(main), "/nonexistent"); e = s.e; s.seed_txt()
LV_HEAP = (0x3c400000, 0x3cc00000)                    # every LVGL object made from here on (screens, face, dot, pin, children arrays) lives inside the band's PSRAM span [0x3c000000,0x3cf23820), which pin_update's
e.uc.mem_map(LV_HEAP[0], LV_HEAP[1] - LV_HEAP[0]); e.heap = LV_HEAP[0]; fw_emu.HEAP_END = LV_HEAP[1]   # CHKPTR accepts; the emulator's own bump heap (0x20400000..0x207c0000) is outside the band's RAM and is rejected
e.w32(ARM_FLAG_ADDR, ARM_MAGIC)                       # armed: every case below except the flag section expects the pin to work
st = dict(L=0, U=0, held=None, blocked=None, wild=[], unm=[], resets=0, tick=1000, ranges=[], writes=[], in_pin=False, clock=GATE_MS + 60000, clock_calls=0)
def fake_clock(em): st["clock_calls"] += 1; return st["clock"]       # the uptime gate's clock (stock lv_tick_get): controllable; open (past the gate) unless a case says otherwise
e.hook(TICK_GET, fake_clock)
inpin = lambda pc: PIN_CODE[0] <= (pc & ~1) < PIN_CODE[1]
def lock(em):
    st["L"] += 1
    if st["held"] == "any" or (st["held"] == "pin" and inpin(em.reg(fw_emu.UC_ARM_REG_LR))):
        st["blocked"] = "pin" if inpin(em.reg(fw_emu.UC_ARM_REG_LR)) else "stock"; em.uc.emu_stop()
    return 0
def unlock(em): st["U"] += 1; return 0
e.hook(0x2c0eb2c8, lock); e.hook(0x2c0eb2b4, unlock)
def stock_unread(em):                                  # stands for the stock 0x2c0eb808 (lock, unread flag, unlock) that the real face update runs first, every update
    lock(em); 
    if st["blocked"]: return 0
    unlock(em); return 0
e.hook(0x2c0eb808, stock_unread); e.hook(0x2c0e5fec, lambda em: 1); e.hook(0x2c15eac4, lambda em: 0); e.hook(0x2c2974f8, lambda em: 0)
e.hook(0x2c0ea3c8, lambda em: (e.write(em.arg(1), bytes(em.arg(2))), 0)[1])
for a in (0x2c0eaca4, 0x2c0e7538, 0x2c0e3088, 0x2c0e65ac, 0x2c0e7ca8, 0x2c0e5f50, 0x2c0e6f0c, 0x2c1b29e6, 0x2c0e43ec, 0x2c0eaeec, 0x2c0eaf24, 0x2c0eae90): e.stub(a, 0)
e.stub(0x2c1da520, 0)

orig_unm = fw_emu.FwEmu._unmapped                      # strict: log every lazily mapped page; those at 0..0xfff, the poison pattern or touched by the pin's own code are violations
def unm(self, uc, access, addr, size, value, ud):
    pc = uc.reg_read(UC_ARM_REG_PC)
    if addr < 0x1000 or addr >= 0xa5a5a000 and addr < 0xa5a6a000 or inpin(pc): st["unm"].append((access, addr, pc))
    return orig_unm(self, uc, access, addr, size, value, ud)
fw_emu.FwEmu._unmapped = unm
e.uc.hook_del  # (documentation: hooks below stay installed; they only record while st["in_pin"] windows are open)
def ok_read(a):
    if STACK_TOP - 0x10000 <= a <= STACK_TOP + 0x100 or 0x2c000000 <= a < 0x2d000000 or 0x0c000000 <= a < 0x0d000000: return True
    if HEAD <= a < HEAD + 0x20 or FACE_PTR <= a < FACE_PTR + 4 or STRUCT <= a < STRUCT + 0x100 or ARM_FLAG_ADDR <= a < ARM_FLAG_ADDR + 4: return True   # + the arming word (one aligned word)
    for lo, hi in st["ranges"]:
        if lo <= a < hi: return True
    return False
def on_read(uc, access, addr, size, value, ud):
    pc = uc.reg_read(UC_ARM_REG_PC)
    if inpin(pc) and not ok_read(addr):
        refresh_lv_ranges()                                  # blocks LVGL allocated since the last refresh (the pin code runs inside the builder, right after the dot's children array was reallocated)
        if not ok_read(addr): st["wild"].append((addr, pc))
def on_write(uc, access, addr, size, value, ud):
    pc = uc.reg_read(UC_ARM_REG_PC)
    if inpin(pc) and not (STACK_TOP - 0x10000 <= addr <= STACK_TOP): st["writes"].append((addr, pc))

PS_LO, PS_END = 0x3c000000, 0x3cf23820                # real RAM: PSRAM [0x3c000000,0x3cf23820) holds the heap (notice nodes/records), SRAM [0x20000000,0x20140000) the list head
mem = {"top": 0x3cd30000}                              # records and nodes are built in PSRAM like on the band (nodes seen at 0x3cd30bf8)
e.uc.mem_map(0x3cd30000, 0x1f4000)                                                            # PSRAM arena [0x3cd30000, 0x3cf24000): the emulator maps RAM only at 0x20000000
def alloc(n, track=True):
    a = mem["top"]; mem["top"] += (n + 15) & ~15; e.write(a, bytes(n))
    if track: st["ranges"].append((a, a + n))
    return a
def mkrec(pkg, title, text, typ=0x23, size=0x5a8):
    r = alloc(size); e.write(r, bytes([typ, 1])); e.write(r + 0x524, pkg.encode() + b"\0"); e.write(r + 0x1b8, title.encode() + b"\0"); e.write(r + 0x25a, text.encode() + b"\0"); return r
def groups(spec):
    """spec: list of (head fields, [member fields]); returns the head records. List as the firmware has it: head count +4, first node +0x14, node next +8, record +0x10 (node inside the record at +0x568)."""
    heads = []
    for hf, members in spec:
        h = mkrec(*hf); ms = [mkrec(*m) for m in members]
        e.w32(h + 0x588, len(ms)); e.w32(h + 0x598, ms[0] + NODE if ms else 0)
        for i, m in enumerate(ms): e.w32(m + NODE + 8, ms[(i + 1) % len(ms)] + NODE); e.w32(m + NODE + 0x10, m)
        heads.append(h)
    e.w32(HEAD + 4, len(heads)); e.w32(HEAD + 0x14, heads and heads[0] + NODE or 0)
    for i, h in enumerate(heads): e.w32(h + NODE + 8, heads[(i + 1) % len(heads)] + NODE); e.w32(h + NODE + 0x10, h)
    return heads

scr = e.call(A["obj_create"], 0); e.w32(0x20116530, scr); e.w32(STRUCT + 0x2c, 2)
e.call(0x2c1dab24, scr, STRUCT, 0)
face = e.u32(FACE_PTR); dot = e.u32(face + 0x24)
kids = [e.u32(e.u32(e.u32(scr + 8)) + 4 * i) for i in range(e.u32(e.u32(scr + 8) + 4))]
pin = kids[kids.index(dot) + 1]
e.hook(0x2c080010, lambda em: st.__setitem__("resets", st["resets"] + 1)); e.hook(0x2c080014, lambda em: st.__setitem__("resets", st["resets"] + 1))
e.uc.hook_add(UC_HOOK_MEM_READ, on_read); e.uc.hook_add(UC_HOOK_MEM_WRITE, on_write)
e.hook(0x2c2bd468, lambda em: st["tick"])
for a in (0x2c1028e8, 0x2c102ea8, 0x2c102ab4, 0x2c102e50, 0x2c102c68, 0x2c103048, 0x2c102618): e.stub(a, 0)
for a, n in e.allocs: st["ranges"].append((a, a + n))
st["lvr"] = len(e.allocs)
hid = lambda: e.u32(pin + 0x24) & 1
def refresh_lv_ranges():
    for a, n in e.allocs[st["lvr"]:]: st["ranges"].append((a, a + n))
    st["lvr"] = len(e.allocs)

def case(name, setup, visible=False, ticks=1, after=None):
    """setup() builds the store; the case passes when nothing faults/hangs/wild-reads, the mutex is balanced and the pin is hidden (or visible when visible=True)."""
    st.update(L=0, U=0, blocked=None, wild=[], unm=[], resets=0, writes=[]); e.w32(pin + 0x24, e.u32(pin + 0x24) | 1)
    why = []
    try:
        setup(); refresh_lv_ranges()
        for _ in range(ticks):
            st["tick"] += 1000; e.call(0x2c1dc2fc)
            if st["blocked"]: break
    except EmuTimeout as ex: why.append("HANG (EmuTimeout)" + (" blocked on the mutex (%s lock)" % st["blocked"] if st["blocked"] else ""))
    except EmuFault as ex: why.append("FAULT (%s)" % ex)
    except Exception as ex: why.append("%s: %s" % (type(ex).__name__, ex))
    if st["wild"]: why.append("wild read %#x by pin code at %#x (x%d)" % (st["wild"][0][0], st["wild"][0][1] & ~1, len(st["wild"])))
    if st["unm"]: why.append("unmapped access %#x at pc %#x (x%d)" % (st["unm"][0][1], st["unm"][0][2] & ~1, len(st["unm"])))
    if st["writes"]: why.append("write outside the stack %#x by pin code" % st["writes"][0][0])
    if st["resets"]: why.append("reset stub hit")
    if st["L"] != st["U"] and not st["blocked"]: why.append("mutex unbalanced %d/%d" % (st["L"], st["U"]))
    if not why and (hid() == 0) != visible: why.append("pin %s, wanted %s" % ("visible" if not hid() else "hidden", "visible" if visible else "hidden"))
    if after and not why: why += after()
    results.append(not why); print("%s  %-62s %s" % ("ok  " if not why else "FAIL", name, "; ".join(why)))
    groups([])

JUNK = lambda t: (b"\x5a\xa5\xff\x00" * 0x180)
def junk_rec(typ, with_pkg=False):
    r = alloc(0x5a8); e.write(r, bytes(random.Random(typ).randrange(256) for _ in range(0x5a8)))
    e.write(r, bytes([typ, 1]))
    if with_pkg: e.write(r + 0x524, PK.encode() + b"\0"); e.write(r + 0x1b8, b"GPS transmitting\0")
    return r
def raw_store(recs, members=None):
    """store of ready-made records: one group per record"""
    for i, r in enumerate(recs):
        e.w32(r + NODE + 8, recs[(i + 1) % len(recs)] + NODE); e.w32(r + NODE + 0x10, r)
    e.w32(HEAD + 4, len(recs)); e.w32(HEAD + 0x14, recs[0] + NODE)

# --- valid stores that must keep working
case("baseline: GPS record present (visible)", lambda: groups([(HOME, [HOME]), (GPS, [GPS])]), visible=True)
case("empty store (count 0, first node 0)", lambda: groups([]))
case("count 3 but first node NULL", lambda: (groups([(HOME, [HOME])]), e.w32(HEAD + 4, 3), e.w32(HEAD + 0x14, 0)))
# --- junk record types seen on the real band
def junk_store(types, tail_gps=False):
    recs = [junk_rec(t) for t in types]
    if tail_gps: recs.append(mkrec(*GPS))
    raw_store(recs)
case("junk types t26 + t1b only (random bytes)", lambda: junk_store([0x26, 0x1b]))
case("junk t26/t1b then a real GPS record (visible)", lambda: junk_store([0x26, 0x1b], True), visible=True)
case("t26 / t1b records with the GPS package+title (wrong type: hidden)", lambda: raw_store([junk_rec(0x26, True), junk_rec(0x1b, True)]))
case("every type byte 0..255 with GPS package+title (only 0x23 may show)", lambda: raw_store([junk_rec(t, True) for t in range(256) if t != 0x23][:64]))
# --- huge counts
def ring(count_group=None, count_member=None):
    hs = groups([(HOME, [HOME, HOME, HOME])] * 3)
    if count_group is not None: e.w32(HEAD + 4, count_group)
    if count_member is not None:
        for h in hs: e.w32(h + 0x588, count_member)
case("group count 0xffffffff on a 3-group ring (cycle)", lambda: ring(count_group=0xffffffff))
case("group count 0x7fffffff on a 3-group ring", lambda: ring(count_group=0x7fffffff))
case("group count 65 (one over the cap), GPS only in the 65th", lambda: groups([(HOME, [])] * 64 + [(GPS, [])]))
case("member count 0xffffffff on a member ring (cycle)", lambda: ring(count_member=0xffffffff))
case("member count 0x80000000 + member node NULL", lambda: (ring(count_member=0x80000000), [e.w32(h + 0x598, 0) for h in [e.u32(HEAD + 0x14) - NODE]]))
def selfloop():
    h = groups([(HOME, [HOME])])[0]; e.w32(HEAD + 4, 0x7fffffff); e.w32(h + NODE + 8, h + NODE)
case("self-looping group node + huge count", selfloop)
def memloop():
    h = groups([(HOME, [HOME])])[0]; m = e.u32(h + 0x598); e.w32(h + 0x588, 0x7fffffff); e.w32(m + 8, m)
case("self-looping member node + huge count", memloop)
# --- broken links and pointers
def chain_null():
    hs = groups([(HOME, [])] * 3); e.w32(HEAD + 4, 0x7fffffff); e.w32(hs[2] + NODE + 8, 0)
case("count huge, node chain ends with next = NULL", chain_null)
def null_rec():
    hs = groups([(HOME, [])] * 3); e.w32(hs[0] + NODE + 0x10, 0)
case("node record pointer NULL", null_rec)
for nm, v in (("0xdeadbeef", 0xdeadbeef), ("0xffffffff", 0xffffffff), ("0x00000001", 1), ("flash 0x2c100000", 0x2c100000), ("peripheral 0x40000000", 0x40000000), ("above the RAM window 0x2f000000", 0x2f000000), ("poison 0xa5a5a5a5", 0xa5a5a5a5),
                  ("SRAM end 0x20140000", 0x20140000), ("old window 0x20800000", 0x20800000), ("hole 0x2bfffffc", 0x2bfffffc), ("hole 0x3bfffffc", 0x3bfffffc), ("PSRAM span end 0x3cf23820", 0x3cf23820),
                  ("PSRAM past the span 0x3cffb840", 0x3cffb840), ("0x3d000000", 0x3d000000), ("uncached alias 0x38d30bf8", 0x38d30bf8), ("PSRAM unaligned 0x3cd30bfa", 0x3cd30bfa), ("below SRAM 0x1ffffffc", 0x1ffffffc)):
    def rp(v=v): hs = groups([(HOME, [])] * 3); e.w32(hs[1] + NODE + 0x10, v)
    case("group record pointer = %s" % nm, rp)
    def np_(v=v): hs = groups([(HOME, [])] * 3); e.w32(hs[0] + NODE + 8, v)
    case("group next-node pointer = %s" % nm, np_)
    def hp(v=v): groups([(HOME, [])]); e.w32(HEAD + 0x14, v)
    case("list head first-node pointer = %s" % nm, hp)
    def mp(v=v): h = groups([(HOME, [HOME, HOME])])[0]; m = e.u32(h + 0x598); e.w32(m + 0x10, v)
    case("member record pointer = %s" % nm, mp)
    def mn(v=v): h = groups([(HOME, [HOME, HOME])])[0]; e.w32(h + 0x598, v)
    case("member first-node pointer = %s" % nm, mn)
def unal():
    hs = groups([(GPS, [])]); e.w32(hs[0] + NODE + 0x10, hs[0] + 1)
case("record pointer unaligned (rec+1 of a GPS record)", unal)
def unal2():
    hs = groups([(HOME, [])]); e.w32(HEAD + 0x14, hs[0] + NODE + 2)
case("first node pointer unaligned", unal2)
# --- strings
def unterm():
    r = alloc(0x600); e.write(r, bytes([0x23, 1])); e.write(r + 0x1b8, b"A" * (0x600 - 0x1b8)); raw_store([r])
case("record 0x600 bytes, no NUL anywhere (title/text/package full of 'A')", unterm)
def unterm_gps():
    r = alloc(0x600); e.write(r, bytes([0x23, 1])); e.write(r + 0x1b8, b"GPS " * ((0x600 - 0x1b8) // 4)); e.write(r + 0x524, PK.encode() * 30); raw_store([r])
case("record 0x600 bytes, package + title 'GPS ' repeated, unterminated (visible)", unterm_gps, visible=True)
def maxlen():
    r = alloc(0x600); e.write(r, b"\xff" * 0x600); raw_store([r])
case("record 0x600 bytes all 0xff", maxlen)
def toprec():
    r = PS_END - 0x600; e.write(r, bytes(0x600)); st["ranges"].append((r, r + 0x600)); e.write(r, bytes([0x23, 1])); e.write(r + 0x524, PK.encode() + b"\0"); e.write(r + 0x1b8, b"GPS x\0"); raw_store([r])
case("record in the last 0x600 bytes of the PSRAM span (visible)", toprec, visible=True)
def sramrec():
    r = 0x20140000 - 0x600; e.write(r, bytes(0x600)); st["ranges"].append((r, r + 0x600)); e.write(r, bytes([0x23, 1])); e.write(r + 0x524, PK.encode() + b"\0"); e.write(r + 0x1b8, b"GPS x\0"); raw_store([r])
case("record in the last 0x600 bytes of SRAM (visible)", sramrec, visible=True)
def pastend():
    r = PS_END - 0x600; e.write(r, bytes([0x23, 1])); e.write(r + 0x524, PK.encode() + b"\0"); e.write(r + 0x1b8, b"GPS x\0"); st["ranges"].append((r, r + 0x600)); raw_store([r]); e.w32(r + NODE + 0x10, PS_END)
case("record pointer = first byte past the PSRAM span", pastend)
def srampast():
    h = groups([(GPS, [])]); e.w32(HEAD + 0x14, 0x20140000)
case("first node pointer = first byte past SRAM", srampast)
# --- mutex
# a held mutex: the stock stub (which stands for the stock lock at the top of every face update) blocks first
def held_stock():
    st.update(L=0, U=0, blocked=None); st["held"] = "any"; groups([(GPS, [GPS])]); st["tick"] += 1000
    try: e.call(0x2c1dc2fc)
    except EmuTimeout: pass
    st["held"] = None; groups([])
    ok = st["blocked"] == "stock"; results.append(ok); print("%s  %-62s blocked at: %s" % ("ok  " if ok else "FAIL", "held mutex: the first (stock) lock blocks, the pin never reaches its own", st["blocked"]))
held_stock()
def held_pin():
    st.update(L=0, U=0, blocked=None); st["held"] = "pin"; groups([(GPS, [GPS])]); st["tick"] += 1000
    try: e.call(0x2c1dc2fc)
    except EmuTimeout: pass
    st["held"] = None; groups([])
    ok = st["blocked"] == "pin"; print("INFO  mutex taken by another task only between the stock lock and the pin's lock: pin_update blocks (%s); same exposure as the stock lock, now twice per update" % ("modelled" if ok else "not modelled"))
held_pin()
# --- the single hook with hostile face state (tick context: the update is called from anywhere but the builder, so nothing may be created)
FU = 0x2c1da72c
BUILDER_RET = 0x2c1dac9a
TRAMP = 0x20000180                                      # stands for the face update's frame + hook: `stmdb sp!,{r4-r8,lr}` then a jump to pin_update (RAM is out of b.w range of flash, so ldr.w pc,[pc]); the stock body
e.write(TRAMP, struct.pack("<HHHHI", 0xe92d, 0x41f0, 0xf8df, 0xf000, PIN_UPDATE | 1))   # in between is NOT run, so hostile face state cannot hit stock code that has no guards of its own; lr = the return address the caller chose
def call_fu(force, builder):
    """run the pin's hook with the face update's stack frame; builder=True makes the return address the face builder's (0x2c1dac9a), which is what pin_update looks at; the run is stopped on arrival there"""
    fw_emu.RET_ADDR = BUILDER_RET if builder else 0x20000100
    h = e.uc.hook_add(UC_HOOK_CODE, lambda uc, a, sz, ud: uc.emu_stop(), begin=BUILDER_RET, end=BUILDER_RET) if builder else None
    try: return e.call(TRAMP, force)
    finally:
        fw_emu.RET_ADDR = 0x20000100
        if h is not None: e.uc.hook_del(h)
def nkids(o): return e.u32(e.u32(o + 8) + 4) if e.u32(o + 8) else 0
def kids_of(o): return [e.u32(e.u32(e.u32(o + 8)) + 4 * i) for i in range(nkids(o))]
def is_pin(o): return e.u32(o) == 0x2c388b94 and e.u32(o + 0x58) == pin_pixels
pin_pixels = e.u32(pin + 0x58)
assert pin_pixels, "no pin in the face built at the top of the test: the patch did not create it"
def hostile(name, setup, restore, builder, want_new_obj=False, scr_for_dot=None):
    st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[]); saved = (e.u32(FACE_PTR), e.u32(face + 0x24), e.read(face + 0x2c, 4)); n0 = len(e.allocs); why = []
    try: setup(); st["tick"] += 1000; call_fu(1, builder)
    except (EmuTimeout, EmuFault) as ex: why.append("%s: %s" % (type(ex).__name__, ex))
    finally: e.w32(FACE_PTR, saved[0]); e.w32(face + 0x24, saved[1]); e.write(face + 0x2c, saved[2]); restore()
    if st["wild"]: why.append("wild read %#x" % st["wild"][0][0])
    if st["unm"]: why.append("unmapped access %#x" % st["unm"][0][1])
    if st["writes"]: why.append("write outside the stack %#x" % st["writes"][0][0])
    if not want_new_obj and len(e.allocs) != n0: why.append("created an LVGL object although nothing may be created")
    results.append(not why); print("%s  %-62s %s" % ("ok  " if not why else "FAIL", name, "; ".join(why)))
noop = lambda: None
orphan = alloc(0x80, track=False); st["ranges"].append((orphan, orphan + 0x80))
for ctx, builder in (("tick", False), ("builder", True)):
    hostile("%s: FACE_PTR = NULL" % ctx, lambda: e.w32(FACE_PTR, 0), noop, builder)
    hostile("%s: FACE_PTR = 0xdeadbeef" % ctx, lambda: e.w32(FACE_PTR, 0xdeadbeef), noop, builder)
    hostile("%s: FACE_PTR = flash address" % ctx, lambda: e.w32(FACE_PTR, 0x2c100000), noop, builder)
    hostile("%s: dot pointer NULL" % ctx, lambda: e.w32(face + 0x24, 0), noop, builder)
    hostile("%s: dot pointer garbage 0x12345679" % ctx, lambda: e.w32(face + 0x24, 0x12345679), noop, builder)
    hostile("%s: dot without parent (lv_obj_get_parent = NULL)" % ctx, lambda: e.w32(face + 0x24, orphan), noop, builder)
    hostile("%s: dot is a non-pin first child (identity check)" % ctx, lambda: e.w32(face + 0x24, kids[0]), noop, builder)
    hostile("%s: AOD-capable face, mode 6" % ctx, lambda: (e.write(face + 0x2e, b"\x01"), e.write(face + 0x2c, struct.pack("<h", 6))), lambda: e.write(face + 0x2e, b"\x00"), builder)
# --- creation on a fresh screen that holds only a dot, or more: the pin is found by scanning the dot's parent's children and created (appended, hidden) when missing, in ANY context (the uptime gate is open here)
def fresh_dot(extra_sibling=0):
    sc = e.call(A["obj_create"], 0); d = e.call(0x2c2905ac, sc)
    for _ in range(extra_sibling): e.call(0x2c2905ac, sc)
    refresh_lv_ranges(); return sc, d
extra_screens = []
def new_screen(): x = e.call(A["obj_create"], 0); extra_screens.append(x); return x
def lazy(name, builder, expect_new, setup=noop, restore=noop, extra_sibling=0, calls=1, gps=False, check=None, watch=()):
    sc, d = fresh_dot(extra_sibling); st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[]); saved = (e.u32(FACE_PTR), e.u32(face + 0x24), e.read(face + 0x2c, 4)); why = []
    n0 = nkids(sc); groups([(GPS, [GPS])] if gps else [])
    spec = e.u32(sc + 8); arr = e.u32(spec); saved_mem = [(a, e.read(a, n)) for a, n in ((sc, 0x40), (d, 0x80), (spec, 8), (arr, 4 * (n0 + 4)))]      # restored after the case: a corrupted screen stays in the display's screen list and breaks later lv_obj_create(NULL)
    extra_screens.clear(); wr = []; pages = sorted({pg for lo, hi in watch for pg in range(lo & ~0xfff, hi, 0x1000)}); saved_pg = {}
    try:
        e.w32(face + 0x24, d); setup(sc, d) if setup.__code__.co_argcount else setup()
        na0 = len(e.allocs)
        for pg in pages:                                                  # watched pages are UNMAPPED during the calls, as on the band: any access (read or write, by any code) traps into the
            try: saved_pg[pg] = (bytes(e.uc.mem_read(pg, 0x1000)), pg in e._pages); e.uc.mem_unmap(pg, 0x1000)   # emulator's lazy mapper, which logs it in e.mmio_log (memory hooks are not relied on here)
            except UcError: saved_pg[pg] = None
        m0 = len(e.mmio_log)
        try:
            for _ in range(calls): st["tick"] += 1000; call_fu(1, builder); refresh_lv_ranges()
        finally:
            wr += [(pg, pc) for pg, _, pc in e.mmio_log[m0:] if pg in saved_pg]
            for pg, sv in saved_pg.items():                               # back to the state before the case
                try: e.uc.mem_unmap(pg, 0x1000)
                except UcError: pass
                e._pages.discard(pg)
                if sv is not None:
                    e.uc.mem_map(pg, 0x1000); e.uc.mem_write(pg, sv[0])
                    if sv[1]: e._pages.add(pg)
    except (EmuTimeout, EmuFault) as ex: why.append("%s: %s" % (type(ex).__name__, ex))
    finally: e.w32(FACE_PTR, saved[0]); e.w32(face + 0x24, saved[1]); e.write(face + 0x2c, saved[2]); restore(); groups([])
    try: ks = kids_of(sc) if expect_new else []
    except Exception: ks = []
    npins = sum(is_pin(k) for k in ks)
    if not expect_new and len(e.allocs) != na0: why.append("created an LVGL object although nothing may be created")
    if st["wild"]: why.append("wild read %#x" % st["wild"][0][0])
    if st["unm"]: why.append("unmapped access %#x" % st["unm"][0][1])
    if st["writes"]: why.append("write outside the stack %#x" % st["writes"][0][0])
    if st["L"] != st["U"]: why.append("mutex unbalanced")
    if wr: why.append("dereferenced the rejected pointer: page %#x touched at pc %#x (x%d)" % (wr[0][0], wr[0][1] & ~1, len(wr)))
    if expect_new and npins != 1: why.append("%d pins, wanted 1" % npins)
    if expect_new and npins and not is_pin(ks[-1]): why.append("pin is not the last (topmost) child")
    if expect_new and ks and len(ks) != n0 + 1: why.append("%d children, wanted %d" % (len(ks), n0 + 1))
    if check and not why: why += check(sc, d, ks)
    for a, b in saved_mem: e.write(a, b)
    for x in [sc] + extra_screens:                                        # free the test screens (the firmware's LVGL pool is small and the emulator never reclaims it)
        try: e.call(A["obj_del"], x)
        except Exception: pass
    results.append(not why); print("%s  %-62s %s" % ("ok  " if not why else "FAIL", name, "; ".join(why)))
hid_ = lambda ks: e.u32(ks[-1] + 0x24) & 1
lazy("tick context, dot is the last child: one pin, hidden (no GPS)", False, True, check=lambda sc, d, ks: [] if hid_(ks) else ["pin visible without GPS"])
lazy("tick context, 5 calls, GPS present: one pin, visible", False, True, calls=5, gps=True, check=lambda sc, d, ks: [] if not hid_(ks) else ["pin hidden with GPS"])
lazy("builder context, dot is the last child: one pin, hidden (no GPS)", True, True, check=lambda sc, d, ks: [] if hid_(ks) else ["pin visible without GPS"])
lazy("builder context, GPS present: one pin, visible", True, True, gps=True, check=lambda sc, d, ks: [] if not hid_(ks) else ["pin hidden with GPS"])
lazy("builder context twice (no clean): still one pin, no duplicate", True, True, calls=2)
def then_ticks(sc, d, ks):
    for _ in range(10): st["tick"] += 1000; call_fu(1, False)
    return [] if sum(is_pin(k) for k in kids_of(sc)) == 1 else ["duplicate after ticks"]
lazy("creation, then 10 more calls: still one pin", True, True, check=then_ticks)
lazy("dot has 3 non-pin next siblings: one pin appended as the last child", False, True, extra_sibling=3, gps=True, check=lambda sc, d, ks: [] if not hid_(ks) and ks.index(d) == 0 else ["order/visibility"])
def pin_not_last(sc, d, ks):
    e.call(0x2c2905ac, sc); refresh_lv_ranges()                       # another object after the pin; the next call must find the pin in the middle
    for _ in range(3): st["tick"] += 1000; call_fu(1, False)
    k2 = kids_of(sc); return [] if sum(is_pin(k) for k in k2) == 1 and len(k2) == len(ks) + 1 else ["pin in the middle was not found (%d pins, %d children)" % (sum(is_pin(k) for k in k2), len(k2))]
lazy("pin exists in the middle of the children: found, no second pin", False, True, check=pin_not_last)
lazy("62 siblings + dot (= 63 children): one pin (64 children now)", False, True, extra_sibling=62)
lazy("63 siblings + dot (= 64 = MAX_CHILDREN children): no room, no pin, no fault", False, False, extra_sibling=63)
lazy("64 siblings + dot (65 children, over the cap): scan refused, no pin", False, False, extra_sibling=64)
lazy("builder context, AOD-capable face, mode 6 (builder stops after the dot): nothing", True, False, setup=lambda: (e.write(face + 0x2e, b"\x01"), e.write(face + 0x2c, struct.pack("<h", 6))), restore=lambda: e.write(face + 0x2e, b"\x00"))
lazy("tick context, AOD-capable face, mode 6: nothing", False, False, setup=lambda: (e.write(face + 0x2e, b"\x01"), e.write(face + 0x2c, struct.pack("<h", 6))), restore=lambda: e.write(face + 0x2e, b"\x00"))
lazy("builder context, AOD-capable face, mode 2: one pin", True, True, setup=lambda: (e.write(face + 0x2e, b"\x01"), e.write(face + 0x2c, struct.pack("<h", 2))), restore=lambda: e.write(face + 0x2e, b"\x00"))
lazy("lv_img_create returns NULL: no pin, no fault", True, False, setup=lambda: e.hook(0x2c2905ac, lambda em: 0), restore=lambda: e.hooks.pop(0x2c2905ac, None))
lazy("FACE_PTR NULL: nothing", True, False, setup=lambda: e.w32(FACE_PTR, 0))
lazy("dot pointer unaligned (stale): nothing", True, False, setup=lambda: e.w32(face + 0x24, 0x3cd30003))
lazy("stale dot: its parent pointer names a screen that does not list it", False, False, setup=lambda sc, d: e.w32(d + 4, new_screen()))
lazy("dot's class pointer is not flash (freed/reused block)", False, False, setup=lambda sc, d: e.w32(d, 0x20001000))
lazy("dot's class pointer is NULL", False, False, setup=lambda sc, d: e.w32(d, 0))
lazy("parent's class pointer is not flash", False, False, setup=lambda sc, d: e.w32(sc, 0x20001000))
lazy("parent spec_attr = NULL", False, False, setup=lambda sc, d: e.w32(sc + 8, 0))
lazy("parent spec_attr = 0xdeadbeef", False, False, setup=lambda sc, d: e.w32(sc + 8, 0xdeadbeef))
lazy("parent spec_attr = flash address", False, False, setup=lambda sc, d: e.w32(sc + 8, 0x2c100000))
lazy("child count 0", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8) + 4, 0))
lazy("child count 0xffffffff", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8) + 4, 0xffffffff))
lazy("child count 65", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8) + 4, 65))
lazy("child count 100000 (the array is one pointer long)", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8) + 4, 100000))
lazy("children array pointer = 0xdeadbeef", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8), 0xdeadbeef))
lazy("children array pointer = unaligned", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8), e.u32(e.u32(sc + 8)) + 1))
lazy("children array pointer = flash", False, False, setup=lambda sc, d: e.w32(e.u32(sc + 8), 0x2c100000))
lazy("a sibling pointer in the array is garbage 0xdeadbeef", False, False, extra_sibling=2, setup=lambda sc, d: e.w32(e.u32(e.u32(sc + 8)) + 4, 0xdeadbeef))
lazy("a sibling pointer in the array is NULL", False, False, extra_sibling=2, setup=lambda sc, d: e.w32(e.u32(e.u32(sc + 8)) + 8, 0))
lazy("a sibling pointer in the array is unaligned", False, False, extra_sibling=2, setup=lambda sc, d: e.w32(e.u32(e.u32(sc + 8)) + 4, d + 1))
lazy("a sibling pointer in the array is flash", False, False, extra_sibling=1, setup=lambda sc, d: e.w32(e.u32(e.u32(sc + 8)) + 4, 0x2c100000))
# --- LVGL pointers in the ranges the earlier coarse test let through ([0x20140000,0x24000000) and [0x3cf23820,0x40000000)) are now rejected by CHKPTR. Not all unmapped on the band: 0x20140000..0x201fbfff
# is the block the stock firmware prints as SENS_RAMRET (0x2c099a54) and 0x3cf23820..0x3cffb840 is the PSRAM tail used as a DMA area (0x2c0b9e18); no pin is drawn for objects there; only beyond them could a read bus-fault
# BEFORE any access: in each case the page of the hostile address is unmapped for the duration of the call (also where the emulator maps RAM), so any read or write there, by the pin code or by LVGL, is
# caught by the emulator's lazy mapper and fails the case. (Checked against the previous coarse-test build: all 30 cases fail there.)
REJECT_NOW = (("SRAM end 0x20140000", 0x20140000), ("old emulator heap window 0x207bff00", 0x207bff00), ("0x23ffff00", 0x23ffff00), ("PSRAM span end 0x3cf23820", 0x3cf23820), ("0x3d000000", 0x3d000000), ("0x3fffff00", 0x3fffff00))
for nm, v in REJECT_NOW:
    lazy("dot pointer = %s: rejected, never accessed" % nm, False, False, watch=[(v, v + 0x80)], setup=lambda sc, d, v=v: e.w32(face + 0x24, v))
    lazy("parent pointer = %s: rejected, never accessed" % nm, False, False, watch=[(v, v + 0x40)], setup=lambda sc, d, v=v: e.w32(d + 4, v))
    lazy("spec_attr pointer = %s: rejected, never accessed" % nm, False, False, watch=[(v, v + 8)], setup=lambda sc, d, v=v: e.w32(sc + 8, v))
    lazy("children array pointer = %s: rejected, never accessed" % nm, False, False, extra_sibling=1, watch=[(v, v + 8)], setup=lambda sc, d, v=v: e.w32(e.u32(sc + 8), v))
    lazy("sibling pointer = %s: rejected, never accessed" % nm, False, False, extra_sibling=1, watch=[(v, v + 0x80)], setup=lambda sc, d, v=v: e.w32(e.u32(e.u32(sc + 8)) + 4, v))
# --- and the last valid words of both real regions are still accepted (same macro at every site): a dot object and a children array placed there, a pin is created
def at_end(kind, end):
    def setup(sc, d):
        if kind == "dot":
            v = end - 0x80; e.write(v, e.read(d, 0x80)); st["ranges"].append((v, end)); e.w32(face + 0x24, v); e.w32(e.u32(e.u32(sc + 8)), v)     # the copy replaces the dot in its parent's list
        else:
            v = end - 4; e.w32(v, d); st["ranges"].append((v, end)); e.w32(e.u32(sc + 8), v)                                              # one-entry children array in the last word
    return setup
for rn, end in (("SRAM", 0x20140000), ("PSRAM span", PS_END)):
    lazy("dot object in the last 0x80 bytes of %s: accepted, one pin" % rn, False, True, setup=at_end("dot", end))
    lazy("children array in the last word of %s: accepted, one pin" % rn, False, True, setup=at_end("arr", end))
# --- UPTIME GATE (the boot-loop protection): below the gate NOTHING of the pin runs. pin_update's first five instructions are `ldr r3,=lv_tick_get; blx r3; ldr r1,=GATE_MS; cmp r0,r1; blo.w <pop>`.
# Closed gate: the only executed addresses are those five + the pop; the only other code reached is lv_tick_get (the fake clock, called exactly once); no store except the trampoline's own frame push; no mutex; every
# byte of SRAM and of the PSRAM arena identical; r4-r8, sp and the return address exactly as the stock `pop.w {r4-r8,pc}` leaves them. (r0-r3/r12/lr are dead at the hook for both callers: they reload FACE_PTR and the flags.)
# ARMING FLAG first: `ldr r3,=ARM_FLAG_ADDR; ldr r3,[r3]; ldr r2,=ARM_MAGIC; cmp r3,r2; bne.w <pop>` (12 bytes), then the gate (12 bytes) at GATE_AT.
def lit(at, h): return struct.unpack("<I", e.read(((at + 4) & ~3) + (h & 0xff) * 4, 4))[0]               # literal of a 16-bit `ldr rX,[pc,#imm8*4]` at `at`
def bcond_w(at):                                                                                      # (cond, target) of a B<cond>.W (T3) at `at`
    h1, h2 = struct.unpack("<HH", e.read(at, 4)); assert (h1 & 0xf800) == 0xf000 and (h2 & 0xd000) == 0x8000, "no B<cond>.W at %#x" % at
    off = ((h1 >> 10) & 1) << 20 | ((h2 >> 11) & 1) << 19 | ((h2 >> 13) & 1) << 18 | (h1 & 0x3f) << 12 | (h2 & 0x7ff) << 1
    return (h1 >> 6) & 0xf, at + 4 + (off - (1 << 21) if off & (1 << 20) else off)
POP_AT = next(PIN_UPDATE + i for i in range(0, 0x400, 2) if e.read(PIN_UPDATE + i, 4) == bytes.fromhex("bde8f081"))
fh = struct.unpack("<4H", e.read(PIN_UPDATE, 8))
assert (fh[0] & 0xff00) == 0x4b00 and fh[1] == 0x681b and (fh[2] & 0xff00) == 0x4a00 and fh[3] == 0x4293, "flag check is not ldr r3,=.. / ldr r3,[r3] / ldr r2,=.. / cmp r3,r2: %s" % e.read(PIN_UPDATE, 12).hex()
assert lit(PIN_UPDATE, fh[0]) == ARM_FLAG_ADDR and lit(PIN_UPDATE + 4, fh[2]) == ARM_MAGIC, "flag literals %#x / %#x" % (lit(PIN_UPDATE, fh[0]), lit(PIN_UPDATE + 4, fh[2]))
assert bcond_w(PIN_UPDATE + 8) == (1, POP_AT), "flag branch is not bne.w to the stock pop.w at %#x: %s" % (POP_AT, bcond_w(PIN_UPDATE + 8))
FLAG_BR = PIN_UPDATE + 8
GATE_AT = PIN_UPDATE + 12
GATE_CODE = e.read(GATE_AT, 12); gh = struct.unpack("<6H", GATE_CODE)
assert (gh[0] & 0xf800) == 0x4800 and (gh[0] >> 8) & 7 == 3 and gh[1] == 0x4798 and (gh[2] & 0xf800) == 0x4800 and (gh[2] >> 8) & 7 == 1 and gh[3] == 0x4288, "gate prologue is not ldr r3 / blx r3 / ldr r1 / cmp r0,r1: %s" % GATE_CODE.hex()
assert bcond_w(GATE_AT + 8) == (3, POP_AT), "gate branch is not blo.w to the stock pop.w: %s" % GATE_CODE.hex()      # B<cond>.W T3, cond 3 = lo (unsigned <)
ldr_r3, ldr_r1 = lit(GATE_AT, gh[0]), lit(GATE_AT + 4, gh[2])
assert ldr_r3 == TICK_GET | 1 and ldr_r1 == GATE_MS, "gate literals: tick getter %#x (want %#x), limit %d (want %d ms = %d min)" % (ldr_r3, TICK_GET | 1, ldr_r1, GATE_MS, gps_pin.GATE_MINUTES)
FLAG_PCS = {PIN_UPDATE + o for o in (0, 2, 4, 6, 8)} | {POP_AT}                                         # all a disarmed band may execute of the pin
GATE_PCS = FLAG_PCS | {GATE_AT + o for o in (0, 2, 4, 6, 8)}                                            # all an armed band below the gate may execute
print("INFO  flag: word %#x, magic %#x, bne.w at %#x; gate: lv_tick_get %#x, limit %d ms (%d min), blo.w at %#x, stock pop.w at %#x" % (ARM_FLAG_ADDR, ARM_MAGIC, FLAG_BR, ldr_r3 & ~1, ldr_r1, gps_pin.GATE_MINUTES, GATE_AT + 8, POP_AT))
FRAME = (STACK_TOP - 24, STACK_TOP)
SENT = {UC_ARM_REG_R4 + i: 0x44444444 + 0x01010101 * i for i in range(5)}             # r4..r8
SNAP = ((0x20000000, 0x800000, "SRAM"), (0x3cd30000, 0x1f4000, "PSRAM arena"), (LV_HEAP[0], LV_HEAP[1] - LV_HEAP[0], "LVGL heap"))
def snap(): return [e.read(a, n) for a, n, _ in SNAP]
def gate_run(clock, gps=True, flag=ARM_MAGIC):
    """one pin_update through the trampoline at `clock` with the arming word = `flag`, everything observed. Returns (list of problems, whether pin_update did more than allowed:
    the flag check if disarmed, the flag check + gate if armed below the gate)"""
    armed = flag == ARM_MAGIC; e.w32(ARM_FLAG_ADDR, flag)
    groups([(GPS, [GPS])] if gps else []); refresh_lv_ranges(); st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[], clock=clock, clock_calls=0)
    pcs, allw = [], []
    h1 = e.uc.hook_add(UC_HOOK_CODE, lambda uc, a, sz, ud: pcs.append(a & ~1)); h2 = e.uc.hook_add(UC_HOOK_MEM_WRITE, lambda uc, acc, a, sz, v, ud: allw.append(a))
    before = snap(); n0 = len(e.allocs); k0 = kids_of(scr); fl0 = e.u32(pin + 0x24)
    try: fw_emu.RET_ADDR = 0x20000100; e.call(TRAMP, 1, regs=SENT); stop = None
    except (EmuTimeout, EmuFault) as ex: stop = "%s: %s" % (type(ex).__name__, ex)
    finally: e.uc.hook_del(h1); e.uc.hook_del(h2)
    after = snap(); e.w32(ARM_FLAG_ADDR, ARM_MAGIC); bad = []
    if stop: bad.append(stop)
    reg = lambda r: e.reg(r)
    if any(reg(r) != v for r, v in SENT.items()) or reg(UC_ARM_REG_SP) != STACK_TOP: bad.append("r4-r8/sp not as the stock epilogue leaves them")
    allowed = GATE_PCS if armed else FLAG_PCS
    inpin_pcs = {a for a in pcs if inpin(a)}; ran_more = not inpin_pcs <= allowed
    if clock < GATE_MS or not armed:
        outside = {a for a in pcs if not inpin(a) and not (TRAMP <= a < TRAMP + 16) and not (armed and a == TICK_GET)}
        if outside: bad.append("code outside the %s ran: %s" % ("gate" if armed else "flag check (no call allowed)", [hex(a) for a in sorted(outside)[:4]]))
        if ran_more: bad.append("pin code beyond the %s ran: %s" % ("gate" if armed else "flag check", [hex(a) for a in sorted(inpin_pcs - allowed)[:4]]))
        if st["clock_calls"] != (1 if armed else 0): bad.append("clock read %d times" % st["clock_calls"])
        if st["L"] or st["U"]: bad.append("mutex used (%d/%d)" % (st["L"], st["U"]))
        if [a for a in allw if not FRAME[0] <= a < FRAME[1]]: bad.append("store outside the trampoline's own frame at %#x" % [a for a in allw if not FRAME[0] <= a < FRAME[1]][0])
        for (base, _, nm), b, a_ in zip(SNAP, before, after):
            diff = [i for i in range(0, len(b), 4096) if b[i:i + 4096] != a_[i:i + 4096]]
            bad_pages = [i for i in diff if not (base + i <= FRAME[0] < base + i + 4096)]
            if bad_pages: bad.append("%s changed at %#x" % (nm, base + bad_pages[0]))
        if len(e.allocs) != n0 or kids_of(scr) != k0 or e.u32(pin + 0x24) != fl0: bad.append("LVGL state changed")
        if st["wild"] or st["unm"] or st["resets"]: bad.append("wild/unmapped/reset")
    groups([])
    return bad, ran_more
def gate_checks(tag, expect_clean=True):
    nbad = 0
    for clock in (0, 1, 999, 1000, 60000, 5 * 60000, GATE_MS - 60000, GATE_MS - 1001, GATE_MS - 1):
        if tag == "mutant" and clock == 0: pass
        for gps in (True, False):
            e.w32(pin + 0x24, e.u32(pin + 0x24) | 1)
            bad, ran_more = gate_run(clock, gps)
            nbad += bool(bad) or ran_more
            if expect_clean: results.append(not bad and not ran_more); print("%s  gate closed at %-9d ms (%s, GPS %s): nothing but the gate runs, state identical to the stock epilogue  %s" % ("ok  " if not bad and not ran_more else "FAIL", clock, "%d:%02d" % divmod(clock // 1000, 60), "present" if gps else "absent", "; ".join(bad) if bad else ("pin code ran past the gate" if ran_more else "")))
    return nbad
gate_checks("real")
# DISARMED (flag 0 = the boot value after any reset, erased-flash value, near misses of the magic): whatever the clock, nothing but the flag check runs (no lv_tick_get, no mutex, no LVGL, no store), state identical
FLAG_VALUES = ((0, "0 (boot)"), (0xffffffff, "ffffffff"), (ARM_MAGIC ^ 1, "magic^1"), (ARM_MAGIC ^ 0x80000000, "magic^bit31"), (int.from_bytes(ARM_MAGIC.to_bytes(4, "little"), "big"), "magic byte-swapped"))
FLAG_CLOCKS = (0, GATE_MS - 1, GATE_MS, GATE_MS + 60000, 0xffffffff)
def flag_checks(tag, expect_clean=True):
    nbad = 0
    for v, vn in FLAG_VALUES:
        for clock in FLAG_CLOCKS:
            for gps in (True, False):
                e.w32(pin + 0x24, e.u32(pin + 0x24) | 1)
                bad, ran_more = gate_run(clock, gps, flag=v)
                nbad += bool(bad) or ran_more
                if expect_clean: results.append(not bad and not ran_more); print("%s  disarmed (flag %-18s) clock %-10d (GPS %s): only the flag check ran, no call, state identical to the stock epilogue  %s" % ("ok  " if not bad and not ran_more else "FAIL", vn, clock, "present" if gps else "absent", "; ".join(bad) if bad else ("pin code ran past the flag check" if ran_more else "")))
    return nbad
N_FLAG = len(FLAG_VALUES) * len(FLAG_CLOCKS) * 2
flag_checks("real")
# open gate, odd clock values: the first call at/after the limit works, whatever the value (no wrap logic); the pin is created once and shown with GPS
for clock in (GATE_MS, GATE_MS + 1, GATE_MS + 60000, 0x7fffffff, 0x80000000, 0xfffffff0, 0xffffffff):
    def sc_(c=clock): st["clock"] = c
    case("gate open at clock %#x (%s): pin visible with GPS, one pin" % (clock, "%d min" % (clock // 60000) if clock < 1 << 24 else "odd value"), lambda c=clock: (groups([(GPS, [GPS])]), st.__setitem__("clock", c)), visible=True, after=lambda: [] if sum(is_pin(k) for k in kids_of(scr)) == 1 else ["duplicate"])
st["clock"] = GATE_MS + 60000
# counter wrap after the gate opened: the clock restarts below the limit, the gate closes again, the pin is frozen as it was (GPS gone, still shown) and nothing runs; opens again later
def wrap_case():
    tk = lambda: (st.__setitem__("tick", st["tick"] + 1000), e.call(0x2c1dc2fc))
    st["clock"] = GATE_MS + 5; groups([(GPS, [GPS])]); tk(); shown = not hid(); groups([]); st["clock"] = 7; k0 = kids_of(scr); st["L"] = st["U"] = 0
    tk(); tk(); frozen = not hid() and kids_of(scr) == k0 and st["L"] == st["U"] == 2     # the 2 locks are the stock stub's (one per update); the pin adds none
    st["clock"] = GATE_MS; tk(); hidden_again = hid() == 1
    ok = shown and frozen and hidden_again; results.append(ok); print("%s  clock wrap (open -> 7 ms -> open): shown %s, frozen while closed %s, updated when open again %s" % ("ok  " if ok else "FAIL", shown, frozen, hidden_again))
wrap_case(); st["clock"] = GATE_MS + 60000
# disarmed through the real tick path (gate open): the pin is frozen in whatever state it had, only the flag check of the pin runs (pc trace of the pin blob), the only mutex use is the stock stub's; re-arming updates it
def disarmed_ticks(name, flag, was_visible):
    tk = lambda: (st.__setitem__("tick", st["tick"] + 1000), e.call(0x2c1dc2fc))
    why = []; pcs = []
    try:
        e.w32(ARM_FLAG_ADDR, ARM_MAGIC); groups([(GPS, [GPS])] if was_visible else []); tk(); before = hid()
        if before != (0 if was_visible else 1): why.append("setup: pin not %s" % ("visible" if was_visible else "hidden"))
        e.w32(ARM_FLAG_ADDR, flag); groups([] if was_visible else [(GPS, [GPS])]); k0 = kids_of(scr); n0 = len(e.allocs)
        st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[])
        h = e.uc.hook_add(UC_HOOK_CODE, lambda uc, a, sz, ud: pcs.append(a & ~1), begin=PIN_CODE[0], end=PIN_CODE[1])
        try: tk(); tk(); tk()
        finally: e.uc.hook_del(h)
        if hid() != before: why.append("pin state changed while disarmed")
        if set(pcs) - FLAG_PCS: why.append("pin code beyond the flag check ran: %s" % [hex(a) for a in sorted(set(pcs) - FLAG_PCS)[:4]])
        if not set(pcs) >= {PIN_UPDATE, FLAG_BR, POP_AT}: why.append("the flag check did not run (hook not reached?)")
        if st["L"] != 3 or st["U"] != 3: why.append("mutex %d/%d, want 3/3 (the stock stub's only)" % (st["L"], st["U"]))
        if kids_of(scr) != k0 or len(e.allocs) != n0: why.append("LVGL state changed")
        if st["wild"] or st["unm"] or st["writes"] or st["resets"]: why.append("wild/unmapped/write/reset")
        e.w32(ARM_FLAG_ADDR, ARM_MAGIC); tk()
        if hid() == before: why.append("re-armed: the pin did not follow the store")
    except (EmuTimeout, EmuFault) as ex: why.append("%s: %s" % (type(ex).__name__, ex))
    finally: e.w32(ARM_FLAG_ADDR, ARM_MAGIC); groups([])
    results.append(not why); print("%s  %-62s %s" % ("ok  " if not why else "FAIL", name, "; ".join(why)))
disarmed_ticks("tick path, flag 0, gate open: hidden pin stays hidden with GPS", 0, False)
disarmed_ticks("tick path, flag 0, gate open: visible pin frozen when GPS goes", 0, True)
disarmed_ticks("tick path, flag magic^1, gate open: hidden pin stays hidden", ARM_MAGIC ^ 1, False)
# a face built while the gate is closed has no pin (identical child list to the unpatched build); the first update after the gate opens appends exactly one; 40 times over with clean + rebuild
def build_closed(n, sc):
    e.w32(0x20116530, sc); e.w32(STRUCT + 0x2c, 2); bad = []; groups([(GPS, [GPS])])
    for i in range(n):
        st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[], clock=(i * 37) % (GATE_MS - 1))                # gate closed during the build and the ticks
        try:
            e.call(0x2c27b1e8, sc)
            e.call(0x2c1dab24, sc, STRUCT, 0); refresh_lv_ranges(); st["tick"] += 1000; e.call(0x2c1dc2fc); st["tick"] += 1000; e.call(0x2c1dc2fc)
            closed_pins = sum(is_pin(k) for k in kids_of(sc))
            st["clock"] = GATE_MS + i; st["tick"] += 1000; e.call(0x2c1dc2fc); st["tick"] += 1000; e.call(0x2c1dc2fc)
        except (EmuTimeout, EmuFault) as ex: bad.append("rebuild %d: %s: %s" % (i, type(ex).__name__, ex)); break
        ks = kids_of(sc); pins = [k for k in ks if is_pin(k)]
        if closed_pins: bad.append("rebuild %d: a pin existed while the gate was closed" % i)
        if len(pins) != 1 or pins[0] != ks[-1] or e.u32(pins[0] + 0x24) & 1: bad.append("rebuild %d: %d pins, last child %s, hidden %s" % (i, len(pins), pins and pins[0] == ks[-1], e.u32(pins[0] + 0x24) & 1 if pins else None))
        if st["wild"] or st["unm"] or st["writes"] or st["L"] != st["U"]: bad.append("rebuild %d: wild/unmapped/write/mutex" % i)
    groups([]); results.append(not bad); print("%s  %d rebuilds built and ticked with the gate closed, then opened: no pin while closed, exactly one (last child, visible) after  %s" % ("ok  " if not bad else "FAIL", n, bad[0] if bad else ""))
    return sc
fl = e.u32(pin + 0x24)
results.append(not fl & 0x12); print("%s  pin object flags %#x: clickable (0x2) and scrollable (0x10) clear" % ("ok  " if not fl & 0x12 else "FAIL", fl))
# --- random store fuzz through the real tick path
def fuzz():
    rnd = random.Random(args.seed); bad = []
    junk_vals = [0, 1, 2, 3, 0xdeadbeef, 0xffffffff, 0x40000000, 0x2c100000, 0x20900000, 0x20140000, 0x3cf23820, 0x3d000000, 0x38d30bf8, 0xa5a5a5a5, 0x7fffffff, 0x80000000, 65, 1000]
    for i in range(args.ticks):
        spec = []
        for _ in range(rnd.randrange(0, 6)):
            pick = lambda: rnd.choice([HOME, GPS, ("com.x", "GPS t", "GPS x"), (PK, "gps", "x"), (PK, "GPS ", "")])
            spec.append((pick(), [pick() for _ in range(rnd.randrange(0, 4))]))
        hs = groups(spec)
        for _ in range(rnd.randrange(0, 3)):                       # corrupt a few fields
            kind = rnd.randrange(5)
            if kind == 0: e.w32(HEAD + rnd.choice((4, 0x14)), rnd.choice(junk_vals))
            elif hs and kind == 1: e.w32(rnd.choice(hs) + NODE + rnd.choice((8, 0x10)), rnd.choice(junk_vals))
            elif hs and kind == 2: e.w32(rnd.choice(hs) + rnd.choice((0x588, 0x598)), rnd.choice(junk_vals))
            elif hs and kind == 3: e.write(rnd.choice(hs), bytes([rnd.randrange(256)]))
            elif hs: e.write(rnd.choice(hs) + rnd.randrange(0x1b8, 0x560), bytes(rnd.randrange(256) for _ in range(8)))
        st.update(L=0, U=0, blocked=None, wild=[], unm=[], resets=0, writes=[]); refresh_lv_ranges()
        try: st["tick"] += 1000; e.call(0x2c1dc2fc)
        except (EmuTimeout, EmuFault) as ex: bad.append("tick %d: %s: %s" % (i, type(ex).__name__, str(ex)[:60])); continue
        if st["wild"] or st["unm"] or st["writes"] or st["resets"] or st["L"] != st["U"]: bad.append("tick %d: wild=%s unm=%d writes=%d resets=%d L/U=%d/%d" % (i, [hex(w[0]) for w in st["wild"][:2]], len(st["unm"]), len(st["writes"]), st["resets"], st["L"], st["U"]))
        if mem["top"] > 0x3cf00000: mem["top"] = 0x3cd30000; st["ranges"][:] = [r for r in st["ranges"] if r[0] < 0x3cd30000]
    results.append(not bad); print("%s  fuzz: %d ticks of random stores with corrupted fields  %s" % ("ok  " if not bad else "FAIL", args.ticks, ("%d bad, first: %s" % (len(bad), bad[0])) if bad else ""))
fuzz()
# --- repeated face rebuilds through the real builder (the stock code cleans the screen with lv_obj_clean 0x2c27b1e8 before calling it): exactly one pin, right after the new dot, every time
def rebuilds(n):
    sc = e.call(A["obj_create"], 0); e.w32(0x20116530, sc); e.w32(STRUCT + 0x2c, 2); bad = []
    groups([(GPS, [GPS])]); n_alloc0 = None
    for i in range(n):
        st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[])
        try:
            if i: e.call(0x2c27b1e8, sc)
            e.call(0x2c1dab24, sc, STRUCT, 0); refresh_lv_ranges(); st["tick"] += 1000; e.call(0x2c1dc2fc)
        except (EmuTimeout, EmuFault) as ex: bad.append("rebuild %d: %s: %s" % (i, type(ex).__name__, ex)); break
        ks = kids_of(sc); f = e.u32(FACE_PTR); d = e.u32(f + 0x24); pins = [k for k in ks if is_pin(k)]
        if len(pins) != 1 or d not in ks or ks.index(d) + 1 >= len(ks) or ks[ks.index(d) + 1] != pins[0]: bad.append("rebuild %d: %d pins among %d children, dot index %s" % (i, len(pins), len(ks), ks.index(d) if d in ks else None))
        elif e.u32(pins[0] + 0x24) & 1: bad.append("rebuild %d: pin hidden with GPS present" % i)
        if st["wild"] or st["unm"] or st["writes"] or st["L"] != st["U"]: bad.append("rebuild %d: wild/unmapped/write/mutex" % i)
    groups([])
    results.append(not bad); print("%s  %d face rebuilds (lv_obj_clean + builder + one tick): one pin each time, next to the new dot, visible with GPS  %s" % ("ok  " if not bad else "FAIL", n, bad[0] if bad else ""))
    return sc
sc = rebuilds(40)
build_closed(40, sc); st["clock"] = GATE_MS + 60000
e.call(0x2c27b1e8, sc); k0 = nkids(sc)
results.append(k0 == 0); print("%s  clean leaves no object behind (the pin is a normal child and dies with the screen contents)" % ("ok  " if k0 == 0 else "FAIL"))
# stale face pointer: after the clean FACE_PTR and the dot are dangling (the real stock never clears FACE_PTR; here the freed block is intact because the emulator does not reuse memory): the dot is no child of its parent any more -> no pin, no fault
st.update(L=0, U=0, wild=[], unm=[], resets=0, writes=[]); n_a = len(e.allocs)
try: call_fu(1, False); call_fu(1, True); stale_ok = nkids(sc) == 0 and len(e.allocs) == n_a and not (st["wild"] or st["unm"] or st["writes"])
except (EmuTimeout, EmuFault) as ex: stale_ok = False
results.append(stale_ok); print("%s  after the clean (stale FACE_PTR and dot): pin_update creates nothing, reads nothing wild" % ("ok  " if stale_ok else "FAIL"))
# --- last, because they run the pin code unguarded, which leaves the emulated LVGL in a state that breaks later lv_obj_create(NULL) (cause not pinned down)
# the same checks against a mutant whose gate branch is removed (the blo.w becomes two nops): they MUST fail, else the checks prove nothing
orig_branch = e.read(GATE_AT + 8, 4)
e.write_code(GATE_AT + 8, b"\x00\xbf\x00\xbf")
try: mut_fail = gate_checks("mutant", expect_clean=False)
finally: e.write_code(GATE_AT + 8, orig_branch)
results.append(mut_fail >= 9 * 2); print("%s  mutant (gate branch removed): %d of %d closed-gate checks fail (all must)" % ("ok  " if mut_fail >= 18 else "FAIL", mut_fail, 18))
# the disarmed checks against a mutant whose FLAG branch is removed (the bne.w becomes two nops): every one of them must fail (below the gate the tick getter runs, above it the pin code)
orig_fbr = e.read(FLAG_BR, 4)
e.write_code(FLAG_BR, b"\x00\xbf\x00\xbf")
try: mut_ffail = flag_checks("mutant", expect_clean=False)
finally: e.write_code(FLAG_BR, orig_fbr)
results.append(mut_ffail == N_FLAG); print("%s  mutant (flag branch removed): %d of %d disarmed checks fail (all must)" % ("ok  " if mut_ffail == N_FLAG else "FAIL", mut_ffail, N_FLAG))
gate_checks("real again"); flag_checks("real again")                                        # the restores worked
print("(pin_update at %#x)" % PIN_UPDATE); print("%d/%d checks passed" % (sum(results), len(results)))
sys.exit(0 if all(results) else 1)
