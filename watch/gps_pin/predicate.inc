@ GPS notice predicate (R390XXU0AZA3), shared source: pin.S includes it (firmware patch) and mkpredh.py turns it into watch/gps_pred_asm.h for the band test app (watch/gps_pin_test.c), so the code run on the
@ band is byte for byte the code that would be flashed. Position independent: only relative bl inside this file, firmware addresses as literals. Thumb-2.
@   gps_notice_present: r0 = 1 if a notice of the companion has a title or text starting "GPS ", else 0. Takes and releases the notice mutex. AAPCS: preserves r4-r11, uses r0-r3, r12.
@   is_gps_record:      r0 = record (already validated) -> r0 = 1/0; clobbers r1-r3.
        .syntax unified
        .thumb
        .equ    NOTICE_LOCK,     (0x2c0eb2c8 | 1)
        .equ    NOTICE_UNLOCK,   (0x2c0eb2b4 | 1)
        .equ    NOTICE_LIST,     0x20109d80
        .equ    MAX_GROUPS,      64            @ same caps as watch/notice.h nt_scan (NT_GROUPS / NT_PER_GROUP): bounds every walk even for a cyclic or corrupt list
        .equ    MAX_MEMBERS,     16

@ CHKPTR reg, tmp, fail: branch to `fail` unless reg is a 4-aligned address in the band's real RAM: SRAM [0x20000000, 0x20140000) (initial stack top of the main image) or PSRAM
@ [0x3c000000, 0x3cf23820) (the zeroed span of the boot code; the app/notice heap lives there). Rejects NULL, small ints, flash, peripherals, the gaps between, odd values. Clobbers tmp and the flags.
@ Evidence: docs/gps-pin-patch.md, section "Pointer ranges".
        .macro  CHKPTR reg, tmp, fail
        tst     \reg, #3
        bne     \fail
        sub     \tmp, \reg, #0x20000000
        cmp     \tmp, #0x140000
        blo     9f
        sub     \tmp, \reg, #0x3c000000
        cmp     \tmp, #0xf20000
        blo     9f
        sub     \tmp, \tmp, #0xf20000
        cmp     \tmp, #0x3800
        blo     9f
        sub     \tmp, \tmp, #0x3800
        cmp     \tmp, #0x20
        bhs     \fail
9:
        .endm


        .text
@ r0 = 1 if some notice of the companion starts its title or text with "GPS ", else 0. Walks the notice groups (RAM list head NOTICE_LIST:
@ +4 count, +0x14 first node, node+8 next, node+0x10 record) and the members of each group (record +0x588 count, +0x598 first node).
        .global gps_notice_present
        .thumb_func
gps_notice_present:
        push    {r4, r5, r6, r7, r8, lr}
        movs    r8, #0
        ldr     r3, =NOTICE_LOCK
        blx     r3
        ldr     r0, =NOTICE_LIST
        ldr     r4, [r0, #4]                  @ group count (capped)
        ldr     r5, [r0, #0x14]               @ first group node
        cmp     r4, #MAX_GROUPS
        bls     10f
        movs    r4, #MAX_GROUPS
10:     cmp     r4, #0
        beq     40f
        CHKPTR  r5, r1, 40f                   @ bad node pointer: stop, no pin
        ldr     r0, [r5, #0x10]               @ group record (holds a copy of its newest notice)
        ldr     r5, [r5, #8]
        subs    r4, r4, #1
        CHKPTR  r0, r1, 10b                   @ bad record pointer: skip this group
        mov     r6, r0                        @ keep the group record
        bl      is_gps_record
        cbnz    r0, 30f
        ldr     r7, [r6, #0x598]              @ first member node
        ldr     r6, [r6, #0x588]              @ member count (capped)
        cmp     r6, #MAX_MEMBERS
        bls     20f
        movs    r6, #MAX_MEMBERS
20:     cmp     r6, #0
        beq     10b
        CHKPTR  r7, r1, 10b                   @ bad member node: next group
        ldr     r0, [r7, #0x10]
        ldr     r7, [r7, #8]
        subs    r6, r6, #1
        CHKPTR  r0, r1, 20b
        bl      is_gps_record
        cmp     r0, #0
        beq     20b
30:     movs    r8, #1
40:     ldr     r3, =NOTICE_UNLOCK
        blx     r3
        mov     r0, r8
        pop     {r4, r5, r6, r7, r8, pc}

@ r0 = record -> r0 = 1/0 ; clobbers r1-r3
        .thumb_func
is_gps_record:
        ldrb    r1, [r0]
        cmp     r1, #0x23                     @ '#': a phone notice
        bne     8f
        ldr     r1, [r0, #0x524]              @ package "dev.fit3.hom(e)"
        ldr     r2, =0x2e766564               @ "dev."
        cmp     r1, r2
        bne     8f
        ldr     r1, [r0, #0x528]
        ldr     r2, =0x33746966               @ "fit3"
        cmp     r1, r2
        bne     8f
        ldr     r1, [r0, #0x52c]
        ldr     r2, =0x6d6f682e               @ ".hom"
        cmp     r1, r2
        bne     8f
        movw    r3, #0x5047                   @ "GP"
        movw    r2, #0x2053                   @ "S "
        ldrh    r1, [r0, #0x25a]              @ text
        cmp     r1, r3
        bne     5f
        ldrh    r1, [r0, #0x25c]
        cmp     r1, r2
        beq     7f
5:      ldrh    r1, [r0, #0x1b8]              @ title
        cmp     r1, r3
        bne     8f
        ldrh    r1, [r0, #0x1ba]
        cmp     r1, r2
        bne     8f
7:      movs    r0, #1
        bx      lr
8:      movs    r0, #0
        bx      lr

        .ltorg
        .balign 4
