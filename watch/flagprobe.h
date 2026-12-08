#ifndef FIT3_FLAGPROBE_H
#define FIT3_FLAGPROBE_H
/* Flag probe (app watch/flag_probe.c, docs/arming-flag.md): READ-ONLY comparison of the RAM that the reset code fills from flash with the flash bytes it comes from. Host-tested (tests/flagprobe_test.c).
   The reset entry of the AZA3 main image (copy loop 0x2c080036, literals 0x2c08005c..64) copies flash 0x2c3a03a4.. to RAM 0x200e7688..0x200fe2dc, so RAM = flash - FP_DELTA in that range. The stock "free flash"
   0x2c3a0524..0x2c3af920 (hub loader, icon, GPS pin block) is therefore also the initial value of RAM 0x200e7808..0x200f6c04, the tail of the stock Sitronix buffer 0x200e7804..0x200f6c04 (FP_WIN_*).
   This file computes, through FpMem (the band reads memory directly, the host test reads arrays): the byte differences RAM vs flash over the whole buffer, FNV-1a of both, the differences inside our reserved tail,
   the two candidate arming-flag words and 16-byte hex rows of four 64-byte areas with the flash row beside them. Nothing here writes memory. Freestanding: no libc, no globals. */
#include "noticedump.h"

#define FP_DELTA      0x0c2b8d1cu   /* flash address - RAM address inside the copied range (0x2c3a03a4 - 0x200e7688) */
#define FP_WIN_RAM    0x200e7804u   /* Sitronix cfg-compare base (literal at 0x2c0a6d3c) = first byte of the buffer */
#define FP_WIN_END    0x200f6c04u   /* first byte after it: the selected touch driver pointer (literal users 0x2c0a6ff8, 0x2c0a75c0) */
#define FP_TAIL_RAM   0x200f6af4u   /* RAM image of flash 0x2c3af810, the end of the GPS pin block (code + descriptor + pixels, docs/gps-pin-patch.md) */
#define FP_CAND_A     0x200f6be4u   /* candidate A: flash 0x2c3af900, in our reserved tail (docs/arming-flag.md) */
#define FP_CAND_B     0x200f60e0u   /* candidate B: flash 0x2c3aedfc, last word before the pin block (CODE_BASE 0x2c3aee00) */
#define FP_DIFF_MAX   8u
#define FP_DUMPS      4u
#define FP_REPORT_MAX 3072u

typedef struct { hc_u8 (*u8)(void *ctx, hc_u32 addr); void *ctx; } FpMem;
typedef struct {
    hc_u32 tick, control;
    hc_u32 diffs, tail_diffs, fnv_ram, fnv_flash;
    unsigned ndiff; hc_u32 diff_at[FP_DIFF_MAX]; hc_u8 diff_ram[FP_DIFF_MAX], diff_flash[FP_DIFF_MAX];
    hc_u32 cand_a, cand_a_flash, cand_b, cand_b_flash;
} FpReport;

static __attribute__((unused)) hc_u32 fp_word(const FpMem *m, hc_u32 a) {   /* byte reads only: no alignment assumption, little endian */
    return (hc_u32)m->u8(m->ctx, a) | (hc_u32)m->u8(m->ctx, a + 1u) << 8 | (hc_u32)m->u8(m->ctx, a + 2u) << 16 | (hc_u32)m->u8(m->ctx, a + 3u) << 24;
}
/* The four dumped areas (RAM start; 64 bytes each). 0: end of the Sitronix driver record (+0x40 upgrade pointer 0x200e7800, buffer start 0x200e7804) and the first loader bytes.
   1: candidate B and the start of the pin block. 2: the end of the pin block (0x200f6af4). 3: candidate A, the buffer end and 16 bytes after it (firmware variables: may differ from flash by design). */
