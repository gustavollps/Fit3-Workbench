/* GPS pin check (docs/gps-pin-patch.md, section "Pointer check app"): hub app "GPS pin check". READ-ONLY with respect to the face and the firmware: on open it records the LVGL pointer values that
   pin_update (watch/gps_pin/pin.S) would follow, and whether each passes the patch's CHKPTR range test, to /user/gpspinchk.txt (format and walk: gpspinchk.h).
   1. The watch-face pointers exactly as pin.S reads them (FACE_PTR 0x20116298 -> face -> dot -> parent -> spec_attr -> children), with pin.S's guard order: nothing is dereferenced before it passed CHKPTR.
      The app runs as a hub window: the face may not exist at this moment, FACE_PTR may be 0 or stale; the file records what is read, nothing more.
   2. Allocation proxy for pin_make: one throwaway lv_img made with the same call (lv_img_create 0x2c2905ac) on the app's own container, one throwaway lv_obj, one of the app's labels, the app's own
      app_malloc block and one lv_mem_alloc(16) block; their addresses with the CHKPTR verdict. The throwaway img/obj are deleted again, the lv_mem block freed.
   The file is rewritten at each stage BEFORE the next step (stage=1 nothing read yet, stage=2 face walk done, stage=3 own objects done + END), so a hang shows how far it got.
   It writes no RAM outside its own app_malloc block and LVGL objects, sends nothing, changes no setting, does not touch the arming flag. Read the file with `scripts/band-install read /user/gpspinchk.txt`. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "gpspinchk.h"

#define PC_PATH "/user/gpspinchk.txt"
#define PC_CHUNK 512u
#define lv_mem_alloc(n) F(0x2c28a658, void *, (u32))(n)          /* the LVGL heap (docs/band-hardware.md, watch/map_probe.c) */
#define lv_mem_free(p)  F(0x2c28a668, void, (void *))(p)

typedef struct {
    lv_obj_t *l[5];
    char c[5][TXT_MAX];
    PcReport rep;
    char out[PC_REPORT_MAX + 8];
    unsigned saved, bytes;
} Chk;

static hc_u32 pc_rd32(void *c, hc_u32 a) { (void)c; return *(volatile hc_u32 *)a; }

static unsigned pc_save(const char *buf, unsigned n) {
    i32 fd = f_open(PC_PATH, "w"); unsigned off = 0;
    if (fd < 0) return 0;
    while (off < n) {
        unsigned k = n - off > PC_CHUNK ? PC_CHUNK : n - off;
        if (f_write(fd, buf + off, k) != (i32)k) { f_close(fd); return 0; }
        off += k;
    }
    f_close(fd); return 1;
}
static void pc_stage(Chk *p, unsigned stage) { p->rep.stage = stage; p->bytes = pc_format(p->out, &p->rep); p->saved = pc_save(p->out, p->bytes); }
static void pc_show(Chk *p) {
    char b[TXT_MAX], *q; const char *e = b + TXT_MAX - 1; PcReport *r = &p->rep;
    q = nd_put(b, e, "face "); q = nd_num(q, e, r->w.face, 16, 8); *nd_put(q, e, pc_ok(r->w.face) ? " ok" : " REJ") = 0; set_txt(p->l[1], p->c[1], b);
    q = nd_put(b, e, "walk stop "); *nd_num(q, e, r->w.stop, 10, 1) = 0; set_txt(p->l[2], p->c[2], b);
    q = nd_put(b, e, "img "); q = nd_num(q, e, r->o[PC_O_IMG].addr, 16, 8); *nd_put(q, e, pc_ok(r->o[PC_O_IMG].addr) ? " ok" : " REJ") = 0; set_txt(p->l[3], p->c[3], b);
    q = nd_put(b, e, "stage "); q = nd_num(q, e, r->stage, 10, 1); *nd_put(q, e, p->saved ? " saved" : " NOT SAVED") = 0; set_txt(p->l[4], p->c[4], b);
}
static void *pc_create(lv_obj_t *root) {
    Chk *p = (Chk *)app_malloc(sizeof(Chk)); unsigned i; PcMem m; PcReport *r; lv_obj_t *img, *obj; void *blk;
    if (!p) return 0;
    fill8(p, 0, sizeof(Chk)); r = &p->rep;
    m.u32 = pc_rd32; m.ctx = 0;
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "GPS pin check");
    for (i = 1; i < 5; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 40, 240, FT_SMALL, C_WHITE, ALIGN_LEFT, "-");
    r->tick = lv_tick_get(); r->app = (hc_u32)p;
    pc_stage(p, 1);                                        /* on file before the first face read */
    pc_walk(&m, &r->w);
    pc_stage(p, 2);                                        /* on file before the first allocation */
    pc_obj(&m, (hc_u32)root, &r->o[PC_O_ROOT]);
    img = lv_img_create(root);                             /* the call pin_make makes (no source, no flags: it only exists to show where LVGL puts an lv_img) */
    pc_obj(&m, (hc_u32)img, &r->o[PC_O_IMG]);
    pc_obj(&m, (hc_u32)root, &r->o[PC_O_ROOT]);            /* again: root's children array now holds the img */
    obj = lv_obj_create(root);
    pc_obj(&m, (hc_u32)obj, &r->o[PC_O_OBJ]);
    pc_obj(&m, (hc_u32)p->l[1], &r->o[PC_O_LABEL]);
    if (obj) { lv_obj_del(obj); r->obj_del = 1; }
    if (img) { lv_obj_del(img); r->img_del = 1; }
    blk = lv_mem_alloc(16); r->mem = (hc_u32)blk;
    if (blk) { lv_mem_free(blk); r->mem_freed = 1; }
    pc_stage(p, 3);
    pc_show(p);
    return p;
}
static int pc_back(void *state) { (void)state; return 0; }
static void pc_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(gps_pin_check, "GPS pin check", 0, pc_create, pc_back, pc_destroy)
