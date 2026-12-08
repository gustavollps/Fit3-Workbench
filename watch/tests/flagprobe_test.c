#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../flagprobe.h"
/* Flag probe logic over two fake arenas: RAM around the Sitronix buffer and the flash it is copied from. Host arithmetic only: no value here is a band reading. */
#define RBASE 0x200e7700u
#define RSIZE 0x10000u                 /* covers 0x200e7700..0x200f7700 (window + dumps + 16 bytes after) */
static hc_u8 ram[RSIZE], flash[RSIZE];
static unsigned reads_outside;
static hc_u8 rd8(void *c, hc_u32 a) {
    (void)c;
    if (a >= RBASE && a < RBASE + RSIZE) return ram[a - RBASE];
    if (a >= RBASE + FP_DELTA && a < RBASE + FP_DELTA + RSIZE) return flash[a - RBASE - FP_DELTA];
    reads_outside++; return 0xee;
}
static hc_u32 fnv(const hc_u8 *p, unsigned n) { hc_u32 h = 0x811c9dc5u; while (n--) h = (h ^ *p++) * 0x01000193u; return h; }
int main(void) {
    static char out[FP_REPORT_MAX + 8]; FpMem m; FpReport r; unsigned i, n; hc_u32 win = FP_WIN_END - FP_WIN_RAM;
    m.u8 = rd8; m.ctx = 0;
    /* the address map of the reset copy (0x2c08005c: src 0x2c3a03a4, 0x2c080060: dst 0x200e7688) */
    assert(0x2c3a03a4u - 0x200e7688u == FP_DELTA && FP_WIN_RAM + FP_DELTA == 0x2c3a0520u && FP_WIN_END + FP_DELTA == 0x2c3af920u);
    assert(FP_TAIL_RAM + FP_DELTA == 0x2c3af810u && FP_CAND_A + FP_DELTA == 0x2c3af900u && FP_CAND_B + FP_DELTA == 0x2c3aedfcu && 0x2c3aee00u - FP_DELTA == 0x200f60e4u);
    assert(win == 0xf400u && FP_CAND_A >= FP_TAIL_RAM && FP_CAND_A + 4u <= FP_WIN_END && (FP_CAND_A & 3u) == 0 && (FP_CAND_B & 3u) == 0);
    /* identical copy with a loader-like pattern and zeros elsewhere: no difference, both hashes equal */
    for (i = 0; i < RSIZE; ++i) ram[i] = flash[i] = (hc_u8)(i < 0x5000u ? i * 7u + 3u : 0u);
    memset(&r, 0, sizeof r); fp_scan(&m, &r);
    assert(r.diffs == 0 && r.tail_diffs == 0 && r.ndiff == 0 && r.fnv_ram == r.fnv_flash && r.fnv_ram == fnv(flash + (FP_WIN_RAM - RBASE), win));
    assert(r.cand_a == 0 && r.cand_a_flash == 0 && reads_outside == 0);
    n = fp_format(out, &m, &r);
    assert(n == strlen(out) && n < FP_REPORT_MAX && reads_outside == 0);
    assert(!strncmp(out, "FLAGPROBE1 tick=0 control=0\n", 28) && strstr(out, "\nwin diff=0 fnv ram=") && strstr(out, "\ntail 200f6af4..200f6c04 diff=0\n") && !strstr(out, "diff@"));
    assert(strstr(out, "map ram=flash-0c2b8d1c win ram 200e7804..200f6c04 = flash 2c3a0520..2c3af920\n"));
    assert(strstr(out, "\ncandA 200f6be4=00000000 flash=00000000\n") && strstr(out, "\ndump 3\n200f6bd4 ") && !strcmp(out + n - 4, "END\n"));
    { unsigned c = 0; const char *s = out; while ((s = strstr(s, " f=same\n"))) { c++; s++; } assert(c == 16); }
    /* little-endian word, unaligned-safe byte reads */
    ram[FP_CAND_B - RBASE] = 0x41; ram[FP_CAND_B - RBASE + 3] = 0x50; flash[FP_CAND_B - RBASE] = 0x41; flash[FP_CAND_B - RBASE + 3] = 0x50;
    fp_scan(&m, &r); assert(r.cand_b == 0x50000041u && r.cand_b_flash == 0x50000041u && r.diffs == 0);
    /* one write inside the tail (what an armed flag would look like) and one in the loader part */
    ram[FP_CAND_A - RBASE] = 0x5a; ram[FP_WIN_RAM - RBASE + 4] ^= 0xff;
    fp_scan(&m, &r);
    assert(r.diffs == 2 && r.tail_diffs == 1 && r.ndiff == 2 && r.diff_at[0] == FP_WIN_RAM + 4 && r.diff_at[1] == FP_CAND_A && r.diff_ram[1] == 0x5a && r.diff_flash[1] == 0);
    assert(r.cand_a == 0x5au && r.cand_a_flash == 0 && r.fnv_ram != r.fnv_flash);
    n = fp_format(out, &m, &r);
    assert(strstr(out, "\nwin diff=2 ") && strstr(out, "\ntail 200f6af4..200f6c04 diff=1\n") && strstr(out, "\ndiff@200f6be4 r=5a f=00\n") && strstr(out, "\ncandA 200f6be4=0000005a flash=00000000\n"));
    assert(strstr(out, "\n200f6be4 5a000000000000000000000000000000 f=00000000000000000000000000000000\n"));
    /* a difference AFTER the buffer (firmware variable 0x200f6c04) is shown in dump 3 but not counted */
    ram[FP_WIN_END - RBASE] = 0x11; fp_scan(&m, &r); n = fp_format(out, &m, &r);
    assert(r.diffs == 2 && strstr(out, "\n200f6c04 11"));
    /* many differences: at most FP_DIFF_MAX listed, all counted, report still bounded */
    for (i = 0; i < win; ++i) ram[FP_WIN_RAM - RBASE + i] = (hc_u8)~flash[FP_WIN_RAM - RBASE + i];
    fp_scan(&m, &r); n = fp_format(out, &m, &r);
    assert(r.diffs == win && r.tail_diffs == FP_WIN_END - FP_TAIL_RAM && r.ndiff == FP_DIFF_MAX && n < FP_REPORT_MAX && n == strlen(out) && !strcmp(out + n - 4, "END\n"));
    r.tick = 0xffffffffu; r.control = 0xffffffffu; n = fp_format(out, &m, &r); assert(n < FP_REPORT_MAX && !strncmp(out, "FLAGPROBE1 tick=4294967295 control=ffffffff\n", 44));
    assert(reads_outside == 0);
    printf("flagprobe_test ok (report %u bytes worst case)\n", n);
    return 0;
}
