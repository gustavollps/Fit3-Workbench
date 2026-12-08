#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../gpspinchk.h"
#include "../gpspintest.h"
/* GPS pin check logic over two fake arenas: SRAM around FACE_PTR and a PSRAM block where the fake LVGL objects live. Host arithmetic only: no value here is a band reading.
   Every read outside the arenas is counted (hostile pointers are chosen outside them), and every read inside [hostile, hostile + 0x60) is counted too, so a dereference of a rejected value fails. */
#define SBASE 0x20116000u
#define SSIZE 0x1000u
#define PBASE 0x3c400000u
#define PSIZE 0x10000u
static hc_u8 sram[SSIZE], pram[PSIZE];
static unsigned outside, reads, forbidden; static hc_u32 bad_lo = 1, bad_hi = 0;
static hc_u8 *at(hc_u32 a) {
    if (a >= SBASE && a + 4u <= SBASE + SSIZE) return sram + (a - SBASE);
    if (a >= PBASE && a + 4u <= PBASE + PSIZE) return pram + (a - PBASE);
    return 0;
}
static hc_u32 rd32(void *c, hc_u32 a) {
    hc_u8 *p = at(a); (void)c; reads++;
    if (a >= bad_lo && a < bad_hi) forbidden++;
    if (!p) { outside++; return 0xeeeeeeeeu; }
    return (hc_u32)p[0] | (hc_u32)p[1] << 8 | (hc_u32)p[2] << 16 | (hc_u32)p[3] << 24;
}
static void w32(hc_u32 a, hc_u32 v) { hc_u8 *p = at(a); assert(p); p[0] = (hc_u8)v; p[1] = (hc_u8)(v >> 8); p[2] = (hc_u8)(v >> 16); p[3] = (hc_u8)(v >> 24); }
static void forbid(hc_u32 v) { bad_lo = v; bad_hi = v + 0x60u; }
static const PcMem M = { rd32, 0 };
#define FACE (PBASE + 0x100u)
#define DOT (PBASE + 0x200u)
#define PAR (PBASE + 0x300u)
#define SPEC (PBASE + 0x400u)
#define KIDS (PBASE + 0x500u)
#define OBJ (PBASE + 0x700u)
#define IMG (PBASE + 0x800u)
#define OBJCLS 0x2c3889d0u
/* a valid face tree: FACE_PTR -> face (+0x24 dot, +0x2c mode word), dot (class, +4 parent), parent (class, +8 spec), spec {kids, 3}, kids {obj, dot, img} */
static void tree(void) {
    memset(sram, 0, sizeof sram); memset(pram, 0, sizeof pram); bad_lo = 1; bad_hi = 0; outside = forbidden = reads = 0;
    w32(PC_FACE_PTR, FACE); w32(FACE + PC_DOT_OFF, DOT); w32(FACE + PC_MODE_OFF, 0x00010002u);
    w32(DOT, OBJCLS); w32(DOT + 4, PAR); w32(PAR, OBJCLS); w32(PAR + 8, SPEC); w32(SPEC, KIDS); w32(SPEC + 4, 3);
    w32(KIDS, OBJ); w32(KIDS + 4, DOT); w32(KIDS + 8, IMG);
    w32(OBJ, OBJCLS); w32(IMG, PC_IMG_CLASS); w32(IMG + PC_IMG_SRC, 0x2c3aef40u);
}
static void walk(PcWalk *w) { pc_walk(&M, w); assert(outside == 0 && forbidden == 0); }
/* a hostile value at `slot`: the walk must stop at `stop` and never read through it */
static void hostile(hc_u32 slot, hc_u32 v, unsigned stop) {
    PcWalk w; tree(); w32(slot, v); forbid(v); walk(&w); assert(w.stop == stop);
}
int main(void) {
    static char out[PC_REPORT_MAX + 8]; PcWalk w; PcReport r; unsigned i, n;
    /* CHKPTR boundaries (predicate.inc) and agreement with the GPS pin test's model gp_ptr_ok */
    static const hc_u32 yes[] = { 0x20000000u, 0x2013fffcu, 0x20116298u & ~3u, 0x3c000000u, 0x3cf2381cu, 0x3cf23800u, 0x3c400000u };
    static const hc_u32 no[] = { 0, 4, 0x1ffffffcu, 0x20140000u, 0x207bff00u, 0x23ffff00u, 0x3bfffffcu, 0x3cf23820u, 0x3d000000u, 0x3fffff00u, 0x3c000002u, 0x20000001u, 0x2c388b94u, 0xa5a5a5a5u, 0x40000000u, 0xfffffffcu };
    for (i = 0; i < sizeof yes / sizeof *yes; ++i) assert(pc_ok(yes[i]) && gp_ptr_ok(yes[i]));
    for (i = 0; i < sizeof no / sizeof *no; ++i) assert(!pc_ok(no[i]) && !gp_ptr_ok(no[i]));
    { hc_u32 x = 0x12345678u; for (i = 0; i < 2000000u; ++i) { x = x * 1664525u + 1013904223u; assert(pc_ok(x) == gp_ptr_ok(x) && pc_ok(x & 0x3cffffffu) == gp_ptr_ok(x & 0x3cffffffu) && pc_ok(x & 0x201fffffu) == gp_ptr_ok(x & 0x201fffffu)); } }
    assert(pc_range(0x2013ffffu) == 1 && pc_range(0x3cf2381fu) == 2 && pc_range(0x3cf23820u) == 0 && pc_range(0x20140000u) == 0);
    /* FACE_PTR = 0 (no face): one read, stop 1 */
    tree(); w32(PC_FACE_PTR, 0); forbid(0); walk(&w); assert(w.stop == PC_S_FACE && reads == 1 && w.face == 0);
    /* valid tree: every pointer read, dot found, one img with its src word */
    tree(); walk(&w);
    assert(w.stop == PC_DONE && w.face == FACE && w.dot == DOT && w.parent == PAR && w.spec == SPEC && w.count == 3 && w.kids == KIDS && w.nkids == 3 && w.dot_seen && w.imgs == 1);
    assert(w.mode == 0x00010002u && w.kidcls[0] == OBJCLS && w.kidcls[1] == 0 && w.kidcls[2] == PC_IMG_CLASS && w.kidsrc[2] == 0x2c3aef40u && w.kidsrc[0] == 0);
    /* every stop of pin.S, with values the patch rejects (outside the arenas, so any read through them is caught) */
    hostile(PC_FACE_PTR, 0x20140000u, PC_S_FACE); hostile(PC_FACE_PTR, 0x3cf23820u, PC_S_FACE); hostile(PC_FACE_PTR, 0x2c388b94u, PC_S_FACE);
    hostile(FACE + PC_DOT_OFF, 0, PC_S_DOT); hostile(FACE + PC_DOT_OFF, 0x20140000u, PC_S_DOT); hostile(FACE + PC_DOT_OFF, 0x3cf23820u, PC_S_DOT); hostile(FACE + PC_DOT_OFF, 0xa5a5a5a5u, PC_S_DOT);
    hostile(FACE + PC_DOT_OFF, DOT + 2u, PC_S_DOT);                                    /* unaligned, inside the arena: rejected (the forbid window catches a read near it) */
    hostile(DOT, 0x3c400000u, PC_S_DOTCLS); hostile(DOT, 0, PC_S_DOTCLS);
    hostile(DOT + 4, 0x3d000000u, PC_S_PARENT); hostile(DOT + 4, 0, PC_S_PARENT);
    hostile(PAR, 0x20000000u, PC_S_PARCLS);
    hostile(PAR + 8, 0x23ffff00u, PC_S_SPEC); hostile(PAR + 8, 0, PC_S_SPEC);
    tree(); w32(SPEC + 4, 0); walk(&w); assert(w.stop == PC_S_COUNT && w.nkids == 0);
    tree(); w32(SPEC + 4, 65); walk(&w); assert(w.stop == PC_S_COUNT);
    tree(); w32(SPEC + 4, 0xffffffffu); walk(&w); assert(w.stop == PC_S_COUNT);
    hostile(SPEC, 0x3fffff00u, PC_S_KIDS); hostile(SPEC, 0, PC_S_KIDS);
    tree(); w32(KIDS + 4, 0x3d000000u); w32(KIDS + 8, DOT); forbid(0x3d000000u); walk(&w); assert(w.stop == PC_S_KID && w.nkids == 2 && !w.dot_seen);   /* pin.S aborts at a bad child */
    tree(); w32(KIDS + 4, OBJ); walk(&w); assert(w.stop == PC_S_STALE && w.nkids == 3 && !w.dot_seen);
    /* 64 children (the cap) with the dot last */
    tree(); w32(SPEC + 4, 64); for (i = 0; i < 63; ++i) w32(KIDS + 4 * i, i & 1 ? IMG : OBJ); w32(KIDS + 4 * 63, DOT); walk(&w);
    assert(w.stop == PC_DONE && w.nkids == 64 && w.dot_seen && w.imgs == 31);
    /* pc_obj: rejected address read nothing; leaf (spec 0) header only; container with spec */
    { PcObj o; unsigned r0;
      tree(); r0 = reads; forbid(0x3cf23820u); pc_obj(&M, 0x3cf23820u, &o); assert(o.have == 0 && reads == r0 && o.addr == 0x3cf23820u);
      pc_obj(&M, OBJ, &o); assert(o.have == 1 && o.cls == OBJCLS && o.spec == 0);
      pc_obj(&M, PAR, &o); assert(o.have == 2 && o.kids == KIDS && o.count == 3 && outside == 0); }
    /* report: stage 1 header only, stage 2 + walk, stage 3 + own objects + END */
    memset(&r, 0, sizeof r); tree(); r.tick = 1234567;
    r.stage = 1; n = pc_format(out, &r);
    assert(n == strlen(out) && !strncmp(out, "GPSPINCHK1 stage=1 tick=1234567\n", 32) && !strstr(out, "face@") && !strstr(out, "END"));
    pc_walk(&M, &r.w); r.stage = 2; n = pc_format(out, &r);
    assert(strstr(out, "\nface@20116298 3c400100 P ok\n") && strstr(out, "\ndot 3c400200 P ok\n") && strstr(out, "\nparent 3c400300 P ok\n") && strstr(out, "\nspec 3c400400 P ok\n"));
    assert(strstr(out, "\ncount 3\n") && strstr(out, "\nkids 3c400500 P ok\n") && strstr(out, "\nk1 3c400200 P ok =dot\n") && strstr(out, "\nk2 3c400800 P ok cls=2c388b94 img src=2c3aef40\n"));
    assert(strstr(out, "\nmode word +2c 00010002\n") && strstr(out, "\nwalk stop=0 passed") && strstr(out, " dot_seen=1 imgs=1\n") && !strstr(out, "END"));
    pc_obj(&M, PAR, &r.o[PC_O_ROOT]); pc_obj(&M, IMG, &r.o[PC_O_IMG]); pc_obj(&M, 0x20400010u, &r.o[PC_O_OBJ]); pc_obj(&M, OBJ, &r.o[PC_O_LABEL]);
    r.app = 0x3c600000u; r.mem = 0x20400100u; r.mem_freed = 1; r.img_del = r.obj_del = 1; r.stage = 3; n = pc_format(out, &r);
    assert(strstr(out, "\nroot 3c400300 P ok cls=2c3889d0 par=00000000 - REJ spec=3c400400 P ok kids=3c400500 P ok n=3\n"));
    assert(strstr(out, "\nimg 3c400800 P ok cls=2c388b94 par=00000000 - REJ spec=00000000 - REJ\n") && strstr(out, "\nobj 20400010 - REJ\n"));
    assert(strstr(out, "\napp_malloc 3c600000 P ok\n") && strstr(out, "\nlv_mem_alloc16 20400100 - REJ freed\n") && strstr(out, "\ndeleted img=1 obj=1\n") && !strcmp(out + n - 4, "END\n"));
    /* stopped walks print only what was read */
    tree(); w32(PC_FACE_PTR, 0x2c000000u); pc_walk(&M, &r.w); r.stage = 2; n = pc_format(out, &r);
    assert(strstr(out, "\nface@20116298 2c000000 - REJ\nwalk stop=1 face pointer dot_seen=0 imgs=0\n") && !strstr(out, "\ndot "));
    tree(); w32(DOT + 4, 0x3cf23820u); pc_walk(&M, &r.w); n = pc_format(out, &r);
    assert(strstr(out, "\ndot cls 2c3889d0\nparent 3cf23820 - REJ\nwalk stop=4 parent pointer") && !strstr(out, "parent cls"));
    tree(); w32(DOT, 0x20001234u); pc_walk(&M, &r.w); n = pc_format(out, &r);
    assert(strstr(out, "\ndot cls 20001234\nwalk stop=3 ") && !strstr(out, "\nparent "));
    tree(); w32(KIDS + 4, OBJ); pc_walk(&M, &r.w); n = pc_format(out, &r); assert(strstr(out, "walk stop=10 dot not among"));
    /* worst case size: 64 img children and all objects */
    tree(); w32(SPEC + 4, 64); for (i = 0; i < 63; ++i) w32(KIDS + 4 * i, IMG); w32(KIDS + 4 * 63, DOT);
    w32(IMG + 4, 0x3cf2381cu); w32(IMG + 8, SPEC);
    pc_walk(&M, &r.w); for (i = 0; i < PC_O_N; ++i) pc_obj(&M, IMG, &r.o[i]);
    r.tick = 0xffffffffu; r.stage = 3; n = pc_format(out, &r);
    assert(n == strlen(out) && n < PC_REPORT_MAX - 64 && !strcmp(out + n - 4, "END\n") && outside == 0);
    printf("gpspinchk_test ok (report %u bytes worst case)\n", n);
    return 0;
}
