#ifndef FIT3_GPSPINTEST_H
#define FIT3_GPSPINTEST_H
/* Band test of the GPS pin patch (docs/gps-pin-patch.md, app watch/gps_pin_test.c): the C model of the firmware patch's notice predicate and the report text. Host-tested (tests/gpspintest_test.c).
   The model walks the firmware's RAM notice list exactly like watch/gps_pin/predicate.inc (the code the patch would flash, assembled into the app too): list head GP_LIST (+4 group count, +0x14 first node),
   node +8 next, +0x10 record; a group record holds +0x588 member count and +0x598 first member node. Same caps (64 groups, 16 members) and the same pointer test (4-aligned, SRAM 0x20000000..0x2013ffff or PSRAM 0x3c000000..0x3cf2381f);
   a bad node pointer stops the walk, a bad record pointer skips that record. It reads memory through GpMem (the band reads RAM directly, the host test reads an arena).
   Freestanding: no libc, no globals. */
#include "noticedump.h"

#define GP_LIST 0x20109d80u
#define GP_MAX_GROUPS 64u
#define GP_MAX_MEMBERS 16u
#define GP_OFF_COUNT 0x588u
#define GP_OFF_FIRST 0x598u
#define GP_NODE_NEXT 8u
#define GP_NODE_REC 0x10u

typedef struct { hc_u32 (*u32)(void *ctx, hc_u32 addr); hc_u8 (*u8)(void *ctx, hc_u32 addr); void *ctx; } GpMem;
typedef struct { unsigned groups, members, matches, bad, badk; hc_u32 badv; } GpWalk;       /* groups/members followed, records that match, pointers rejected; badk/badv = which check failed first (1 group node, 2 group record, 3 member node, 4 member record) and the pointer value */

#define GP_SRAM_SIZE 0x00140000u     /* [0x20000000, +size): the main stack top is 0x20140000 */
#define GP_PSRAM_BASE 0x3c000000u
#define GP_PSRAM_SPAN 0x00f23820u    /* [0x3c000000, +span): the span the boot code zeroes */
static __attribute__((unused)) int gp_ptr_ok(hc_u32 p) { return !(p & 3u) && (p - 0x20000000u < GP_SRAM_SIZE || p - GP_PSRAM_BASE < GP_PSRAM_SPAN); }
/* The record test of is_gps_record: type 0x23, package "dev.fit3.hom", then title or text starts "GPS ". */
static __attribute__((unused)) int gp_rec_match(const GpMem *m, hc_u32 r) {
    static const char pk[] = "dev.fit3.hom", gp[] = "GPS "; unsigned i;
    if (m->u8(m->ctx, r) != 0x23) return 0;
    for (i = 0; i < 12; ++i) if (m->u8(m->ctx, r + NT_OFF_PKG + i) != (hc_u8)pk[i]) return 0;
    for (i = 0; i < 4 && m->u8(m->ctx, r + NT_OFF_TEXT + i) == (hc_u8)gp[i]; ++i) {}
    if (i == 4) return 1;
    for (i = 0; i < 4 && m->u8(m->ctx, r + NT_OFF_TITLE + i) == (hc_u8)gp[i]; ++i) {}
    return i == 4;
}
static __attribute__((unused)) void gp_bad(GpWalk *w, unsigned kind, hc_u32 v) { if (!w->bad) { w->badk = kind; w->badv = v; } w->bad++; }
/* Full walk (no early exit, so the counts are complete); returns 1 when a record matches, like gps_notice_present. */
static __attribute__((unused)) int gp_walk(const GpMem *m, GpWalk *w) {
    hc_u32 n = m->u32(m->ctx, GP_LIST + 4), node = m->u32(m->ctx, GP_LIST + 0x14), rec, cnt, mn;
    w->groups = w->members = w->matches = w->bad = w->badk = 0; w->badv = 0;
    if (n > GP_MAX_GROUPS) n = GP_MAX_GROUPS;
    while (n) {
        if (!gp_ptr_ok(node)) { gp_bad(w, 1, node); break; }
        rec = m->u32(m->ctx, node + GP_NODE_REC); node = m->u32(m->ctx, node + GP_NODE_NEXT); --n;
        if (!gp_ptr_ok(rec)) { gp_bad(w, 2, rec); continue; }
        w->groups++;
        if (gp_rec_match(m, rec)) w->matches++;
        cnt = m->u32(m->ctx, rec + GP_OFF_COUNT); mn = m->u32(m->ctx, rec + GP_OFF_FIRST);
        if (cnt > GP_MAX_MEMBERS) cnt = GP_MAX_MEMBERS;
        while (cnt) {
            hc_u32 r2;
            if (!gp_ptr_ok(mn)) { gp_bad(w, 3, mn); break; }
            r2 = m->u32(m->ctx, mn + GP_NODE_REC); mn = m->u32(m->ctx, mn + GP_NODE_NEXT); --cnt;
            if (!gp_ptr_ok(r2)) { gp_bad(w, 4, r2); continue; }
            w->members++;
            if (gp_rec_match(m, r2)) w->matches++;
        }
    }
    return w->matches != 0;
}

