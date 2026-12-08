#ifndef FIT3_GPSPINCHK_H
#define FIT3_GPSPINCHK_H
/* GPS pin check (app watch/gps_pin_check.c, docs/gps-pin-patch.md): READ-ONLY record of the LVGL pointer values that pin_update (watch/gps_pin/pin.S) follows, and whether each passes the patch's
   CHKPTR range test (watch/gps_pin/predicate.inc: 4-aligned and SRAM [0x20000000,0x20140000) or PSRAM [0x3c000000,0x3cf23820)). Host-tested (tests/gpspinchk_test.c).
   pc_walk follows the watch-face pointers in pin.S's order with pin.S's guards: FACE_PTR -> face (CHKPTR) -> dot = face+0x24 (CHKPTR, class word top byte 0x2c) -> parent = dot+4 (CHKPTR, class 0x2c)
   -> spec_attr = parent+8 (CHKPTR) -> count = spec+4 (1..64) -> children array = spec+0 (CHKPTR) -> each child (the dot, or CHKPTR then its class word; an lv_img also its +0x58 word).
   No address is read before it passed the same test pin.S applies at that point (so a value pin.S would reject is never dereferenced here). It stops where pin.S would stop and records why.
   pc_obj records an object the app created itself (address, class, parent, spec_attr, children array, count), also only through pointers that pass the test. Memory goes through PcMem (the band reads
   RAM directly, the host test an arena). Nothing here writes memory. Freestanding: no libc, no globals. */
#include "noticedump.h"

#define PC_FACE_PTR   0x20116298u   /* pin.S FACE_PTR */
#define PC_DOT_OFF    0x24u
#define PC_MODE_OFF   0x2cu         /* face +0x2c mode (halfword), +0x2e AOD-capable (byte): one aligned word */
#define PC_IMG_CLASS  0x2c388b94u   /* pin.S IMG_CLASS */
#define PC_IMG_SRC    0x58u         /* lv_img: the copied descriptor's data pointer, the identity check of pin.S */
#define PC_MAX_KIDS   64u           /* pin.S MAX_CHILDREN */
#define PC_SRAM_BASE  0x20000000u
#define PC_SRAM_SIZE  0x00140000u
#define PC_PSRAM_BASE 0x3c000000u
#define PC_PSRAM_SIZE 0x00f23820u
#define PC_REPORT_MAX 4096u

typedef struct { hc_u32 (*u32)(void *ctx, hc_u32 addr); void *ctx; } PcMem;
/* 1 SRAM, 2 PSRAM, 0 neither (alignment not considered) */
static __attribute__((unused)) unsigned pc_range(hc_u32 p) { return p - PC_SRAM_BASE < PC_SRAM_SIZE ? 1u : p - PC_PSRAM_BASE < PC_PSRAM_SIZE ? 2u : 0u; }
/* CHKPTR of predicate.inc */
static __attribute__((unused)) int pc_ok(hc_u32 p) { return !(p & 3u) && pc_range(p) != 0; }

/* where pc_walk stopped: the first test that failed, as in pin.S (every one of them ends pin_update with no pin work) */
enum { PC_DONE = 0, PC_S_FACE, PC_S_DOT, PC_S_DOTCLS, PC_S_PARENT, PC_S_PARCLS, PC_S_SPEC, PC_S_COUNT, PC_S_KIDS, PC_S_KID, PC_S_STALE, PC_S_N };
typedef struct {
    unsigned stop, nkids, dot_seen, imgs;
    hc_u32 face, mode, dot, dotcls, parent, parcls, spec, count, kids;
    hc_u32 kid[PC_MAX_KIDS], kidcls[PC_MAX_KIDS], kidsrc[PC_MAX_KIDS];
} PcWalk;
static __attribute__((unused)) void pc_walk(const PcMem *m, PcWalk *w) {
    unsigned i;
    w->stop = PC_DONE; w->nkids = w->dot_seen = w->imgs = 0;
    w->mode = w->dot = w->dotcls = w->parent = w->parcls = w->spec = w->count = w->kids = 0;
    w->face = m->u32(m->ctx, PC_FACE_PTR);
    if (!pc_ok(w->face)) { w->stop = PC_S_FACE; return; }
    w->mode = m->u32(m->ctx, w->face + PC_MODE_OFF);
    w->dot = m->u32(m->ctx, w->face + PC_DOT_OFF);
    if (!pc_ok(w->dot)) { w->stop = PC_S_DOT; return; }
    w->dotcls = m->u32(m->ctx, w->dot);
    if (w->dotcls >> 24 != 0x2cu) { w->stop = PC_S_DOTCLS; return; }
    w->parent = m->u32(m->ctx, w->dot + 4u);
    if (!pc_ok(w->parent)) { w->stop = PC_S_PARENT; return; }
    w->parcls = m->u32(m->ctx, w->parent);
    if (w->parcls >> 24 != 0x2cu) { w->stop = PC_S_PARCLS; return; }
    w->spec = m->u32(m->ctx, w->parent + 8u);
    if (!pc_ok(w->spec)) { w->stop = PC_S_SPEC; return; }
    w->count = m->u32(m->ctx, w->spec + 4u);
    if (w->count - 1u > PC_MAX_KIDS - 1u) { w->stop = PC_S_COUNT; return; }
    w->kids = m->u32(m->ctx, w->spec);
    if (!pc_ok(w->kids)) { w->stop = PC_S_KIDS; return; }
    for (i = 0; i < w->count; ++i) {
        hc_u32 c = m->u32(m->ctx, w->kids + 4u * i);
        w->kid[i] = c; w->kidcls[i] = w->kidsrc[i] = 0; w->nkids = i + 1u;
        if (c == w->dot) { w->dot_seen = 1; continue; }
        if (!pc_ok(c)) { w->stop = PC_S_KID; return; }
        w->kidcls[i] = m->u32(m->ctx, c);
        if (w->kidcls[i] == PC_IMG_CLASS) { w->kidsrc[i] = m->u32(m->ctx, c + PC_IMG_SRC); w->imgs++; }
    }
    if (!w->dot_seen) w->stop = PC_S_STALE;
}

