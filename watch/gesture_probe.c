/* Gesture probe (test app, docs/gestures.md): records labelled accelerometer and gyroscope takes to find out how strong the arm gestures are, what
   exercise and walking look like, and how low the sample rate may go. Measuring tool for watch/gesture.h, not a product.

   Top button: what to record (tap = next). Record: 2 s to get ready, then the take. A gesture take lasts 12.5 s and vibrates five times: do the
   gesture once after each. Exercise and Walk record 30 s without cues. Screen off records 30 s and lets the screen go dark. Rate test asks the hub for each
   rate of gp_rates and records 4 s of it. The lower left button sets the rate of the other takes. Every take is saved to GL_PATH.

   The sensor callback runs on the sensor-hub task: it only converts, detects and stores into the app's own block, found through a mailbox word (a
   `const volatile` array in the app image, i.e. RAM: an app has no writable globals). It makes no firmware call except reading the tick. */
#include "ui.h"
#include "tile_app.h"
#include "rtos.h"
#include "gesture.h"
#include "gesturelog.h"

#define keep_screen_on()           F(0x2c224f2c, void, (void))()
#define screen_off_disable(on)     F(0x2c224d60, void, (int))(on)
#define sensor_subscribe(id, cb)   F(0x2c0f036c, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_unsubscribe(id, cb) F(0x2c0f03f0, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_set_rate(id, v)     F(0x2c0f04a0, u32, (u32, u32, u32))(id, v, 0)
#define SENSOR_MASK                (*(volatile u32 *)0x20109f08)
#define GP_BARRIER()               __sync_synchronize()
#define GP_STOCK_RATE 100u         /* what the stock code asks for; put back on exit */
#define GP_TICK_MS 50u
#define GP_CUES 5u
#define GP_CUE_MS 2500u            /* gesture takes: one vibration every 2.5 s */

enum { GP_IDLE, GP_READY, GP_REC };
typedef struct {
    /* written by the callback */
    volatile u32 count, live_peak, bursts, last_burst, rec_n, rec_turn, live_turn, rec_peak, rec_bursts, rec_last;
    volatile u32 rec_on;                       /* set by the screen task, cleared by whichever ends the take */
    /* screen task only, or set while rec_on is 0 */
    u32 rec_t0, rec_dur, rec_first;
    GsDetector det;
    u32 state, t_state, ui_ticks, cue, label, rate_i, cur_rate, sub, no_sensor, run_i, held, clear_arm, save_bad, hz, hz_n, hz_t, t_draw, shown_peak, shown_turn, gyro;
    lv_obj_t *b_label, *b_rec, *b_rate, *b_clear, *c_label, *c_rec, *c_rate, *c_clear, *l[5];
    char t_label[TXT_MAX], t_rec[TXT_MAX], t_rate[TXT_MAX], t_clear[TXT_MAX], t[5][TXT_MAX];
    lv_timer_t *timer;
    GlFile f;
} Probe;

static const volatile u32 mailbox[2] __attribute__((section(".rodata.mailbox"))) = { 0x4d424f58u };
#define MBW(i) (*(volatile u32 *)&mailbox[i])

static const char *gp_name(u32 i) {
    switch (i) { case GL_PUNCH2: return "Punch x2"; case GL_SHAKE3: return "Shake x3"; case GL_TWIST2: return "Twist x2"; case GL_FLICK: return "Arm flick";
        case GL_EXERCISE: return "Exercise"; case GL_WALK: return "Walk"; case GL_DARK: return "Screen off"; default: return "Rate test"; }
}
static u32 gp_rates(u32 i) { switch (i) { case 0: return 100; case 1: return 50; case 2: return 25; case 3: return 20; case 4: return 12; case 5: return 10; default: return 0; } }
static u32 gp_dur(u32 label) { return label == GL_RATES ? 4000u : label >= GL_EXERCISE ? 30000u : GP_CUES * GP_CUE_MS; }

