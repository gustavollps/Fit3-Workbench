/* Host test of mappos.h: the record the companion writes (android MapPos codec, same layout) and the reads the band must refuse. */
#include <assert.h>
#include <string.h>
#include "../mappos.h"

static void rec(md_u8 *b, md_u32 seq, int x, int y, md_u32 pct, md_u32 rem) {
    md_u32 v[6]; int i; memset(b, 0, 28); memcpy(b, "POS3", 4);
    v[0] = seq; v[1] = (md_u32)x; v[2] = (md_u32)y; v[3] = pct; v[4] = rem; (void)v[5];
    for (i = 0; i < 3; i++) { b[4 + 4*i] = (md_u8)v[i]; b[5 + 4*i] = (md_u8)(v[i] >> 8); b[6 + 4*i] = (md_u8)(v[i] >> 16); b[7 + 4*i] = (md_u8)(v[i] >> 24); }
    b[16] = (md_u8)pct; b[17] = (md_u8)(pct >> 8); b[18] = b[19] = 0;
    b[20] = (md_u8)rem; b[21] = (md_u8)(rem >> 8); b[22] = (md_u8)(rem >> 16); b[23] = (md_u8)(rem >> 24);
}
int main(void) {
    md_u8 b[29]; MpFix f; md_u32 n;
    rec(b, 7, -1234, 5678, 42, 3100);
    assert(mp_parse(b, 28, &f) && f.seq == 7 && f.x16 == -1234 && f.y16 == 5678 && f.has_progress && f.percent == 42 && f.remaining_m == 3100);
    assert(f.accuracy_m == 0);                         /* unknown accuracy */
    b[18] = 0x34; b[19] = 0x12; assert(mp_parse(b, 28, &f) && f.accuracy_m == 0x1234);
    b[18] = b[19] = 255; assert(mp_parse(b, 28, &f) && f.accuracy_m == 65535);
    rec(b, 8, 10, 20, 0xFFFF, 0xFFFFFFFFu);
    assert(mp_parse(b, 28, &f) && !f.has_progress && f.x16 == 10);
    rec(b, 9, 10, 20, 50, 0xFFFFFFFFu); assert(mp_parse(b, 28, &f) && !f.has_progress);       /* one missing half: no progress */
    rec(b, 9, 10, 20, 0xFFFF, 900); assert(mp_parse(b, 28, &f) && !f.has_progress);
    rec(b, 9, 10, 20, 101, 900); assert(mp_parse(b, 28, &f) && !f.has_progress);
    rec(b, 9, 10, 20, 100, 0); assert(mp_parse(b, 28, &f) && f.has_progress && f.percent == 100);
    for (n = 0; n < 28; n++) { rec(b, 1, 1, 1, 1, 1); assert(!mp_parse(b, n, &f)); }        /* every short read, including the empty file */
    rec(b, 1, 1, 1, 1, 1); b[0] = 'X'; assert(!mp_parse(b, 28, &f));
    rec(b, 1, 16000001, 0, 1, 1); assert(!mp_parse(b, 28, &f));
    rec(b, 1, 0, -16000001, 1, 1); assert(!mp_parse(b, 28, &f));
    rec(b, 1, 16000000, -16000000, 1, 1); assert(mp_parse(b, 28, &f));
    memcpy(b, "POS3", 4); memset(b + 4, 0, 20); assert(mp_parse(b, 28, &f) && f.seq == 0 && f.x16 == 0);   /* zero seq is a record; the app compares sequences */
    memcpy(b, "POS3", 4); b[24]=0x78; b[25]=0x56; b[26]=0x34; b[27]=0x12;
    assert(!mp_parse(b, 24, &f) && !mp_parse(b, 27, &f));
    assert(mp_parse(b, 28, &f) && f.map_crc==0x12345678u);
    b[3]='2'; assert(!mp_parse(b,24,&f) && !mp_parse(b,28,&f));
    b[3]='3'; assert(!mp_parse(b,29,&f));
    return 0;
}