/* an object the app made itself; same rule: nothing is read through a pointer that fails pc_ok */
typedef struct { hc_u32 addr, cls, parent, spec, kids, count; unsigned have; } PcObj;   /* have: 0 addr rejected, 1 header read, 2 + spec read */
static __attribute__((unused)) void pc_obj(const PcMem *m, hc_u32 o, PcObj *r) {
    r->addr = o; r->cls = r->parent = r->spec = r->kids = r->count = 0; r->have = 0;
    if (!pc_ok(o)) return;
    r->cls = m->u32(m->ctx, o); r->parent = m->u32(m->ctx, o + 4u); r->spec = m->u32(m->ctx, o + 8u); r->have = 1;
    if (!pc_ok(r->spec)) return;
    r->kids = m->u32(m->ctx, r->spec); r->count = m->u32(m->ctx, r->spec + 4u); r->have = 2;
}

enum { PC_O_ROOT, PC_O_IMG, PC_O_OBJ, PC_O_LABEL, PC_O_N };
typedef struct {
    unsigned stage; hc_u32 tick;
    PcWalk w;
    PcObj o[PC_O_N];               /* root (the hub's app container), throwaway lv_img (lv_img_create, as pin_make), throwaway lv_obj, one of the app's labels */
    hc_u32 app, mem;               /* the app's own app_malloc block; one lv_mem_alloc(16) block (freed at once) */
    unsigned img_del, obj_del, mem_freed;
} PcReport;