/* runs on the sensor-hub task */
static void gp_cb(const u8 *s) {
    Probe *p = (Probe *)MBW(1); i32 v[3]; u32 k, b = 0, m, gyro = s[0] == 1;
    if (!p || s[0] > 1) return;
    for (k = 0; k < 3; k++) v[k] = gs_scale(*(const u32 *)(s + 8 + 4 * k), gyro ? GL_TURN_MUL : 100u);
    if (gyro) { i32 x = v[0] / 16, y = v[1] / 16, z = v[2] / 16; m = gs_isqrt((u32)(x * x + y * y + z * z)); if (m > p->live_turn) p->live_turn = m; }
    else { p->count++; b = gs_feed(&p->det, v[0], v[1], v[2]); m = p->det.mag; if (m > p->live_peak) p->live_peak = m; }
    if (b) { p->last_burst = b; p->bursts++; }
    if (p->rec_on) {
        u32 t = lv_tick_get() - p->rec_t0, at = p->rec_first + p->rec_n;
        if (t >= p->rec_dur || at >= GL_SAMPLES) { p->rec_on = 0; return; }
        p->f.s[at].x = (short)v[0]; p->f.s[at].y = (short)v[1]; p->f.s[at].z = (short)v[2]; p->f.s[at].ms = (u16)(t | (gyro ? GL_GYRO : 0u));
        if (gyro) { if (m > p->rec_turn) p->rec_turn = m; } else if (m > p->rec_peak) p->rec_peak = m;
        if (b) p->rec_bursts++;
        p->rec_last = t; GP_BARRIER(); p->rec_n++;
    }
}

/* Lets a callback that was running finish. It sleeps instead of spinning, so that a sensor-hub task of lower priority gets to run. */
static void gp_wait(u32 ms) { u32 t = lv_tick_get(), i; for (i = 0; i < 100u && lv_tick_get() - t < ms; i++) F(RT_OS_DELAY, u32, (u32))(2); }
static void gp_unsub(Probe *p) { if (p->sub) { p->sub = 0; sensor_unsubscribe(0, gp_cb); if (p->gyro) { p->gyro = 0; sensor_unsubscribe(1, gp_cb); } MBW(1) = 0; gp_wait(30); } }
static void gp_listen(Probe *p, u32 hz) {
    u32 mask = SENSOR_MASK;
    if (p->sub && p->cur_rate == hz) return;
    gp_unsub(p);
    if (!(mask & 0x80000000u) || !(mask & 1u)) { p->no_sensor = 1; return; }
    gs_init(&p->det, hz, GS_HI_DEFAULT); p->cur_rate = hz; p->live_peak = 0; p->bursts = 0;
    GP_BARRIER(); MBW(1) = (u32)p;
    sensor_set_rate(0, hz);
    if (sensor_subscribe(0, gp_cb) == 0) { p->sub = 1; p->no_sensor = 0; p->hz = 0; p->hz_n = p->count; p->hz_t = lv_tick_get();
        if (mask & 2u) { sensor_set_rate(1, hz); p->gyro = sensor_subscribe(1, gp_cb) == 0; } }
    else { MBW(1) = 0; p->no_sensor = 1; }
}
static void gp_save(Probe *p) {
    i32 fd = f_open(GL_PATH, "w"); u32 n = gl_bytes(&p->f), at = 0;
    p->save_bad = 1;
    if (fd < 0) return;
    while (at < n) { i32 w = f_write(fd, (const u8 *)&p->f + at, n - at > 8192u ? 8192u : n - at); if (w <= 0) break; at += (u32)w; }
    f_close(fd); p->save_bad = at != n;
}
static void gp_hold(Probe *p, u32 on) { if (p->held != on) { p->held = on; screen_off_disable((int)on); } }

static void gp_begin(Probe *p) {               /* the take starts now */
    u32 now = lv_tick_get();
    p->rec_first = p->f.h.samples; p->rec_n = 0; p->rec_peak = 0; p->rec_turn = 0; p->rec_bursts = 0; p->rec_last = 0; p->ui_ticks = 0; p->cue = 0;
    p->rec_dur = gp_dur(p->label); p->rec_t0 = now; p->state = GP_REC; p->t_state = now;
    GP_BARRIER(); p->rec_on = 1;
}
static void gp_keep(Probe *p, int partial) {   /* the take is over: add it to the table */
    GlTake *t = &p->f.t[p->f.h.takes]; u32 took = lv_tick_get() - p->rec_t0;
    p->rec_on = 0; GP_BARRIER();
    t->label = (u8)p->label; t->rate = (u16)p->cur_rate; t->first = p->rec_first; t->n = p->rec_n;
    t->flags = (u8)((partial ? GL_PARTIAL : 0) | (p->rec_first + p->rec_n >= GL_SAMPLES ? GL_FULL : 0));
    t->dur_ms = partial || took < p->rec_dur ? took : p->rec_dur; t->ui_ticks = p->ui_ticks; t->bursts = p->rec_bursts; t->peak = p->rec_peak; t->turn = p->rec_turn;
    p->f.h.samples += t->n; p->f.h.takes++; p->f.h.mask = SENSOR_MASK;
}
static int gp_room(const Probe *p) { return p->f.h.takes + (p->label == GL_RATES ? 6u : 1u) <= GL_TAKES && p->f.h.samples < GL_SAMPLES; }
static void gp_ready(Probe *p) { p->state = GP_READY; p->t_state = lv_tick_get(); }
static void gp_idle(Probe *p) { p->state = GP_IDLE; gp_hold(p, 1); gp_listen(p, gp_rates(p->rate_i)); }

