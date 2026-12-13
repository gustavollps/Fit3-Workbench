#!/usr/bin/env python3
"""Run the stock menu builder and continuation around the experimental hook.

This uses the LVGL test rig, not the actual window manager or hardware. Its
C-runtime copy helper is substituted because the emulator does not run startup.
"""
import struct
from capture_wa_native import r, e, A, hook
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_R4


def copy(em):
    dst, src, n = em.arg(0), em.arg(1), em.arg(2)
    em.write(dst, em.read(src, n))
    return dst


e.hook(0x2c2be678, copy)
observed = []


def observe_hook(uc, addr, size, data):
    sp = e.reg(UC_ARM_REG_SP)
    observed.append((e.reg(UC_ARM_REG_R4), e.read(sp + 8, 0x568)))


e.uc.hook_add(UC_HOOK_CODE, observe_hook, begin=hook, end=hook)


def builder(pkg, flag, tick):
    parent = e.call(A['obj_create'], 0)
    anchor = e.call(A['obj_create'], parent)
    # This is the stock builder's by-value record plus its UI fields.
    record = bytearray(0x578)
    struct.pack_into('<I', record, 0x118, 0x12345678)
    struct.pack_into('<I', record, 0x124, 0x99887766)
    text = '📷 Sent a photo'.encode()
    record[0x25a:0x25a+len(text)+1] = text + b'\0'
    package = pkg.encode() + b'\0'
    record[0x524:0x524+len(package)] = package
    struct.pack_into('<III', record, 0x568, parent, parent, anchor)
    e.w32(0x200f6be0, flag)
    r.tick = tick
    observed.clear()
    e.call(0x2c1d16f8, *struct.unpack('<350I', record), max_insns=10_000_000)
    assert len(observed) == 1 and observed[0][0] == parent
    assert observed[0][1] == record[:0x568], 'builder did not hand the expected record to hook'
    rows = [r.alltext(x) for x in r.children(parent)]
    matches = [x for x in r.children(parent) if 'View Image' in r.alltext(x)]
    return parent, rows, matches


# Repeat creation and deletion: compare stock continuation with disarmed,
# pre-delay and non-WhatsApp paths, then inspect the active path and handoff.
for iteration in range(3):
    baseline = None
    for pkg, flag, tick, active in [
        ('com.whatsapp', 0, 1200000, False),
        ('com.whatsapp', 0x57414732, 0, True),
        ('com.other', 0x57414732, 1200000, False),
        ('com.whatsapp', 0x57414732, 1200000, True),
    ]:
        parent, rows, matches = builder(pkg, flag, tick)
        if not active:
            if baseline is None: baseline = rows
            assert rows == baseline, (rows, baseline)
        else:
            assert len(matches) == 1
            assert [x for x in rows if 'View Image' not in x] == baseline
            r.calls.clear()
            r.click(matches[0])
            assert ('wm_open', 2, 0x10, 0x103, 0xf) in r.calls
            assert [e.u32(0x200f6bf4 + 4*i) for i in range(4)] == [0x31484157, 0x12345678, 0x99887766, tick]
        e.call(A['obj_del'], parent)
print('PASS: stock notification builder passes the actual copied record and parent to the hook, resumes and returns; disarmed/non-WhatsApp rows match; active WhatsApp row opens the mocked viewer with matching handoff over repeated builds')
print('LIMIT: initialized LVGL rig substitutes runtime memcpy, fonts, filesystem and window manager; no hardware startup, physical UI or actual window transition')
