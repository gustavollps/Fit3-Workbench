/* Tick test (docs/tick-test.md): shows and logs the firmware clock lv_tick_get (0x2c288ef4, ms), the clock the GPS pin's 20-minute uptime gate reads, so that a REAL band can answer:
   is it boot-relative (restarts near 0 after a reboot), does it keep counting through screen-off / sleep / AOD, and what raw value (width/wrap) is seen. Nothing is measured by this file: it only records.
   Ordinary hub app, no firmware patch, sends nothing, changes no setting.

   The screen shows the tick in ms and h:mm:ss, updated every second, and the line counter. On open, and then about every 10 s while the app runs, one short line goes to /user/ticktest.txt (format and
   bounds in ticktest.h: the last 60 lines, under 2 KB, normally about 1 KB, rewritten with one f_open "w" and 512-byte f_write calls). Each open writes an "app opened" line first, so the first reading after a reboot
   is identifiable; the existing file is read at open and kept, so lines from before a reboot stay. No RTC is read (the project has no verified RTC call; docs/details.md in the toolkit: unknown signature): the real
   time is whatever the user notes down. The app does not keep the screen on, so the band may sleep as it normally does. Read the file with `scripts/band-install read /user/ticktest.txt`. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "ticktest.h"

#define TT_PATH "/user/ticktest.txt"
#define TT_EVERY_MS 10000u
#define TT_CHUNK 512u
#ifdef TICK_FAULT
/* "Tick fault" (watch/tick_fault.c includes this file with TICK_FAULT): the same app plus ONE button that, on a deliberate tap only, logs "<n> <tick> - FAULT TRIGGERED", waits TF_DELAY_MS so the
   file write is long finished, then executes a permanently undefined instruction (UDF). No memory is read or written by the fault; the other app code is unchanged. See docs/tick-test.md. */
#define TF_GUARD_MS 800u                                   /* ignore a press this soon after open: the tap that opened the app can release on the button */
#define TF_DELAY_MS 1500u
#define TT_NAME "Tick fault"
#else
#define TT_NAME "Tick test"
#endif

typedef struct {
    lv_obj_t *l[5]; lv_timer_t *timer;
    char c[5][TXT_MAX];
    TtLog log;
    hc_u32 last;                                           /* tick of the last line written */
    unsigned saved;
    hc_u32 t0, armed;                                      /* open tick; tick when the fault was armed (0 = not armed; only used with TICK_FAULT) */
} Tick;

static unsigned tk_save(const TtLog *g) {
    i32 fd = f_open(TT_PATH, "w"); unsigned off = 0;
    if (fd < 0) return 0;
    while (off < g->len) {
        unsigned k = g->len - off > TT_CHUNK ? TT_CHUNK : g->len - off;
        if (f_write(fd, g->buf + off, k) != (i32)k) { f_close(fd); return 0; }
        off += k;
    }
    f_close(fd); return 1;
}
static void tk_load(Tick *p) {
    i32 fd = f_open(TT_PATH, "r"); unsigned got = 0;
    tt_init(&p->log);
    if (fd < 0) return;
    while (got < TT_BUF) { i32 r = f_read(fd, p->log.buf + got, TT_BUF - got); if (r <= 0) break; got += (unsigned)r; }
    f_close(fd);
    tt_adopt(&p->log, got);
}
static void tk_show(Tick *p, hc_u32 now) {
    char b[TXT_MAX], *q;
    q = put(b, "ms "); q[tt_dec(q, now)] = 0; set_txt(p->l[1], p->c[1], b);
    tt_hms(b, now); set_txt(p->l[2], p->c[2], b);
    q = put(b, "line "); q = putn(q, p->log.next - 1u, 1); q = put(q, p->saved ? " saved" : " NOT SAVED"); set_txt(p->l[3], p->c[3], b);
}
static void tk_line(Tick *p, hc_u32 now, int opened) {
    tt_add(&p->log, now, opened); p->saved = tk_save(&p->log); p->last = now;
}
#ifdef TICK_FAULT
static void tf_button(lv_event_t *e) {
    Tick *p = (Tick *)lv_event_get_user_data(e); hc_u32 now = lv_tick_get();
    if (lv_event_get_code(e) != EV_CLICKED || p->armed || now - p->t0 < TF_GUARD_MS) return;
    tt_add(&p->log, now, 2); p->saved = tk_save(&p->log); p->last = now;       /* a small write, finished (f_close) before anything else happens */
    if (!p->saved) { set_txt(p->l[4], p->c[4], "NOT SAVED: no fault"); return; }   /* never fault without the marker line on the band */
    p->armed = now ? now : 1u;
    set_txt(p->l[4], p->c[4], "FAULT in 2 s");
}
static void tf_fault(void) { __asm__ volatile("udf #255"); for (;;) { } }   /* UsageFault (undefined instruction); touches no memory; the loop only keeps the compiler from continuing */
#endif
static void tk_tick(lv_timer_t *tm) {
    Tick *p = (Tick *)timer_user_data(tm); hc_u32 now = lv_tick_get();
#ifdef TICK_FAULT
    if (p->armed) { if (now - p->armed >= TF_DELAY_MS) tf_fault(); tk_show(p, now); return; }   /* armed: no more file writes, the fault comes from the timer */
#endif
    if (now - p->last >= TT_EVERY_MS) tk_line(p, now, 0);
    tk_show(p, now);
}
static void *tk_create(lv_obj_t *root) {
    Tick *p = (Tick *)app_malloc(sizeof(Tick)); hc_u32 now; unsigned i;
    if (!p) return 0;
    fill8(p, 0, sizeof(Tick));
    p->t0 = lv_tick_get();
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, TT_NAME);
    for (i = 1; i < 5; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 40, 240, FT_SMALL, C_WHITE, ALIGN_LEFT, "-");
    set_txt(p->l[4], p->c[4], "rtc: not read");
#ifdef TICK_FAULT
    mk_pill(root, 6, 330, 244, "Fault now (reboots band)", 0, tf_button, p);
#endif
    tk_load(p);
    now = lv_tick_get();
    tk_line(p, now, 1);
    tk_show(p, now);
    p->timer = lv_timer_create(tk_tick, 1000, p);
    return p;
}
static int tk_back(void *state) { (void)state; return 0; }
static void tk_destroy(void *state) {
    Tick *p = (Tick *)state; hc_u32 t;
    if (!p) return;
    if (p->timer) lv_timer_del(p->timer);
    t = lv_tick_get(); while (lv_tick_get() - t < 30u) { }   /* let a callback that was running finish before the code is freed */
    app_free(p);
}
#ifdef TICK_FAULT
APP_EXPORT(tick_fault, TT_NAME, 0, tk_create, tk_back, tk_destroy)       /* the f3x builder cannot read the name through the macro: build.py passes --name "Tick fault" */
#else
APP_EXPORT(tick_test, "Tick test", 0, tk_create, tk_back, tk_destroy)
#endif
