#ifndef FIT3_ARMFLAG_H
#define FIT3_ARMFLAG_H
/* Reset-cleared arming flag of the GPS pin hook (docs/arming-flag.md, candidate A). The ONE place that defines the flag address and the magic: the "Flag arm test" app (watch/flag_arm.c) and
   watch/gps_pin/pin.S use the same values (pin.S is assembled by arm-none-eabi-as without the C preprocessor, so gps_pin.py reads the three #define lines below and passes ARM_FLAG_ADDR / ARM_MAGIC as
   --defsym and checks ARM_FLAG_FLASH; keep them as plain "#define NAME 0x........" lines with no suffix). Host-tested in tests/flagarm_test.c.

   ARM_FLAG_ADDR: aligned 32-bit RAM word, the RAM image of flash 0x2c3af900 (our unused tail after the pin block) in the range the main image's reset entry copies from flash on every boot (loop 0x2c080036,
   RAM = flash - 0x0c2b8d1c): boot value = the flash word = 0. Disarmed = anything except exactly ARM_MAGIC; armed = ARM_MAGIC (never 0 or 0xffffffff, so neither the flash value nor erased flash arms).

   The log /user/flagarm.txt holds the last TT_MAX_LINES (60) lines in at most TT_BUF bytes (ring logic from ticktest.h), one per line:
       <n> <tick_ms> app opened flag=<8 hex> <state>                 once per open, the flag read BEFORE anything can write it
       <n> <tick_ms> arm stored=<8 hex> readback=<8 hex> <state>     after the one tap: the value stored and the value read back right after the store
   <state> is fa_state(): "NOT written yet" (0), "ARMED" (ARM_MAGIC), "OTHER value" (anything else). */
#define ARM_FLAG_ADDR 0x200f6be4
#define ARM_MAGIC 0xF17A5EED
#define ARM_FLAG_FLASH 0x2c3af900

#ifndef __ASSEMBLER__
#define TT_BUF 4096u                                       /* 60 typical lines (about 55 bytes); the byte bound drops older lines first if lines are longer */
#include "ticktest.h"
#include "noticedump.h"

#define FA_LINE_MAX 80u                                    /* longest line: 10 + 1 + 10 + 12 + 8 + 10 + 8 + 1 + 15 + 1 = 76 bytes */
#define FA_OPEN 1
#define FA_ARM 2

static __attribute__((unused)) const char *fa_state(hc_u32 v) { return v == 0u ? "NOT written yet" : v == (hc_u32)ARM_MAGIC ? "ARMED" : "OTHER value"; }

/* Append one line (kind FA_OPEN: v = flag at open; FA_ARM: v = read back after the store). Returns the new line's number. */
static __attribute__((unused)) hc_u32 fa_add(TtLog *l, hc_u32 tick_ms, int kind, hc_u32 v) {
    char t[FA_LINE_MAX + 16]; char *o = t; const char *e = t + sizeof t - 1; unsigned n, i; hc_u32 num = l->next;
    o += tt_dec(o, num); o = nd_put(o, e, " "); o += tt_dec(o, tick_ms);
    if (kind == FA_ARM) { o = nd_put(o, e, " arm stored="); o = nd_num(o, e, (hc_u32)ARM_MAGIC, 16, 8); o = nd_put(o, e, " readback="); }
    else o = nd_put(o, e, " app opened flag=");
    o = nd_num(o, e, v, 16, 8); o = nd_put(o, e, " "); o = nd_put(o, e, fa_state(v)); o = nd_put(o, e, "\n");
    n = (unsigned)(o - t);
    while (l->lines >= TT_MAX_LINES || l->len + n > TT_BUF) tt_drop_oldest(l);
    for (i = 0; i < n; ++i) l->buf[l->len + i] = t[i];
    l->len += n; l->lines++; l->next = num + 1u;
    return num;
}
#endif
#endif
