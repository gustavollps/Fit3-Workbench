#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../armflag.h"
#include "../mappin.h"
#include "../flagprobe.h"
/* Flag arm test logic (armflag.h): the shared constants against the reset-copy map of flagprobe.h, the state words, the log line format and its bounds. Host arithmetic only: no value here is a band reading. */
static const char *last_line(const TtLog *l) {
    unsigned i = l->len - 1;
    while (i > 0 && l->buf[i - 1] != '\n') --i;
    return l->buf + i;
}
static const hc_u32 sig_addr[] = { 0x2c1da7b4, 0x2c1da7b8, 0x2c3aefb0, 0x2c3aefb4, 0x2c3af1c8, 0x2c3af1cc, ARM_FLAG_FLASH, 0x2c08005c, 0x2c080060, 0x2c080064 };
static const hc_u32 sig_value[] = { 0xf1d40000, 0x0000bbfb, 0x681b4b85, 0x42934a85, ARM_FLAG_ADDR, ARM_MAGIC, 0, 0x2c3a03a4, 0x200e7688, 0x200fe2dc };
static unsigned writes, corrupt;
static hc_u32 sig_read(hc_u32 addr) { unsigned i; for (i = 0; i < sizeof sig_addr / sizeof *sig_addr; i++) if (sig_addr[i] == addr) return sig_value[i] ^ (corrupt == i + 1u ? 0xffffffffu : 0u); assert(0); return 0; }
static void sig_write(hc_u32 addr, hc_u32 value) { assert(addr == ARM_FLAG_ADDR && value == (hc_u32)ARM_MAGIC); writes++; }
int main(void) {
    static TtLog g; static char copy[TT_BUF]; unsigned i, n; hc_u32 num;
    assert(mpi_arm(sig_read, sig_write) && writes == 1u);
    for (corrupt = 1; corrupt <= sizeof sig_addr / sizeof *sig_addr; corrupt++) {
        writes = 0; assert(!mpi_arm(sig_read, sig_write) && !writes);
    }
    /* constants: candidate A of docs/arming-flag.md, aligned, inside the reserved tail after the pin block, reset-copied from the flash word 0x2c3af900 */
    assert(ARM_FLAG_ADDR == FP_CAND_A && ARM_FLAG_ADDR + FP_DELTA == ARM_FLAG_FLASH && ARM_FLAG_FLASH == 0x2c3af900u && (ARM_FLAG_ADDR & 3u) == 0);
    assert(ARM_FLAG_ADDR >= FP_TAIL_RAM && ARM_FLAG_ADDR + 4u <= FP_WIN_END);
    assert((hc_u32)ARM_MAGIC == 0xf17a5eedu && (hc_u32)ARM_MAGIC != 0u && (hc_u32)ARM_MAGIC != 0xffffffffu);
    assert(TT_BUF == 4096u && sizeof g.buf == 4096u && TT_MAX_LINES == 60u);
    /* states */
    assert(!strcmp(fa_state(0), "NOT written yet") && !strcmp(fa_state(0xf17a5eedu), "ARMED"));
    assert(!strcmp(fa_state(0xf17a5eecu), "OTHER value") && !strcmp(fa_state(0xffffffffu), "OTHER value") && !strcmp(fa_state(0x5au), "OTHER value"));
    /* lines */
    tt_init(&g);
    num = fa_add(&g, 5000, FA_OPEN, 0);
    assert(num == 1 && !strcmp(g.buf, "1 5000 app opened flag=00000000 NOT written yet\n"));
    num = fa_add(&g, 6200, FA_ARM, 0xf17a5eedu);
    assert(num == 2 && !strcmp(last_line(&g), "2 6200 arm stored=f17a5eed readback=f17a5eed ARMED\n"));
    fa_add(&g, 7000, FA_ARM, 0x1234u);
    assert(!strcmp(last_line(&g), "3 7000 arm stored=f17a5eed readback=00001234 OTHER value\n"));
    fa_add(&g, 8000, FA_OPEN, 0xf17a5eedu);
    assert(!strcmp(last_line(&g), "4 8000 app opened flag=f17a5eed ARMED\n") && g.lines == 4);
    /* longest possible line fits FA_LINE_MAX, newline kept */
    tt_init(&g); g.next = 4294967295u; fa_add(&g, 4294967295u, FA_ARM, 0xfffffffeu);
    assert(!strcmp(g.buf, "4294967295 4294967295 arm stored=f17a5eed readback=fffffffe OTHER value\n") && g.len <= FA_LINE_MAX);
    /* re-open: file adopted, old lines kept, counter continues */
    tt_init(&g); fa_add(&g, 100, FA_OPEN, 0); fa_add(&g, 1000, FA_ARM, 0xf17a5eedu);
    memcpy(copy, g.buf, g.len); n = g.len;
    tt_load(&g, copy, n); fa_add(&g, 50, FA_OPEN, 0);
    assert(g.lines == 3 && !strncmp(g.buf, copy, n) && !strcmp(last_line(&g), "3 50 app opened flag=00000000 NOT written yet\n"));
    /* bounded: the newest 60 lines, under TT_BUF bytes, consecutive numbers */
    for (i = 0; i < 200; ++i) fa_add(&g, 10000u * i, (i & 1) ? FA_ARM : FA_OPEN, (i & 1) ? 0xf17a5eedu : 0u);
    assert(g.lines == 60 && g.len < TT_BUF && g.buf[g.len - 1] == '\n' && g.next == 204);
    { unsigned c = 0; for (i = 0; i < g.len; ++i) c += g.buf[i] == '\n'; assert(c == 60); }
    assert(!strncmp(g.buf, "144 ", 4) && !strncmp(last_line(&g), "203 ", 4));
    /* worst-case long lines: the byte bound drops older lines, never overflows */
    for (i = 0; i < 100; ++i) { g.next = 4000000000u; fa_add(&g, 4000000000u, FA_ARM, 0x12345678u); }
    assert(g.len <= TT_BUF && g.lines <= 60 && g.buf[g.len - 1] == '\n');
    printf("flagarm_test ok (flag %08x magic %08x, %u lines %u bytes)\n", (unsigned)ARM_FLAG_ADDR, (unsigned)ARM_MAGIC, g.lines, g.len);
    return 0;
}
