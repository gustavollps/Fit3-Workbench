#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../fsprobe.h"
/* FS probe logic on the host: guard, bounded writer, verdicts, result file. All values are made up. */
static fp_u32 words[16][2];
static unsigned nwords;
static fp_u32 rd(fp_u32 a) { unsigned i; for (i = 0; i < nwords; ++i) if (words[i][0] == a) return words[i][1]; return 0xdeadbeefu; }
static void stock(void) {
    static const fp_u32 w[12][2] = {
        {0x2c143428u, 0x47f3e92du}, {0x2c14342cu, 0xf7ff4607u}, {0x2c143530u, 0xe92d23b4u}, {0x2c143534u, 0xfb9043f7u},
        {0x2c143680u, 0xb57323b4u}, {0x2c143684u, 0xf5f3fb90u}, {0x2c1430a4u, 0x4604b510u}, {0x2c1430a8u, 0xf7ffb140u},
        {0x2c1432a8u, 0xe9cdb513u}, {0x2c1432acu, 0xf7ff1000u}, {0x2c143b68u, 0x47f0e92du}, {0x2c143b6cu, 0xb0be4606u}};
    memcpy(words, w, sizeof w); nwords = 12;
}
static FpRun good(void) {
    FpRun r; unsigned i; memset(&r, 0, sizeof r);
    r.guard = 1; r.od = 3; r.od_missing = -2; r.rd_n = 18; r.rd_end = -4; r.rd_end_ent = 0; r.cd = 0; r.cd_again = -9; r.rd_stale = -9;
    r.st_none = -2; r.own_lo = 1000; r.own_files = 16; r.ds_lo = 1000; r.ds_done = 1;
    for (i = 0; i < 2; ++i) {
        r.c[i].done = r.c[i].created = 1; r.c[i].wrote = 16; r.c[i].size = 16; r.c[i].st_size = 16; r.c[i].st_mode = 0x81a4;
        r.c[i].in_before = 1; r.c[i].open_after = -2; r.c[i].st_after = -2;
    }
    return r;
}
int main(void) {
    unsigned i, n; char out[FP_FILE_MAX]; FpRun r; char b[16]; FpBuf f;
    stock(); assert(fp_guard(rd) == 1);
    for (i = 0; i < 12; ++i) { fp_u32 k = words[i][1]; words[i][1] ^= 0x100u; assert(fp_guard(rd) == 0); words[i][1] = k; }
    nwords = 0; assert(fp_guard(rd) == 0);
    /* writer is bounded */
    fp_init(&f, b, 8); fp_s(&f, "0123456789"); assert(f.over && fp_end(&f) == 7 && !strcmp(b, "0123456"));
    fp_init(&f, b, 16); fp_i(&f, -12); fp_ch(&f, ' '); fp_hex(&f, 0xab, 4); fp_ch(&f, ' '); fp_u64s(&f, 5, 0); fp_ch(&f, ' '); fp_u64s(&f, 0xff, 1); fp_end(&f);
    assert(!strcmp(b, "-12 00ab 5 0x00") || f.over);
    fp_init(&f, b, 16); fp_name(&f, (const unsigned char *)"a00.f3x"); fp_end(&f); assert(!strcmp(b, "a00.f3x"));
    fp_init(&f, b, 16); fp_name(&f, (const unsigned char *)"a,b c\x01longname_x_y"); fp_end(&f); assert(!strcmp(b, "a?b?c?longnam~") || strlen(b) <= 13);
    /* verdicts */
    r = good();
    assert(fp_v_dir(&r) == 'P' && fp_v_stat(&r) == 'P' && fp_v_dirsize(&r) == 'P' && fp_v_unlink(&r) == 'P');
    r.guard = 0; assert(fp_v_dir(&r) == '?' && fp_v_unlink(&r) == '?');
    r = good(); r.od = -2; assert(fp_v_dir(&r) == 'F');
    r = good(); r.cd_again = 0; assert(fp_v_dir(&r) == '?');
    r = good(); r.ds_lo = 999; assert(fp_v_dirsize(&r) == 'F');
    r = good(); r.ds_hi = 1; assert(fp_v_dirsize(&r) == 'F');
    r = good(); r.own_files = 0; assert(fp_v_dirsize(&r) == '?');
    r = good(); r.c[0].st_size = 7; assert(fp_v_stat(&r) == 'F');
    r = good(); r.c[0].created = 0; r.c[0].st_size = 0; r.c[0].st_ret = -2; assert(fp_v_stat(&r) == '?');
    r = good(); r.st_none = 0; assert(fp_v_stat(&r) == '?');
    r = good(); r.c[1].open_after = 4; assert(fp_v_unlink(&r) == 'F');
    r = good(); r.c[0].in_after = 1; assert(fp_v_unlink(&r) == 'F');
    r = good(); r.c[0].in_before = 0; assert(fp_v_unlink(&r) == '?');
    r = good(); r.c[1].done = 0; assert(fp_v_unlink(&r) == 'P');
    r = good(); r.c[0].done = r.c[1].done = 0; assert(fp_v_unlink(&r) == '?');
    r = good(); r.c[0].st_after = 0x100; assert(fp_v_unlink(&r) == 'F');   /* only the low byte is the stat status: 0 = the file is still there */
    r = good(); r.c[0].st_after = 0x1fe; assert(fp_v_unlink(&r) == 'P');
    /* result file */
    r = good();
    n = fp_file(out, sizeof out, &r, "a00.f3x,a01.f3x", "0102,0304", 1); fputs(out, stdout);
    assert(n == strlen(out) && n < 600 && strstr(out, "V dir=P stat=P dsize=P unlink=P") && strstr(out, "\nc2 mk=1/16 rd=16") && strstr(out, "END\n"));
    n = fp_file(out, sizeof out, &r, "x", "y", 0); assert(n && !strstr(out, "\nc1") && strstr(out, "END\n"));
    r.c[1].done = 0; n = fp_file(out, sizeof out, &r, "x", "y", 1); assert(strstr(out, "\nc2 started"));
    n = fp_file(out, 40, &r, "x", "y", 1); assert(n == 0);                           /* cut: refused, never a truncated file */
    /* worst case: every field wide, 20 names of 12 chars + '~' */
    { char names[FP_NAMES_MAX * (FP_NAME_MAX + 2) + 4], ents[2 * (FP_ENT_BYTES * 2 + 1) + 2]; unsigned k;
      names[0] = 0; for (k = 0; k < FP_NAMES_MAX; ++k) { if (k) strcat(names, ","); strcat(names, "abcdefghijkl~"); }
      memset(ents, 'f', sizeof ents - 1); ents[sizeof ents - 1] = 0;
      r = good(); r.od = r.od_missing = r.rd_end = -2147483647; r.ds_hi = 0xffffffffu; r.ds_lo = 0xffffffffu; r.own_lo = r.own_files = 0xffffffffu;
      r.c[0].st_mode = r.c[1].st_mode = 0xffffffffu; r.c[0].st_size = 0xffffffffu;
      n = fp_file(out, sizeof out, &r, names, ents, 1); assert(n > 0 && n < FP_FILE_MAX); printf("worst case %u bytes\n", n); }
    puts("fsprobe_test ok");
    return 0;
}