static void gp_start(Probe *p) {
    if (p->no_sensor || !gp_room(p)) return;
    p->run_i = 0;
    if (p->label == GL_RATES) gp_listen(p, gp_rates(0));
    if (p->label == GL_DARK) { gp_hold(p, 0); gp_begin(p); }      /* no countdown: the screen task stops when the screen does */
    else gp_ready(p);
}
static void gp_step(Probe *p) {
    u32 now = lv_tick_get(), t = now - p->t_state;
    if (p->state == GP_READY && t >= (p->label == GL_RATES ? 1000u : 2000u)) gp_begin(p);
    else if (p->state == GP_REC) {
        p->ui_ticks++;
        if (p->label <= GL_FLICK && p->rec_on && p->cue < GP_CUES && t >= p->cue * GP_CUE_MS) { p->cue++; motor_once(1, 1); }
        if (p->rec_on && t < p->rec_dur + 200u) return;           /* without samples the callback never ends the take: the clock does */
        gp_keep(p, 0);
        if (p->label == GL_RATES && gp_rates(++p->run_i)) { gp_listen(p, gp_rates(p->run_i)); if (!p->no_sensor) { gp_ready(p); return; } }
        gp_idle(p); gp_save(p); motor_once(4, 1);
    }
}
static void gp_stop(Probe *p) {
    if (p->state == GP_REC) { gp_keep(p, 1); gp_idle(p); gp_save(p); }
    else if (p->state == GP_READY) { int had = p->run_i > 0; gp_idle(p); if (had) gp_save(p); }
}