/* nt_scan visitor: what the Notice dump app sees through the firmware's own accessors (record copies), for the cross-check. */
typedef struct { hc_u32 key; unsigned started, groups, recs, pins; } GpScan;
static __attribute__((unused)) void gp_scan_visit(void *v, const hc_u8 *rec) {
    GpScan *s = (GpScan *)v; hc_u32 key = nt_u32(rec + NT_OFF_GROUP);
    if (!s->started || key != s->key) { s->groups++; s->key = key; s->started = 1; }
    s->recs++;
    if (nd_pin(rec)) s->pins++;
}

/* Raw words of the store header and of the first node/record, read before the walks (band diagnosis: what is really at the list head). Order of mem[]: [0x20109d80] +4 +8 +0x10 +0x14 +0x18 +0x1c, [0x20107b24] (the store-initialised flag / mutex handle). */
#define GP_FLAG 0x20107b24u
static __attribute__((unused)) void gp_dump(const GpMem *m, hc_u32 *w) {
    static const hc_u8 off[7] = { 0, 4, 8, 0x10, 0x14, 0x18, 0x1c }; unsigned i;
    for (i = 0; i < 7; ++i) w[i] = m->u32(m->ctx, GP_LIST + off[i]);
    w[7] = m->u32(m->ctx, GP_FLAG);
}
typedef struct {
    unsigned stage, asm_res, model_res, scan_pins, raw_groups, raw_members, raw_bad, nt_groups, nt_recs, ours;
    unsigned pin_made, cls, flags, x1, y1, x2, y2, src_ok, vis, force;
    unsigned bad_kind; hc_u32 bad_val;                       /* first rejected pointer of the raw walk */
    hc_u32 mem[2][8];                                        /* gp_dump before (0) and after (1) one firmware accessor call */
    unsigned node_ok, rec_ok; hc_u32 node, nw[3], rec, rw[3]; /* first node: [node] [node+8] [node+0x10]; its record: byte[0] [+0x588] [+0x598] */
} GpReport;
/* Reads the first node and its record from mem[1] (only through pointers that pass gp_ptr_ok, so a bad head cannot fault). */
static __attribute__((unused)) void gp_dump_node(const GpMem *m, GpReport *r) {
    r->node_ok = r->rec_ok = 0; r->node = r->mem[1][4]; r->nw[0] = r->nw[1] = r->nw[2] = 0; r->rec = 0; r->rw[0] = r->rw[1] = r->rw[2] = 0;
    if (!gp_ptr_ok(r->node)) return;
    r->node_ok = 1; r->nw[0] = m->u32(m->ctx, r->node); r->nw[1] = m->u32(m->ctx, r->node + 8); r->nw[2] = m->u32(m->ctx, r->node + GP_NODE_REC);
    r->rec = r->nw[2];
    if (!gp_ptr_ok(r->rec)) return;
    r->rec_ok = 1; r->rw[0] = m->u8(m->ctx, r->rec); r->rw[1] = m->u32(m->ctx, r->rec + GP_OFF_COUNT); r->rw[2] = m->u32(m->ctx, r->rec + GP_OFF_FIRST);
}
#define GP_REPORT_MAX 1024u
/* The report text (at most GP_REPORT_MAX bytes, zero terminated); returns its length. */
static __attribute__((unused)) unsigned gp_format(char *buf, const GpReport *r) {
    char *o = buf; const char *e = buf + GP_REPORT_MAX - 1; unsigned i, j;
    o = nd_put(o, e, "GPSPIN1 stage="); o = nd_num(o, e, r->stage, 10, 1); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "pred asm="); o = nd_num(o, e, r->asm_res, 10, 1); o = nd_put(o, e, " model="); o = nd_num(o, e, r->model_res, 10, 1);
    o = nd_put(o, e, " scan_pins="); o = nd_num(o, e, r->scan_pins, 10, 1); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "raw g="); o = nd_num(o, e, r->raw_groups, 10, 1); o = nd_put(o, e, " m="); o = nd_num(o, e, r->raw_members, 10, 1); o = nd_put(o, e, " bad="); o = nd_num(o, e, r->raw_bad, 10, 1);
    o = nd_put(o, e, " | nt g="); o = nd_num(o, e, r->nt_groups, 10, 1); o = nd_put(o, e, " n="); o = nd_num(o, e, r->nt_recs, 10, 1); o = nd_put(o, e, " ours="); o = nd_num(o, e, r->ours, 10, 1); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "pin made="); o = nd_num(o, e, r->pin_made, 10, 1); o = nd_put(o, e, " cls="); o = nd_num(o, e, r->cls, 16, 8); o = nd_put(o, e, " flags="); o = nd_num(o, e, r->flags, 16, 8);
    o = nd_put(o, e, " xy="); o = nd_num(o, e, r->x1, 10, 1); o = nd_put(o, e, ","); o = nd_num(o, e, r->y1, 10, 1);
    o = nd_put(o, e, " wh="); o = nd_num(o, e, r->x2 - r->x1 + 1u, 10, 1); o = nd_put(o, e, ","); o = nd_num(o, e, r->y2 - r->y1 + 1u, 10, 1);
    o = nd_put(o, e, r->src_ok ? " src=ok" : " src=BAD"); o = nd_put(o, e, " vis="); o = nd_num(o, e, r->vis, 10, 1); o = nd_put(o, e, " force="); o = nd_num(o, e, r->force, 10, 1); o = nd_put(o, e, "\n");
    o = nd_put(o, e, "walk bad_kind="); o = nd_num(o, e, r->bad_kind, 10, 1); o = nd_put(o, e, " bad_val="); o = nd_num(o, e, r->bad_val, 16, 8); o = nd_put(o, e, "\n");
    for (i = 0; i < 2; ++i) {
        o = nd_put(o, e, i ? "mem post" : "mem pre ");
        for (j = 0; j < 8; ++j) { o = nd_put(o, e, " "); o = nd_num(o, e, r->mem[i][j], 16, 8); }
        o = nd_put(o, e, "\n");
    }
    o = nd_put(o, e, "  (d80 d84 d88 d90 d94 d98 d9c 7b24)\n");
    o = nd_put(o, e, "node "); o = nd_num(o, e, r->node, 16, 8);
    if (r->node_ok) { o = nd_put(o, e, " w0="); o = nd_num(o, e, r->nw[0], 16, 8); o = nd_put(o, e, " w8="); o = nd_num(o, e, r->nw[1], 16, 8); o = nd_put(o, e, " w10="); o = nd_num(o, e, r->nw[2], 16, 8); }
    else o = nd_put(o, e, " rejected by gp_ptr_ok");
    o = nd_put(o, e, "\nrec  "); o = nd_num(o, e, r->rec, 16, 8);
    if (r->rec_ok) { o = nd_put(o, e, " b0="); o = nd_num(o, e, r->rw[0], 16, 2); o = nd_put(o, e, " c588="); o = nd_num(o, e, r->rw[1], 16, 8); o = nd_put(o, e, " c598="); o = nd_num(o, e, r->rw[2], 16, 8); }
    else o = nd_put(o, e, " not read");
    o = nd_put(o, e, "\n");
    o = nd_put(o, e, "END\n"); *o = 0; return (unsigned)(o - buf);
}
#endif
