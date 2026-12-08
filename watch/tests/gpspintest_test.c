#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../gpspintest.h"
/* The C model of the patch's predicate over a fake RAM arena at 0x20100000 (the real list head 0x20109d80 is inside), and the report text. The assembly itself runs only on the band / in the emulator. */
#define BASE 0x20100000u
#define SIZE 0x100000u
#define HEADADDR GP_LIST
#define PBASE 0x3cd30000u          /* PSRAM arena: the real nodes seen on the band lie at 0x3cd30bf8.. */
#define PSIZE 0x10000u
static hc_u8 ram[SIZE], pram[PSIZE];
static hc_u8 *at(hc_u32 a) {
    if (a >= BASE && a < BASE + SIZE) return ram + (a - BASE);
    assert(a >= PBASE && a < PBASE + PSIZE); return pram + (a - PBASE);
}
static hc_u32 rd32(void *c, hc_u32 a) { (void)c; assert((a & 3u) == 0); at(a + 3); return nt_u32(at(a)); }
static hc_u8 rd8(void *c, hc_u32 a) { (void)c; return *at(a); }
static void w32(hc_u32 a, hc_u32 v) { hc_u8 *p = at(a); p[0] = (hc_u8)v; p[1] = (hc_u8)(v >> 8); p[2] = (hc_u8)(v >> 16); p[3] = (hc_u8)(v >> 24); }
static hc_u32 top, ptop; static int use_psram;
static hc_u32 mkrec(unsigned type, const char *pkg, const char *title, const char *text) {
    hc_u32 r; hc_u8 *b;
    if (use_psram) { r = ptop; ptop += 0x600; } else { r = top; top += 0x600; }
    b = at(r); memset(b, 0, 0x600);
    b[0] = (hc_u8)type; b[1] = 1;
    strcpy((char *)b + NT_OFF_PKG, pkg); strcpy((char *)b + NT_OFF_TITLE, title); strcpy((char *)b + NT_OFF_TEXT, text); return r;
}
static void reset(void) { memset(ram, 0, SIZE); memset(pram, 0, PSIZE); top = BASE + 0x10000; ptop = PBASE + 0x100; }
/* groups: each head record with its members (arrays of records) */
static void list(hc_u32 *heads, unsigned n, hc_u32 (*members)[4], unsigned *mcount) {
    unsigned i, j;
    for (i = 0; i < n; ++i) {
        hc_u32 h = heads[i];
        w32(h + GP_OFF_COUNT, mcount[i]); w32(h + GP_OFF_FIRST, mcount[i] ? members[i][0] + 0x568 : 0);
        for (j = 0; j < mcount[i]; ++j) { hc_u32 m = members[i][j]; w32(m + 0x568 + 8, members[i][(j + 1) % mcount[i]] + 0x568); w32(m + 0x568 + 0x10, m); }
        w32(h + 0x568 + 8, heads[(i + 1) % n] + 0x568); w32(h + 0x568 + 0x10, h);
    }
    w32(HEADADDR + 4, n); w32(HEADADDR + 0x14, n ? heads[0] + 0x568 : 0);
}
static GpMem M = { rd32, rd8, 0 };
static int run(GpWalk *w) { return gp_walk(&M, w); }
int main(void) {
    GpWalk w; hc_u32 h[4], mem[4][4]; unsigned mc[4], i; char buf[GP_REPORT_MAX + 8]; GpReport r;
    /* empty store */
    reset(); assert(!run(&w) && w.groups == 0 && w.bad == 0);
    /* Home record only, then Home + GPS group, then GPS as a member of the Home group */
    h[0] = mkrec(0x23, "dev.fit3.home", "Fit 3 Companion", "Band link ready"); mem[0][0] = mkrec(0x23, "dev.fit3.home", "Fit 3 Companion", "x"); mc[0] = 1;
    list(h, 1, mem, mc); assert(!run(&w) && w.groups == 1 && w.members == 1);
    h[1] = mkrec(0x23, "dev.fit3.home", "GPS transmitting", "x"); mem[1][0] = mkrec(0x23, "dev.fit3.home", "GPS transmitting", "GPS transmitting"); mc[1] = 1;
    list(h, 2, mem, mc); assert(run(&w) && w.groups == 2 && w.members == 2 && w.matches == 2);
    mem[0][1] = mkrec(0x23, "dev.fit3.home", "t", "GPS x"); mc[0] = 2; list(h, 1, mem, mc); assert(run(&w) && w.matches == 1 && w.members == 2);
    /* the cases of capture_gps_pin.py: other app, wrong type, lowercase, text only, unterminated */
    h[0] = mkrec(0x23, "com.other.chat", "GPS tracker", "GPS lost"); mc[0] = 0; list(h, 1, mem, mc); assert(!run(&w));
    h[0] = mkrec(0x11, "dev.fit3.home", "GPS transmitting", "x"); list(h, 1, mem, mc); assert(!run(&w));
    h[0] = mkrec(0x26, "dev.fit3.home", "GPS transmitting", "x"); list(h, 1, mem, mc); assert(!run(&w));
    h[0] = mkrec(0x1b, "dev.fit3.home", "GPS transmitting", "x"); list(h, 1, mem, mc); assert(!run(&w));
    h[0] = mkrec(0x23, "dev.fit3.home", "gps transmitting", "gps"); list(h, 1, mem, mc); assert(!run(&w));
    h[0] = mkrec(0x23, "dev.fit3.home", "Fit", "GPS on"); list(h, 1, mem, mc); assert(run(&w));
    h[0] = mkrec(0x23, "dev.fit3.home", "GPS", "x"); list(h, 1, mem, mc); assert(!run(&w));          /* "GPS" + NUL: no trailing blank */
    h[0] = mkrec(0x23, "dev.fit3.hxme", "GPS x", "GPS x"); list(h, 1, mem, mc); assert(!run(&w));
    h[0] = mkrec(0x23, "dev.fit3.homeX", "GPS x", "x"); list(h, 1, mem, mc); assert(run(&w));         /* documented prefix match */
    for (i = 0; i < 0x600; ++i) { at(h[0])[i] = 'A'; }
    list(h, 1, mem, mc); assert(!run(&w));
    /* hostile store: the model and the assembly must give "no pin" and stay inside the arena */
    h[0] = mkrec(0x23, "dev.fit3.home", "GPS x", "x"); mc[0] = 0; list(h, 1, mem, mc);
    w32(HEADADDR + 4, 0xffffffffu); assert(run(&w) && w.groups == 64);                                  /* ring of one group: capped at 64 groups, still finds it */
    h[0] = mkrec(0x23, "dev.fit3.home", "Fit", "x"); list(h, 1, mem, mc); w32(HEADADDR + 4, 0x7fffffffu); assert(!run(&w) && w.groups == 64);
    w32(HEADADDR + 0x14, 0); assert(!run(&w) && w.bad == 1 && w.groups == 0);
    w32(HEADADDR + 0x14, 0xdeadbeefu); assert(!run(&w) && w.bad == 1);
    w32(HEADADDR + 0x14, h[0] + 0x568 + 2); assert(!run(&w) && w.bad == 1);                              /* unaligned */
    w32(HEADADDR + 0x14, 0x2c100000u); assert(!run(&w) && w.bad == 1);                                    /* flash */
    list(h, 1, mem, mc); w32(HEADADDR + 4, 3); w32(h[0] + 0x568 + 0x10, 0); assert(!run(&w) && w.bad == 3 && w.groups == 0);   /* NULL record pointer, skipped */
    list(h, 1, mem, mc); w32(h[0] + GP_OFF_COUNT, 0xffffffffu); mem[0][0] = mkrec(0x23, "dev.fit3.home", "t", "t"); w32(h[0] + GP_OFF_FIRST, mem[0][0] + 0x568);
    w32(mem[0][0] + 0x568 + 8, mem[0][0] + 0x568); w32(mem[0][0] + 0x568 + 0x10, mem[0][0]); assert(!run(&w) && w.members == 16);   /* self-looping member node: 16 visits */
    w32(h[0] + GP_OFF_FIRST, 0x40000000u); assert(!run(&w) && w.members == 0 && w.bad == 1);
    /* real regions: SRAM [0x20000000,0x20140000), PSRAM [0x3c000000,0x3cf23820), 4-aligned only */
    assert(gp_ptr_ok(0x20000000u) && gp_ptr_ok(0x2013fffcu) && gp_ptr_ok(0x20109d80u) && gp_ptr_ok(0x3c000000u) && gp_ptr_ok(0x3cd30bf8u) && gp_ptr_ok(0x3cf2381cu));
    assert(!gp_ptr_ok(0x20140000u) && !gp_ptr_ok(0x1ffffffcu) && !gp_ptr_ok(0x2013fffeu) && !gp_ptr_ok(0x3bfffffcu) && !gp_ptr_ok(0x3cf23820u) && !gp_ptr_ok(0x3cf23824u) && !gp_ptr_ok(0x3cffb840u));
    assert(!gp_ptr_ok(0) && !gp_ptr_ok(0x2c100000u) && !gp_ptr_ok(0x2bfffffcu) && !gp_ptr_ok(0x40000000u) && !gp_ptr_ok(0x38000000u) && !gp_ptr_ok(0x38f23820u) && !gp_ptr_ok(0xa5a5a5a5u) && !gp_ptr_ok(0xdeadbeefu));
    assert(!gp_ptr_ok(0x20800000u) && !gp_ptr_ok(0x24000000u) && !gp_ptr_ok(0x3d000000u) && !gp_ptr_ok(0x3cd30bf9u) && !gp_ptr_ok(0x3cd30bfau) && !gp_ptr_ok(0x40000000u) && !gp_ptr_ok(0xffffffffu));
    /* the layout seen on the band: list head in SRAM, nodes and records in PSRAM */
    reset(); use_psram = 1;
    h[0] = mkrec(0x23, "dev.fit3.home", "Fit 3 Companion", "Band link ready"); mc[0] = 0; list(h, 1, mem, mc); assert(!run(&w) && w.groups == 1 && w.bad == 0 && w.members == 0);
    h[1] = mkrec(0x23, "dev.fit3.home", "GPS transmitting", "x"); mem[1][0] = mkrec(0x23, "dev.fit3.home", "GPS transmitting", "GPS transmitting"); mc[1] = 1;
    list(h, 2, mem, mc); assert(run(&w) && w.groups == 2 && w.members == 1 && w.matches == 2 && w.bad == 0);
    use_psram = 0; mem[0][0] = mkrec(0x23, "dev.fit3.home", "t", "GPS x"); mc[0] = 1; list(h, 1, mem, mc); assert(run(&w) && w.bad == 0);   /* SRAM member in a PSRAM group: union */
    use_psram = 1;
    w32(HEADADDR + 0x14, 0x3cf23820u); assert(!run(&w) && w.bad == 1);                                   /* just past PSRAM span */
    w32(HEADADDR + 0x14, 0x20140000u); assert(!run(&w) && w.bad == 1);                                   /* just past SRAM */
    w32(HEADADDR + 0x14, 0x3bfffffcu); assert(!run(&w) && w.bad == 1);
    w32(HEADADDR + 0x14, 0x38d30bf8u); assert(!run(&w) && w.bad == 1);                                   /* uncached alias, not a heap pointer */
    use_psram = 0; reset();
    /* report */
    memset(&r, 0, sizeof r); r.stage = 3; r.asm_res = 1; r.model_res = 1; r.scan_pins = 1; r.raw_groups = 3; r.raw_members = 5; r.nt_groups = 3; r.nt_recs = 5; r.ours = 2;
    r.bad_kind = 2; r.bad_val = 0x1234; r.mem[0][0] = 0; r.mem[1][0] = 0x5a5a5a5au; r.mem[1][4] = 0x20109da0u; r.mem[1][7] = 0x20000001u; r.node = 0x20109da0u; r.node_ok = 1; r.nw[0] = 0x5a5a5a5au; r.nw[1] = 0x20109d8cu; r.nw[2] = 0x20200000u; r.rec = 0x20200000u; r.rec_ok = 1; r.rw[0] = 0x23; r.rw[1] = 2; r.rw[2] = 0x20200568u;
    r.pin_made = 1; r.cls = 0x2c388b94u; r.flags = 1; r.x1 = 5; r.y1 = 158; r.x2 = 28; r.y2 = 181; r.src_ok = 1; r.vis = 1;
    assert(gp_format(buf, &r) == strlen(buf));
    puts(buf);
    assert(!strcmp(buf, "GPSPIN1 stage=3\npred asm=1 model=1 scan_pins=1\nraw g=3 m=5 bad=0 | nt g=3 n=5 ours=2\npin made=1 cls=2c388b94 flags=00000001 xy=5,158 wh=24,24 src=ok vis=1 force=0\nwalk bad_kind=2 bad_val=00001234\nmem pre  00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000\nmem post 5a5a5a5a 00000000 00000000 00000000 20109da0 00000000 00000000 20000001\n  (d80 d84 d88 d90 d94 d98 d9c 7b24)\nnode 20109da0 w0=5a5a5a5a w8=20109d8c w10=20200000\nrec  20200000 b0=23 c588=00000002 c598=20200568\nEND\n"));
    r.src_ok = 0; r.force = 1; assert(strstr((gp_format(buf, &r), buf), "src=BAD") && strstr(buf, "force=1") && strlen(buf) < GP_REPORT_MAX);
    r.node_ok = r.rec_ok = 0; r.node = 0; r.rec = 0; gp_format(buf, &r); assert(strstr(buf, "rejected by gp_ptr_ok") && strstr(buf, "not read"));
    /* first bad pointer is reported, later ones do not overwrite it */
    reset(); w32(HEADADDR + 4, 2); w32(HEADADDR + 0x14, 0xdeadbeefu); assert(!run(&w) && w.badk == 1 && w.badv == 0xdeadbeefu);
    /* gp_dump_node never reads through a rejected pointer */
    memset(&r, 0, sizeof r); r.mem[1][4] = 0xdeadbeefu; gp_dump_node(&M, &r); assert(!r.node_ok && !r.rec_ok);
    reset(); h[0] = mkrec(0x23, "dev.fit3.home", "GPS x", "x"); mc[0] = 0; list(h, 1, mem, mc); gp_dump(&M, r.mem[1]); gp_dump_node(&M, &r); assert(r.node_ok && r.rec_ok && r.rec == h[0] && r.rw[0] == 0x23 && r.rw[1] == 0);
    puts("gpspintest ok");
    return 0;
}