static char *gp_ms2(char *b, u32 v) { b = putn(b, v / 100u, 1); *b++ = '.'; return putn(b, v / 10u % 10u, 1); }
static void gp_draw(Probe *p) {
    char b[48], *q; u32 now = lv_tick_get(), t = now - p->t_state;
    set_txt(p->c_label, p->t_label, gp_name(p->label));
    set_txt(p->c_rec, p->t_rec, p->state == GP_IDLE ? "Record" : "Stop");
    q = putn(b, gp_rates(p->rate_i), 1); put(q, " Hz"); set_txt(p->c_rate, p->t_rate, b);
    set_txt(p->c_clear, p->t_clear, p->clear_arm ? "Sure?" : "Clear");
    if (p->no_sensor) put(b, "No sensor");
    else if (p->state == GP_READY) put(b, "Get ready");
    else if (p->state == GP_REC && p->label <= GL_FLICK) { q = put(b, "Gesture "); q = putn(q, p->cue, 1); q = put(q, " of "); putn(q, GP_CUES, 1); }
    else if (p->state == GP_REC && p->label == GL_DARK) put(b, "Let the screen go off");
    else if (p->state == GP_REC) { q = put(b, "Recording "); q = putn(q, t < p->rec_dur ? (p->rec_dur - t + 999u) / 1000u : 0u, 1); put(q, " s"); }
    else if (p->save_bad) put(b, "Save failed");
    else if (!gp_room(p)) put(b, "Log full: read it, Clear");
    else if (p->f.h.takes) { const GlTake *k = &p->f.t[p->f.h.takes - 1u]; q = put(b, "Saved, peak "); gp_ms2(q, k->peak); }
    else put(b, "Pick one, then Record");
    set_txt(p->l[0], p->t[0], b);
    q = put(b, "Now "); q = gp_ms2(q, p->shown_peak); if (p->gyro) { q = put(q, " turn "); putn(q, p->shown_turn, 1); } else put(q, " no gyro"); set_txt(p->l[1], p->t[1], b);
    if (p->bursts) { q = put(b, "Last: "); q = putn(q, p->last_burst, 1); q = put(q, " strokes "); gp_ms2(q, p->det.last_peak); } else put(b, "Last: none");
    set_txt(p->l[2], p->t[2], b);
    q = put(b, "Asked "); q = putn(q, p->cur_rate, 1); q = put(q, " got "); q = putn(q, p->hz, 1); put(q, " Hz"); set_txt(p->l[3], p->t[3], b);
    q = put(b, "Takes "); q = putn(q, p->f.h.takes, 1); q = put(q, ", used "); q = putn(q, p->f.h.samples * 100u / GL_SAMPLES, 1); put(q, "%"); set_txt(p->l[4], p->t[4], b);
}
static void gp_tick(lv_timer_t *tm) {
    Probe *p = (Probe *)timer_user_data(tm); u32 now = lv_tick_get(), w;
    if (!(p->state == GP_REC && p->label == GL_DARK)) keep_screen_on();
    gp_step(p);
    w = now - p->hz_t;
    if (w >= 1000u && w < 0x80000000u) { p->hz = ((p->count - p->hz_n) * 1000u + w / 2u) / w; p->hz_n = p->count; p->hz_t = now; }
    if (now - p->t_draw >= 250u) { p->t_draw = now; p->shown_peak = p->live_peak; p->live_peak = 0; p->shown_turn = p->live_turn; p->live_turn = 0; gp_draw(p); }
}
static void gp_click(lv_event_t *e) {
    Probe *p = (Probe *)lv_event_get_user_data(e); lv_obj_t *o = lv_event_get_target(e); u32 arm = 0;
    if (lv_event_get_code(e) != EV_CLICKED) return;
    if (o == p->b_rec) { if (p->state == GP_IDLE) gp_start(p); else gp_stop(p); }
    else if (p->state == GP_IDLE) {
        if (o == p->b_label) p->label = (p->label + 1u) % GL_LABELS;
        else if (o == p->b_rate) { p->rate_i = gp_rates(p->rate_i + 1u) ? p->rate_i + 1u : 0u; gp_listen(p, gp_rates(p->rate_i)); }
        else if (o == p->b_clear) { if (p->clear_arm) { p->f.h.takes = 0; p->f.h.samples = 0; gp_save(p); } else arm = 1; }
    }
    p->clear_arm = arm; gp_draw(p);
}
static void gp_load(Probe *p) {
    i32 fd = f_open(GL_PATH, "r"); u32 got = 0;
    if (fd >= 0) { while (got < sizeof(GlFile)) { i32 r = f_read(fd, (u8 *)&p->f + got, sizeof(GlFile) - got); if (r <= 0) break; got += (u32)r; } f_close(fd); }
    if (!gl_valid(&p->f, got)) { fill8(&p->f, 0, sizeof(GlHead) + sizeof p->f.t); p->f.h.magic = GL_MAGIC; }
}
static void *gp_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); u32 i;
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    MBW(1) = 0;
    root = tile_root(root);
    mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Gesture probe");
    p->b_label = mk_pill(root, 6, 36, 244, "", &p->c_label, gp_click, p);
    p->b_rec = mk_pill(root, 6, 94, 244, "", &p->c_rec, gp_click, p); set_bg_color(p->b_rec, C_WIN);
    for (i = 0; i < 5; i++) p->l[i] = mk_text(root, 0, 154 + (i32)i * 34, 256, FT_SMALL, i ? C_WHITE : C_A, ALIGN_CENTER, "");
    p->b_rate = mk_pill(root, 6, 330, 118, "", &p->c_rate, gp_click, p);
    p->b_clear = mk_pill(root, 132, 330, 118, "", &p->c_clear, gp_click, p);
    gp_load(p); gp_idle(p); gp_draw(p);
    p->timer = lv_timer_create(gp_tick, GP_TICK_MS, p);
    return p;
}
static int gp_back(void *state) { Probe *p = (Probe *)state; if (!p || p->state == GP_IDLE) return 0; gp_stop(p); gp_draw(p); return 1; }
static void gp_destroy(void *state) {
    Probe *p = (Probe *)state; int save;
    if (!p) return;
    if (p->timer) lv_timer_del(p->timer);
    if (p->sub) { sensor_set_rate(0, GP_STOCK_RATE); if (p->gyro) sensor_set_rate(1, GP_STOCK_RATE); }
    gp_unsub(p);
    save = p->state != GP_IDLE && (p->state == GP_REC || p->run_i > 0);
    if (p->state == GP_REC) gp_keep(p, p->rec_last + 1000u < p->rec_dur);      /* the firmware may close the app while the screen is off */
    if (save) gp_save(p);
    gp_hold(p, 0);
    app_free(p);
}
APP_EXPORT(gesture_probe, "Gesture probe", 0, gp_create, gp_back, gp_destroy)
