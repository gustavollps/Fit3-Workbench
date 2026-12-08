@ GPS pin on the watch face (R390XXU0AZA3). Thumb-2, position dependent: linked at PIN_BASE.
@ entry point: pin_update (b.w-ed from the face update's single epilogue "pop.w {r4-r8,pc}" at 0x2c1da7b6): the only patched stock instruction.
@ Arming flag: first of all pin_update reads one RAM word (ARM_FLAG_ADDR, reset-cleared: its boot value is the zero flash word ARM_FLAG_FLASH, copied by the image's reset entry, docs/arming-flag.md);
@ unless it holds exactly ARM_MAGIC (written by a hub app) pin_update pops at once and runs no call at all. ARM_FLAG_ADDR / ARM_MAGIC come from watch/armflag.h via --defsym (gps_pin.py).
@ Uptime gate: until the boot-relative ms clock reaches GATE_MINUTES (-defsym from gps_pin.py, the single constant) pin_update only reads the clock and pops. Afterwards it finds or lazily creates the pin (see pin_update).
        .syntax unified
        .thumb
        .equ    LV_IMG_CREATE,   (0x2c2905ac | 1)
        .equ    LV_IMG_SET_SRC,  (0x2c29064c | 1)
        .equ    LV_OBJ_SET_SIZE, (0x2c277b2c | 1)
        .equ    LV_OBJ_ALIGN,    (0x2c277c80 | 1)
        .equ    LV_ADD_FLAG,     (0x2c27cbb8 | 1)
        .equ    LV_CLEAR_FLAG,   (0x2c27cc5c | 1)
        .equ    LV_GET_PARENT,   (0x2c27ae8c | 1)
        .equ    LV_GET_CHILD,    (0x2c27afb0 | 1)
        .equ    LV_GET_INDEX,    (0x2c27b018 | 1)
        .equ    LV_TICK_GET,     (0x2c288ef4 | 1)   @ stock lv_tick_get: ms = hardware counter * 1000 >> 14 (veneer 0x2c2be038 -> ROM), docs/gps-pin-patch.md "Uptime gate"
        .equ    MAX_CHILDREN,    64                 @ bound of the child scan
        .ifndef GATE_MINUTES
        .error  "GATE_MINUTES must be given by gps_pin.py (--defsym)"
        .endif
        .equ    GATE_MS,         GATE_MINUTES * 60 * 1000
        .ifndef ARM_FLAG_ADDR
        .error  "ARM_FLAG_ADDR must be given by gps_pin.py (--defsym, from watch/armflag.h)"
        .endif
        .ifndef ARM_MAGIC
        .error  "ARM_MAGIC must be given by gps_pin.py (--defsym, from watch/armflag.h)"
        .endif
        .equ    FACE_PTR,        0x20116298
        .equ    IMG_CLASS,       0x2c388b94
        .equ    PIN_X,           -6           @ 8 px left of the earlier x=2, to line up with the visible notification dot; negative, so built as ~5 below
        .equ    PIN_Y,           151          @ dot is 32x32 at (1,185); pin 31x31 sits 3 px above it, centre rounded to a whole pixel

        .include "predicate.inc"      @ gps_notice_present + is_gps_record + CHKPTR (also assembled into the band test app, watch/gps_pin_test.c); CHKPTR also guards every LVGL pointer of pin_update

        .text
@ pin_make: r0 = parent (non-null) -> r0 = a new HIDDEN pin (the last child of parent), or 0 if lv_img_create failed. Local helper of pin_update, NOT an AAPCS function: it saves only r4 and
@ also clobbers r6 (r0-r3 carry lv_obj_align's four arguments). Allowed because its only caller, pin_update, does not use r6 after the call and r4-r8 are restored by the stock epilogue pop.w at its end.
        .thumb_func
pin_make:
        push    {r4, lr}
        ldr     r3, =LV_IMG_CREATE
        blx     r3                            @ pin = lv_img_create(parent): appended as the last child
        cbz     r0, 1f                        @ allocation failed: no pin
        mov     r4, r0
        movs    r1, #31
        movs    r2, #31
        ldr     r3, =LV_OBJ_SET_SIZE
        blx     r3
        mov     r0, r4
        movs    r1, #1                        @ LV_ALIGN_TOP_LEFT
        movs    r2, #(~PIN_X)                 @ x = -6 = ~5 (movs takes only 0..255)
        mvns    r2, r2
        movs    r3, #PIN_Y
        ldr     r6, =LV_OBJ_ALIGN             @ r6, not r3 (= y): clobbered on purpose, see the header
        blx     r6
        mov     r0, r4
        movs    r1, #0x10                     @ clear LV_OBJ_FLAG_SCROLLABLE (0x10); an lv_img is not clickable by class
        ldr     r3, =LV_CLEAR_FLAG
        blx     r3
        mov     r0, r4
        ldr     r1, =pin_dsc
        ldr     r3, =LV_IMG_SET_SRC
        blx     r3
        mov     r0, r4
        movs    r1, #1                        @ hidden until a GPS notice exists
        ldr     r3, =LV_ADD_FLAG
        blx     r3
        mov     r0, r4
1:      pop     {r4, pc}

        .global pin_update
        .thumb_func
pin_update:                                   @ context: tail of FACE_UPDATE; sp -> r4-r8 saved by its stmdb, [sp+20] = its return address; r4-r8 are restored by the pop below, so they are free; r0-r3, r12, lr are dead for both callers
        @ --- ARMING FLAG: the very first code. Disarmed (anything but exactly ARM_MAGIC, e.g. the boot value 0 after any reset): two loads, one compare, the stock epilogue; no call, no store, r2/r3 only.
        ldr     r3, =ARM_FLAG_ADDR
        ldr     r3, [r3]
        ldr     r2, =ARM_MAGIC
        cmp     r3, r2
        bne.w   8f                            @ not armed: straight to the stock pop.w {r4-r8,pc}
        @ --- UPTIME GATE: armed but before the gate opens, the only further code that runs (one call of the stock tick getter, one compare, the stock epilogue). No pin work, mutex or LVGL call.
        ldr     r3, =LV_TICK_GET
        blx     r3                            @ r0 = milliseconds since boot (u32)
        ldr     r1, =GATE_MS
        cmp     r0, r1
        blo.w   8f                            @ uptime < GATE_MINUTES (also after a counter wrap, which restarts the gate): stock behaviour, nothing else
        @ --- gate open: find (or create) the pin among the children of the dot's parent, then show/hide it
        ldr     r4, =FACE_PTR
        ldr     r4, [r4]
        CHKPTR  r4, r1, 8f                    @ face
        ldr     r5, [r4, #0x24]               @ dot
        CHKPTR  r5, r1, 8f                    @ LVGL objects: the same real-RAM test as the notice pointers (4-aligned, SRAM [0x20000000,0x20140000) or PSRAM [0x3c000000,0x3cf23820));
        ldr     r0, [r5]                      @ the LVGL heap's exact place on the band is not known, but outside these ranges a read could bus-fault; the stock code dereferences the dot unchecked
        lsrs    r0, r0, #24                   @ class pointer must be flash (0x2c......): a freed or reused block does not start like an object
        cmp     r0, #0x2c
        bne.w   8f
        ldr     r8, [r5, #4]                  @ parent = lv_obj_get_parent(dot) without its class assertion (a failed assertion would halt the band)
        CHKPTR  r8, r1, 8f
        ldr     r0, [r8]
        lsrs    r0, r0, #24
        cmp     r0, #0x2c
        bne.w   8f
        ldr     r6, [r8, #8]                  @ parent->spec_attr: {children array +0, child count +4}
        CHKPTR  r6, r1, 8f
        ldr     r7, [r6, #4]
        subs    r0, r7, #1                    @ 1 <= count <= MAX_CHILDREN (the dot itself is one): bounds the scan; 0 wraps to a huge value and fails
        cmp     r0, #(MAX_CHILDREN - 1)
        bhi.w   8f
        ldr     r6, [r6]                      @ children array
        CHKPTR  r6, r1, 8f
        movs    r1, #0                        @ i
        movs    r2, #0                        @ our pin, if found
        movs    r3, #0                        @ the dot was seen among the children (else the face pointer is stale)
.Lscan:
        ldr     r0, [r6, r1, lsl #2]
        cmp     r0, r5
        bne     .Lnotdot
        movs    r3, #1
        b       .Lnext
.Lnotdot:
        CHKPTR  r0, r12, 8f                   @ a child that is no RAM pointer: corrupt, leave everything alone
        ldr     r12, [r0]                     @ identity: an lv_img (class) whose copied descriptor points at our pixels
        ldr     lr, =IMG_CLASS
        cmp     r12, lr
        bne     .Lnext
        ldr     r12, [r0, #0x58]
        ldr     lr, =pin_pixels
        cmp     r12, lr
        bne     .Lnext
        mov     r2, r0
.Lnext:
        adds    r1, r1, #1
        cmp     r1, r7
        blo     .Lscan
        cmp     r3, #0
        beq.w   8f                            @ dot is not a child of its parent: stale face pointer, touch nothing
        cmp     r2, #0
        bne     .Lhave
        cmp     r7, #MAX_CHILDREN             @ no room (cannot happen with a count <= MAX_CHILDREN - 1 at the first call)
        bhs.w   8f
        ldrb    r0, [r4, #0x2e]               @ AOD-capable face (+0x2e) and mode (+0x2c) != 2: no pin (same test as the builder at 0x2c1dac9c)
        cbz     r0, 2f
        ldrsh   r0, [r4, #0x2c]
        cmp     r0, #2
        bne.w   8f
2:      mov     r0, r8
        bl      pin_make                      @ appended as the last child, hidden
        mov     r2, r0
        cmp     r2, #0
        beq.w   8f                            @ allocation failed: no pin
.Lhave: mov     r5, r2
        movs    r7, #0                        @ want = 0
        ldrb    r0, [r4, #0x2e]               @ same test: AOD-capable face and mode != 2 -> no pin
        cbz     r0, 1f
        ldrsh   r0, [r4, #0x2c]
        cmp     r0, #2
        bne     4f
1:      bl      gps_notice_present
        mov     r7, r0
4:      ldr     r1, [r5, #0x24]
        ands    r1, r1, #1                    @ r1 = hidden now
        cbz     r7, 5f
        cbz     r1, 8f                        @ wanted and visible: nothing to do
        mov     r0, r5
        movs    r1, #1
        ldr     r3, =LV_CLEAR_FLAG
        blx     r3
        b       8f
5:      cbnz    r1, 8f                        @ not wanted and hidden: nothing to do
        mov     r0, r5
        movs    r1, #1
        ldr     r3, =LV_ADD_FLAG
        blx     r3
8:      pop.w   {r4, r5, r6, r7, r8, pc}


        .ltorg
        .balign 4
        .global pin_dsc
pin_dsc:                                      @ lv_img_dsc_t: cf9 INDEXED_4BIT; 16 BGRA palette entries + 31 rows of 16 packed bytes
        .word   9 | (31 << 10) | (31 << 21)
        .word   560
        .word   pin_pixels
        .word   0
        .global pin_pixels
pin_pixels:
        .incbin "pin31.bin"
