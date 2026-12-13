#!/usr/bin/env python3
"""Emulator-only checks for experimental native WhatsApp menu action; never flashes a band."""
from pathlib import Path
import struct, sys
sys.path.insert(0, '/opt/fit3-toolkit/src/emu')
from rig import Rig, A, bl_target
from unicorn.arm_const import UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R12, UC_ARM_REG_APSR

ROOT=Path('/workspace'); IMAGE=ROOT/'build/wa-native-main.bin'
r=Rig(str(IMAGE)); e=r.e; e.seed_text_functions()
font=e.u32(0x2010b0e0+4*8)
e.hook(0x2c213a90, lambda em: font)
e.hook(0x2c2138cc, lambda em: e.put_cstr('stock action'))
e.hook(0x2c0ecb48, lambda em: 0)
e.hook(0x2c0e863c, lambda em: 0)
e.hook(0x2c224d90, lambda em: 0x1a)
e.hook(0x2c2974f8, lambda em: 0)

site=0x2c1d17f2
hook=bl_target(IMAGE.read_bytes(),site)
assert IMAGE.read_bytes()[hook-8-0x2c080000:hook-0x2c080000] == struct.pack("<II",0x32434157,0xcdbcbea8), "firmware hook signature missing"
assert 0x2c3a0524 <= hook < 0x2c3af900

def page(pkg, text, want):
    parent=e.call(A['obj_create'],0)
    anchor=e.call(A['obj_create'],parent)
    rec=bytearray(0x568)
    struct.pack_into('<II',rec,0x118,0x12345678,0) # group
    struct.pack_into('<I',rec,0x124,0x99887766)
    rec[0x524:0x524+len(pkg)+1]=pkg.encode()+b'\0'
    message=text.encode('utf-8'); assert len(message)<0x47c-0x25a
    rec[0x25a:0x25a+len(message)+1]=message+b'\0'
    struct.pack_into('<III',rec,0x558,parent,parent,anchor)
    words=struct.unpack('<346I',rec)
    out=e.call(hook,anchor,0,0,0,0,0,*words,regs={UC_ARM_REG_R4:parent,UC_ARM_REG_R5:0x12345678,UC_ARM_REG_R12:0x87654321,UC_ARM_REG_APSR:0x38000000},max_insns=3_000_000)
    assert e.reg(UC_ARM_REG_R3)==0x2c2f4e76 and e.reg(UC_ARM_REG_R6)==0
    assert e.reg(UC_ARM_REG_APSR)&0xf8000000==0x78000000, 'stock MOVS must preserve carry, overflow and Q'
    assert e.reg(UC_ARM_REG_R4)==parent and e.reg(UC_ARM_REG_R5)==0x12345678
    if e.u32(0x200f6be0)!=0x57414732:
        assert e.reg(UC_ARM_REG_R1)==0 and e.reg(UC_ARM_REG_R2)==0 and e.reg(UC_ARM_REG_R12)==0x87654321
    assert (out!=anchor)==want, (pkg,text,want)
    return parent

flag=0x200f6be0
assert IMAGE.read_bytes()[0x2c3af8fc-0x2c080000:0x2c3af900-0x2c080000] == bytes(4)
# Emulate reset copying the flash initializer; this does not run the real reset handler.
for value, tick in [(0,0), (0xdeadbeef,1200000)]:
    e.w32(flag,value); r.tick=tick
    p=page('com.whatsapp','📷 Sent a photo',False); e.call(A['obj_del'],p)
e.w32(flag,0x57414732); r.tick=0
for pkg,text,want in [('com.other','📷 Sent a photo',False), ('com.whatsapp','ordinary text',False), ('com.whatsapp.w4b','caption 📸',True), ('com.whatsapp','🖼️',True)]:
    p=page(pkg,text,want)
    assert any('View Image' in r.alltext(x) for x in r.children(p)) == want
    e.call(A['obj_del'],p)
# The viewer can set one byte to relax the firmware filter in a future update.
r.files['/user/wa_filter.cfg']=b'1'
p=page('com.whatsapp','ordinary text',True); e.call(A['obj_del'],p)
p=page('com.other','ordinary text',False); e.call(A['obj_del'],p)
for invalid in (b'', b'0', b'1x', b'11'):
    r.files['/user/wa_filter.cfg']=invalid
    p=page('com.whatsapp','ordinary text',False); e.call(A['obj_del'],p)
r.files.pop('/user/wa_filter.cfg',None)
p=page('com.whatsapp','📷 Sent a photo',True)
items=[x for x in r.children(p) if 'View Image' in r.alltext(x)]
assert len(items)==1, [r.alltext(x) for x in r.children(p)]
row=items[0]
r.calls.clear(); r.click(row)
assert not [x for x in r.calls if x[0]=='wm_open'], 'missing viewer must fail silently'
r.files['/user/hub/a03.f3x']=(ROOT/'build/watch/whatsapp_viewer.f3x').read_bytes()
r.calls.clear(); r.click(row)
assert ('wm_open',2,0x10,0x103,0xf) in r.calls, r.calls
assert [e.u32(0x200f6bf4+4*i) for i in range(4)]==[0x31484157,0x12345678,0x99887766,r.tick]
assert e.u32(0x200fb4e4+0x10*0x30+0x1c), 'host registration'
r.freed.clear(); e.call(A['obj_del'],p)
assert r.freed, 'row context not released'
e.w32(flag,struct.unpack('<I',IMAGE.read_bytes()[0x2c3af8fc-0x2c080000:0x2c3af900-0x2c080000])[0])
p=page('com.whatsapp','📷 Sent a photo',False); e.call(A['obj_del'],p)
print('PASS: patched trampoline preserves non-WhatsApp anchor, filters text and adds WhatsApp photo row, silently handles missing viewer, registers host, sends exact group/seq mailbox, frees row context')