static __attribute__((unused)) hc_u32 fp_dump_addr(unsigned i) {
    static const hc_u32 a[FP_DUMPS] = { 0x200e77f0u, 0x200f60d0u, 0x200f6ad0u, 0x200f6bd4u };
    return i < FP_DUMPS ? a[i] : 0u;
}
static __attribute__((unused)) void fp_scan(const FpMem *m, FpReport *r) {
    hc_u32 a, hr = 0x811c9dc5u, hf = 0x811c9dc5u;
    r->diffs = r->tail_diffs = 0; r->ndiff = 0;
    for (a = FP_WIN_RAM; a < FP_WIN_END; ++a) {
        hc_u8 x = m->u8(m->ctx, a), y = m->u8(m->ctx, a + FP_DELTA);
        hr = (hr ^ x) * 0x01000193u; hf = (hf ^ y) * 0x01000193u;
        if (x != y) {
            r->diffs++;
            if (a >= FP_TAIL_RAM) r->tail_diffs++;
            if (r->ndiff < FP_DIFF_MAX) { r->diff_at[r->ndiff] = a; r->diff_ram[r->ndiff] = x; r->diff_flash[r->ndiff] = y; r->ndiff++; }
        }
    }
    r->fnv_ram = hr; r->fnv_flash = hf;
    r->cand_a = fp_word(m, FP_CAND_A); r->cand_a_flash = fp_word(m, FP_CAND_A + FP_DELTA);
    r->cand_b = fp_word(m, FP_CAND_B); r->cand_b_flash = fp_word(m, FP_CAND_B + FP_DELTA);
}
static __attribute__((unused)) char *fp_hex(char *o, const char *e, const FpMem *m, hc_u32 a, unsigned n) {
    unsigned i;
    for (i = 0; i < n; ++i) o = nd_num(o, e, m->u8(m->ctx, a + i), 16, 2);
    return o;
}
/* The report text (at most FP_REPORT_MAX bytes, zero terminated); returns its length. */
static __attribute__((unused)) unsigned fp_format(char *buf, const FpMem *m, const FpReport *r) {
    char *o = buf; const char *e = buf + FP_REPORT_MAX - 1; unsigned i, j;
    o = nd_put(o, e, "FLAGPROBE1 tick="); o = nd_num(o, e, r->tick, 10, 1); o = nd_put(o, e, " control="); o = nd_num(o, e, r->control, 16, 1); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "map ram=flash-"); o = nd_num(o, e, FP_DELTA, 16, 8); o = nd_put(o, e, " win ram "); o = nd_num(o, e, FP_WIN_RAM, 16, 8); o = nd_put(o, e, ".."); o = nd_num(o, e, FP_WIN_END, 16, 8);
    o = nd_put(o, e, " = flash "); o = nd_num(o, e, FP_WIN_RAM + FP_DELTA, 16, 8); o = nd_put(o, e, ".."); o = nd_num(o, e, FP_WIN_END + FP_DELTA, 16, 8); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "win diff="); o = nd_num(o, e, r->diffs, 10, 1); o = nd_put(o, e, " fnv ram="); o = nd_num(o, e, r->fnv_ram, 16, 8); o = nd_put(o, e, " flash="); o = nd_num(o, e, r->fnv_flash, 16, 8); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "tail "); o = nd_num(o, e, FP_TAIL_RAM, 16, 8); o = nd_put(o, e, ".."); o = nd_num(o, e, FP_WIN_END, 16, 8); o = nd_put(o, e, " diff="); o = nd_num(o, e, r->tail_diffs, 10, 1); o = nd_put(o, e, "\n");
    for (i = 0; i < r->ndiff; ++i) {
        o = nd_put(o, e, "diff@"); o = nd_num(o, e, r->diff_at[i], 16, 8); o = nd_put(o, e, " r="); o = nd_num(o, e, r->diff_ram[i], 16, 2); o = nd_put(o, e, " f="); o = nd_num(o, e, r->diff_flash[i], 16, 2); o = nd_put(o, e, "\n");
    }
    o = nd_put(o, e, "candA "); o = nd_num(o, e, FP_CAND_A, 16, 8); o = nd_put(o, e, "="); o = nd_num(o, e, r->cand_a, 16, 8); o = nd_put(o, e, " flash="); o = nd_num(o, e, r->cand_a_flash, 16, 8); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "candB "); o = nd_num(o, e, FP_CAND_B, 16, 8); o = nd_put(o, e, "="); o = nd_num(o, e, r->cand_b, 16, 8); o = nd_put(o, e, " flash="); o = nd_num(o, e, r->cand_b_flash, 16, 8); o = nd_put(o, e, "\n");
    for (i = 0; i < FP_DUMPS; ++i) {
        hc_u32 base = fp_dump_addr(i);
        o = nd_put(o, e, "dump "); o = nd_num(o, e, i, 10, 1); o = nd_put(o, e, "\n");
        for (j = 0; j < 4; ++j) {
            hc_u32 a = base + j * 16u; unsigned k, same = 1;
            for (k = 0; k < 16u; ++k) if (m->u8(m->ctx, a + k) != m->u8(m->ctx, a + k + FP_DELTA)) same = 0;
            o = nd_num(o, e, a, 16, 8); o = nd_put(o, e, " "); o = fp_hex(o, e, m, a, 16); o = nd_put(o, e, " f=");
            o = same ? nd_put(o, e, "same") : fp_hex(o, e, m, a + FP_DELTA, 16);
            o = nd_put(o, e, "\n");
        }
    }
    o = nd_put(o, e, "END\n"); *o = 0; return (unsigned)(o - buf);
}
#endif
