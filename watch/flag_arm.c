/* Flag arm test (docs/arming-flag.md section 5): hub app "Flag arm test". Shows the reset-cleared arming flag word ARM_FLAG_ADDR (armflag.h) live, and has ONE button "Arm flag (writes RAM)" that, on a
   deliberate tap only (ignored for FA_GUARD_MS after open, and only once per open), does a single aligned volatile 32-bit store of ARM_MAGIC to ARM_FLAG_ADDR, reads the word back and logs it.
   That store is the app's only RAM write outside its own app_malloc block, LVGL objects and its stack. Opening the app writes nothing to the flag: it reads it and logs "app opened flag=<value>".
   Log: /user/flagarm.txt (format: armflag.h), rewritten with one f_open "w" and 512-byte f_write calls. No fault button (the "Tick fault" app does that step). Sends nothing, changes no setting.
   Read the file with `scripts/band-install read /user/flagarm.txt`; check the RAM word independently with the "Flag probe" app (candA). */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "armflag.h"

#define FA_PATH "/user/flagarm.txt"
#define FA_CHUNK 512u
#define FA_GUARD_MS 800u                                   /* ignore a press this soon after open: the tap that opened the app can release on the button (as Tick fault) */
#define FA_EVERY_MS 500u

typedef struct {
    lv_obj_t *l[5]; lv_timer_t *timer;
    char c[5][TXT_MAX];
    TtLog log;
    hc_u32 t0, at_open;
    unsigned saved, tapped;
} Arm;

static hc_u32 fa_read(void) { return *(volatile hc_u32 *)ARM_FLAG_ADDR; }
static __attribute__((noinline)) void fa_store(void) { *(volatile hc_u32 *)ARM_FLAG_ADDR = (hc_u32)ARM_MAGIC; }   /* THE write: one aligned str */

static unsigned fa_save(const TtLog *g) {
    i32 fd = f_open(FA_PATH, "w"); unsigned off = 0;
    if (fd < 0) return 0;
    while (off < g->len) {
        unsigned k = g->len - off > FA_CHUNK ? FA_CHUNK : g->len - off;
        if (f_write(fd, g->buf + off, k) != (i32)k) { f_close(fd); return 0; }
        off += k;
    }
    f_close(fd); return 1;
}
static void fa_load(Arm *p) {
    i32 fd = f_open(FA_PATH, "r"); unsigned got = 0;
    tt_init(&p->log);
    if (fd < 0) return;
    while (got < TT_BUF) { i32 r = f_read(fd, p->log.buf + got, TT_BUF - got); if (r <= 0) break; got += (unsigned)r; }
    f_close(fd);
    tt_adopt(&p->log, got);
}
static void fa_show(Arm *p) {
    char b[TXT_MAX], *q; const char *e = b + TXT_MAX - 1; hc_u32 v = fa_read();
    q = nd_put(b, e, "flag "); *nd_num(q, e, v, 16, 8) = 0; set_txt(p->l[1], p->c[1], b);
    set_txt(p->l[2], p->c[2], fa_state(v));
    q = nd_put(b, e, "open "); *nd_num(q, e, p->at_open, 16, 8) = 0; set_txt(p->l[3], p->c[3], b);
    set_txt(p->l[4], p->c[4], !p->saved ? "log NOT SAVED" : p->tapped ? "tapped, log saved" : "log saved");
}
static void fa_button(lv_event_t *e) {
    Arm *p = (Arm *)lv_event_get_user_data(e); hc_u32 now = lv_tick_get(), v;
    if (lv_event_get_code(e) != EV_CLICKED || p->tapped || now - p->t0 < FA_GUARD_MS) return;
    p->tapped = 1;
    fa_store();
    v = fa_read();
    fa_add(&p->log, now, FA_ARM, v); p->saved = fa_save(&p->log);
    fa_show(p);
}
static void fa_tick(lv_timer_t *tm) { fa_show((Arm *)timer_user_data(tm)); }
static void *fa_create(lv_obj_t *root) {
    Arm *p = (Arm *)app_malloc(sizeof(Arm)); unsigned i;
    if (!p) return 0;
    fill8(p, 0, sizeof(Arm));
    p->at_open = fa_read();                                /* BEFORE anything else: the value as found */
    p->t0 = lv_tick_get();
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Flag arm test");
    for (i = 1; i < 5; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 40, 240, FT_SMALL, C_WHITE, ALIGN_LEFT, "-");
    mk_pill(root, 6, 330, 244, "Arm flag (writes RAM)", 0, fa_button, p);
    fa_load(p);
    fa_add(&p->log, p->t0, FA_OPEN, p->at_open); p->saved = fa_save(&p->log);
    fa_show(p);
    p->timer = lv_timer_create(fa_tick, FA_EVERY_MS, p);
    return p;
}
static int fa_back(void *state) { (void)state; return 0; }
static void fa_destroy(void *state) {
    Arm *p = (Arm *)state; hc_u32 t;
    if (!p) return;
    if (p->timer) lv_timer_del(p->timer);
    t = lv_tick_get(); while (lv_tick_get() - t < 30u) { }   /* let a callback that was running finish before the code is freed */
    app_free(p);
}
APP_EXPORT(flag_arm, "Flag arm test", 0, fa_create, fa_back, fa_destroy)
