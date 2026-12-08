/* Flag probe (docs/arming-flag.md): hub app "Flag probe". READ-ONLY. On open it compares the RAM that the main image's reset code fills from flash (the Sitronix buffer 0x200e7804..0x200f6c04, whose initial
   bytes are the stock "free flash" 0x2c3a0520..0x2c3af920 where the hub loader and the GPS pin block live) with those flash bytes, and writes the result to /user/flagprobe.txt (format: flagprobe.h).
   It reads memory with plain byte loads (RAM, flash); it writes no RAM outside its own app_malloc block and LVGL objects, sends nothing, changes no setting. The only other read is the CONTROL register (mrs:
   allowed in privileged and unprivileged mode; bit 0 = 1 would mean the app runs unprivileged). Read the file with `scripts/band-install read /user/flagprobe.txt`. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "flagprobe.h"

#define FP_PATH "/user/flagprobe.txt"
#define FP_CHUNK 512u

typedef struct {
    lv_obj_t *l[5];
    char c[5][TXT_MAX];
    FpReport rep;
    char out[FP_REPORT_MAX + 8];
    unsigned saved, bytes;
} Probe;

static hc_u8 fp_rd8(void *c, hc_u32 a) { (void)c; return *(volatile hc_u8 *)a; }

static unsigned fp_save(const char *buf, unsigned n) {
    i32 fd = f_open(FP_PATH, "w"); unsigned off = 0;
    if (fd < 0) return 0;
    while (off < n) {
        unsigned k = n - off > FP_CHUNK ? FP_CHUNK : n - off;
        if (f_write(fd, buf + off, k) != (i32)k) { f_close(fd); return 0; }
        off += k;
    }
    f_close(fd); return 1;
}
static void fp_show(Probe *p) {
    char b[TXT_MAX], *q; const char *e = b + TXT_MAX - 1; FpReport *r = &p->rep;
    q = put(b, "diff "); q = putn(q, r->diffs, 1); q = put(q, " tail "); putn(q, r->tail_diffs, 1); set_txt(p->l[1], p->c[1], b);
    q = nd_num(b, e, r->fnv_ram, 16, 8); q = nd_put(q, e, "/"); *nd_num(q, e, r->fnv_flash, 16, 8) = 0; set_txt(p->l[2], p->c[2], b);
    q = nd_put(b, e, "A "); q = nd_num(q, e, r->cand_a, 16, 8); q = nd_put(q, e, " B "); *nd_num(q, e, r->cand_b, 16, 8) = 0; set_txt(p->l[3], p->c[3], b);
    set_txt(p->l[4], p->c[4], p->saved ? "saved" : "NOT SAVED");
}
static void *fp_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); unsigned i; FpMem m; hc_u32 ctl;
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Flag probe");
    for (i = 1; i < 5; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 40, 240, FT_SMALL, C_WHITE, ALIGN_LEFT, "-");
    __asm__ volatile("mrs %0, control" : "=r"(ctl));
    p->rep.control = ctl; p->rep.tick = lv_tick_get();
    m.u8 = fp_rd8; m.ctx = 0;
    fp_scan(&m, &p->rep);
    p->bytes = fp_format(p->out, &m, &p->rep);
    p->saved = fp_save(p->out, p->bytes);
    fp_show(p);
    return p;
}
static int fp_back(void *state) { (void)state; return 0; }
static void fp_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(flag_probe, "Flag probe", 0, fp_create, fp_back, fp_destroy)