static __attribute__((unused)) char *pc_val(char *o, const char *e, hc_u32 v) {
    static const char rn[3] = { '-', 'S', 'P' };
    char t[2]; t[0] = rn[pc_range(v)]; t[1] = 0;
    o = nd_num(o, e, v, 16, 8); o = nd_put(o, e, " "); o = nd_put(o, e, t);
    return nd_put(o, e, pc_ok(v) ? " ok" : " REJ");
}
static __attribute__((unused)) const char *pc_stop_name(unsigned s) {
    static const char *const n[PC_S_N] = { "passed (pin.S would go on to find or create its pin)", "face pointer", "dot pointer", "dot class not 0x2c......", "parent pointer",
        "parent class not 0x2c......", "spec_attr pointer", "child count not 1..64", "children array pointer", "a child pointer", "dot not among its parent's children (stale face)" };
    return s < PC_S_N ? n[s] : "?";
}
static __attribute__((unused)) char *pc_objline(char *o, const char *e, const char *name, const PcObj *r) {
    o = nd_put(o, e, name); o = pc_val(o, e, r->addr);
    if (r->have) {
        o = nd_put(o, e, " cls="); o = nd_num(o, e, r->cls, 16, 8);
        o = nd_put(o, e, " par="); o = pc_val(o, e, r->parent);
        o = nd_put(o, e, " spec="); o = pc_val(o, e, r->spec);
    }
    if (r->have > 1) { o = nd_put(o, e, " kids="); o = pc_val(o, e, r->kids); o = nd_put(o, e, " n="); o = nd_num(o, e, r->count, 10, 1); }
    return nd_put(o, e, "\n");
}
/* The report text (at most PC_REPORT_MAX bytes, zero terminated); returns its length. Stage 1: header only; 2: + the face walk; 3: + the app's own objects and END. */
static __attribute__((unused)) unsigned pc_format(char *buf, const PcReport *r) {
    char *o = buf; const char *e = buf + PC_REPORT_MAX - 1; const PcWalk *w = &r->w; unsigned i;
    o = nd_put(o, e, "GPSPINCHK1 stage="); o = nd_num(o, e, r->stage, 10, 1); o = nd_put(o, e, " tick="); o = nd_num(o, e, r->tick, 10, 1); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "chk: 4-aligned, S=20000000..2013ffff P=3c000000..3cf2381f, else - ; ok/REJ = CHKPTR verdict\n");
    if (r->stage >= 2) {
        o = nd_put(o, e, "face@20116298 "); o = pc_val(o, e, w->face); o = nd_put(o, e, "\n");
        if (w->stop != PC_S_FACE) { o = nd_put(o, e, "mode word +2c "); o = nd_num(o, e, w->mode, 16, 8); o = nd_put(o, e, "\ndot "); o = pc_val(o, e, w->dot); o = nd_put(o, e, "\n"); }
        if (w->stop > PC_S_DOT || w->stop == PC_DONE) { o = nd_put(o, e, "dot cls "); o = nd_num(o, e, w->dotcls, 16, 8); o = nd_put(o, e, "\n"); }
        if (w->stop > PC_S_DOTCLS || w->stop == PC_DONE) { o = nd_put(o, e, "parent "); o = pc_val(o, e, w->parent); o = nd_put(o, e, "\n"); }
        if (w->stop > PC_S_PARENT || w->stop == PC_DONE) { o = nd_put(o, e, "parent cls "); o = nd_num(o, e, w->parcls, 16, 8); o = nd_put(o, e, "\n"); }
        if (w->stop > PC_S_PARCLS || w->stop == PC_DONE) { o = nd_put(o, e, "spec "); o = pc_val(o, e, w->spec); o = nd_put(o, e, "\n"); }
        if (w->stop > PC_S_SPEC || w->stop == PC_DONE) { o = nd_put(o, e, "count "); o = nd_num(o, e, w->count, 10, 1); o = nd_put(o, e, "\n"); }
        if (w->stop > PC_S_COUNT || w->stop == PC_DONE) { o = nd_put(o, e, "kids "); o = pc_val(o, e, w->kids); o = nd_put(o, e, "\n"); }
        for (i = 0; i < w->nkids; ++i) {
            o = nd_put(o, e, "k"); o = nd_num(o, e, i, 10, 1); o = nd_put(o, e, " "); o = pc_val(o, e, w->kid[i]);
            if (w->kid[i] == w->dot) o = nd_put(o, e, " =dot");
            else if (pc_ok(w->kid[i])) {
                o = nd_put(o, e, " cls="); o = nd_num(o, e, w->kidcls[i], 16, 8);
                if (w->kidcls[i] == PC_IMG_CLASS) { o = nd_put(o, e, " img src="); o = nd_num(o, e, w->kidsrc[i], 16, 8); }
            }
            o = nd_put(o, e, "\n");
        }
        o = nd_put(o, e, "walk stop="); o = nd_num(o, e, w->stop, 10, 1); o = nd_put(o, e, " "); o = nd_put(o, e, pc_stop_name(w->stop));
        o = nd_put(o, e, " dot_seen="); o = nd_num(o, e, w->dot_seen, 10, 1); o = nd_put(o, e, " imgs="); o = nd_num(o, e, w->imgs, 10, 1); o = nd_put(o, e, "\n");
    }
    if (r->stage >= 3) {
        static const char *const nm[PC_O_N] = { "root ", "img ", "obj ", "label " };
        for (i = 0; i < PC_O_N; ++i) o = pc_objline(o, e, nm[i], &r->o[i]);
        o = nd_put(o, e, "app_malloc "); o = pc_val(o, e, r->app); o = nd_put(o, e, "\n");
        o = nd_put(o, e, "lv_mem_alloc16 "); o = pc_val(o, e, r->mem); o = nd_put(o, e, r->mem_freed ? " freed\n" : " not freed\n");
        o = nd_put(o, e, "deleted img="); o = nd_num(o, e, r->img_del, 10, 1); o = nd_put(o, e, " obj="); o = nd_num(o, e, r->obj_del, 10, 1); o = nd_put(o, e, "\n");
        o = nd_put(o, e, "END\n");
    }
    *o = 0; return (unsigned)(o - buf);
}
#endif
