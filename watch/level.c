/* Level: a spirit level and tilt reader that uses the band's accelerometer (docs/sensors.md).
   Live:     a bubble, the tilt of the band's x and y axes in degrees, and below them the inclination of
             the screen itself (the angle between the display and the horizontal). Turning the band about its
             z axis changes how that inclination splits between x and y, never its size.
   Hold:     tap Hold, set the band down on what you want to measure and keep it still; after 3 s
             of stillness it vibrates and locks the reading on screen. Lift it and read it.
   Calib:    two holds on the same spot, the band turned 180 degrees (same side up) in between; the
             sensor's x/y offset is removed from every later reading and saved (/user/level.sav).
   Set:      the corner button opens the settings: how far a 100 ms reading may stray before the
             3 s restart (still limit, 0.02 to 1.00 m/s^2) and how long to hold (1 to 10 s), with a
             live shake meter to pick the limit from. Saved in /user/level.sav.
   Signs: x is positive when the band's +x side is higher, same for y. Sensor axes as measured on
   the band (button on the right, display toward you): +y toward the top edge, +z out of the display;
   +x is assumed to point to the right edge (not confirmed). The bubble moves toward the higher side.
   Model and maths: level.h (host-tested).
   The sensor callback runs on the sensor-hub task and only accumulates sums into a mailbox
   (a `const volatile` array in the app image, i.e. RAM, written through a cast: an app has no
   writable globals). The screen task reads it under a sequence counter. */
#include "ui.h"
#include "tile_app.h"
#include "level.h"

#define keep_screen_on()           F(0x2c224f2c, void, (void))()
#define screen_off_disable(on)     F(0x2c224d60, void, (int))(on)   /* 1: the firmware never blanks the screen (wrist, face-down, timeout) */
#define sensor_subscribe(id, cb)   F(0x2c0f036c, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_unsubscribe(id, cb) F(0x2c0f03f0, u32, (u32, void (*)(const u8 *), u32))(id, cb, 0)
#define sensor_set_rate(id, v)     F(0x2c0f04a0, u32, (u32, u32, u32))(id, v, 0)
#define SENSOR_MASK                (*(volatile u32 *)0x20109f08)
/* A level needs a few readings a second, not the 100 Hz the stock code asks for: every sample costs a message from the sensor hub and a callback.
   set_rate(0, 10) is an untried value (the probe only measured 100 -> ~99 Hz, so the unit looks like Hz); if no sample arrives within 2 s the app falls back to 100. */
#define LEVEL_RATE 10
#define LEVEL_RATE_FALLBACK 100
#define LEVEL_PATH "/user/level.sav"
#define LEVEL_MAGIC 0x324c564cu                      /* "LVL2": calibration + still limit + hold time */
#define LEVEL_MAGIC1 0x314c564cu                     /* "LVL1": calibration only (older file) */
typedef struct { u32 magic, cal_ok; i32 ox, oy, thr; u32 need; } LevelFile;

/* mailbox: [0] marker, [1] seq (odd while the callback writes), [2] n, [3..5] sums of x, y, z in thousandths */
enum { MB_SEQ = 1, MB_N = 2, MB_SUM = 3 };
static const volatile u32 mailbox[6] __attribute__((section(".rodata.mailbox"))) = { 0x4d424f58u };
#define MBW(i) (*(volatile u32 *)&mailbox[i])

/* runs on the sensor-hub task */
static void level_cb(const u8 *s) {
    u32 k;
    if (s[0] != 0) return;
    MBW(MB_SEQ) = MBW(MB_SEQ) + 1;
    for (k = 0; k < 3; k++) MBW(MB_SUM + k) = MBW(MB_SUM + k) + (u32)lv_milli(*(const u32 *)(s + 8 + 4 * k));
    MBW(MB_N) = MBW(MB_N) + 1;
    MBW(MB_SEQ) = MBW(MB_SEQ) + 1;
}

typedef struct {
    LevelState m;
    u32 prev_n, prev_sum[3], subscribed, no_sensor, last_ev, ev_at;
    u32 cfg_open, last_blk, last_draw, t_sub, rate_set, rw_n, rw_t, hz; i32 peak, dot_x, dot_y, sh_tx, sh_ty, sh_incl, sh_peak; u8 held; u8 sh_init; u8 v_set, v_right, v_cfg, dot_lock;
    lv_obj_t *dot, *l_x, *l_y, *l_incl, *l_status, *b_left, *b_right, *c_left, *c_right;
    lv_obj_t *l_rate, *b_set, *cfg, *t_minus, *t_plus, *n_minus, *n_plus, *b_back, *l_thr, *l_need, *l_shake;
    char t_x[TXT_MAX], t_y[TXT_MAX], t_incl[TXT_MAX], t_status[TXT_MAX], t_left[TXT_MAX], t_right[TXT_MAX], t_thr[TXT_MAX], t_need[TXT_MAX], t_shake[TXT_MAX], t_rate[TXT_MAX];
    lv_timer_t *timer;
    TileSwipe sw;                                    /* tile_app.h: a right swipe in a tile closes Set / cancels a hold, as level_back in the Hub */
    i32 dot_cy;                                      /* y of the bubble when centred: 104, 2 px higher in a tile */
} Level;

static char *put_signed(char *b, i32 v, u32 div, u32 decimals) {
    u32 a = (u32)(v < 0 ? -v : v);
    *b++ = v < 0 ? '-' : '+'; b = putn(b, a / div, 1); *b++ = '.'; return putn(b, a % div, (int)decimals);
}
static char *put_unsigned(char *b, u32 v, u32 div, u32 decimals) { b = putn(b, v / div, 1); *b++ = '.'; return putn(b, v % div, (int)decimals); }
static void level_save(Level *s) {
    LevelFile f; f.magic = LEVEL_MAGIC; f.cal_ok = s->m.cal_ok; f.ox = s->m.ox; f.oy = s->m.oy; f.thr = s->m.thr; f.need = s->m.need;
    blob_save(LEVEL_PATH, &f, sizeof f);
}

/* the screen is redrawn on the band's slow display, and setting a flag or a style invalidates the object even when nothing changes: touch an object only when its state changes */
static void level_show(lv_obj_t *o, u8 *cache, u8 want) {
    if (*cache == want) return;
    *cache = want;
    if (want) lv_obj_clear_flag(o, FL_HIDDEN); else lv_obj_add_flag(o, FL_HIDDEN);
}
static void level_render(Level *s) {
    char b[TXT_MAX], sb[TXT_MAX], *q; i32 x, y, z, tx, ty, px, py; u32 now = lv_tick_get(); const char *st;
    lv_view(&s->m, &x, &y, &z);
    tx = lv_tilt_cd(x, y, z); ty = lv_tilt_cd(y, x, z);
    /* live readings always jitter in the last digit: a number is only redrawn when it moves by more than the noise (0.05 degree, 0.02 m/s^2) */
    { i32 inc = (i32)lv_incl_cd(x, y, z);
      if (!s->sh_init || s->m.state == LV_LOCKED || lv_abs(tx - s->sh_tx) >= 5) s->sh_tx = tx;
      if (!s->sh_init || s->m.state == LV_LOCKED || lv_abs(ty - s->sh_ty) >= 5) s->sh_ty = ty;
      if (!s->sh_init || s->m.state == LV_LOCKED || lv_abs(inc - s->sh_incl) >= 5) s->sh_incl = inc;
      if (!s->sh_init || lv_abs(s->peak - s->sh_peak) >= 20) s->sh_peak = s->peak;
      s->sh_init = 1; }
    put_signed(b, s->sh_tx, 100, 2); set_txt(s->l_x, s->t_x, b);
    put_signed(b, s->sh_ty, 100, 2); set_txt(s->l_y, s->t_y, b);
    if (s->m.state == LV_HOLD || s->m.state == LV_CALA || s->m.state == LV_CALB) {
        q = put(b, "Shake "); q = put_unsigned(q, (u32)s->sh_peak / 10u, 100, 2); q = put(q, " limit "); put_unsigned(q, (u32)s->m.thr / 10u, 100, 2);
    } else {
        q = put(b, "Incl "); q = put_unsigned(q, (u32)s->sh_incl, 100, 2); put(q, " deg");
    }
    set_txt(s->l_incl, s->t_incl, b);
    px = s->sh_tx * 8 / 100; py = -(s->sh_ty * 8 / 100);            /* +y is the top edge of the display */
    px = px > 68 ? 68 : px < -68 ? -68 : px; py = py > 68 ? 68 : py < -68 ? -68 : py;
    if (px != s->dot_x || py != s->dot_y) { s->dot_x = px; s->dot_y = py; lv_obj_set_pos(s->dot, 116 + px, s->dot_cy + py); }
    if ((s->m.state == LV_LOCKED) != s->dot_lock) { s->dot_lock = s->m.state == LV_LOCKED; set_bg_color(s->dot, s->dot_lock ? C_B : C_A); }
    if (s->no_sensor) st = "No sensor";
    else if (s->ev_at && now - s->ev_at < 2500u && s->last_ev == LV_EV_CAL_DONE) st = "Calibrated";
    else if (s->ev_at && now - s->ev_at < 2500u && s->last_ev == LV_EV_CAL_FAIL) st = "Same side up!";
    else if (s->m.state == LV_LOCKED) st = "Locked";
    else if (s->m.state == LV_CALB && !s->m.moved) st = "Turn 180 deg";
    else if (s->m.state == LV_HOLD || s->m.state == LV_CALA || s->m.state == LV_CALB) {
        q = put(sb, s->m.state == LV_HOLD ? "Keep still " : s->m.state == LV_CALA ? "Cal 1: still " : "Cal 2: still ");
        q = putn(q, s->m.still / 1000u, 1); *q++ = '.'; putn(q, s->m.still / 100u % 10u, 1); st = sb;
    }
    else st = s->m.cal_ok ? "Live, calibrated" : "Live";
    set_txt(s->l_status, s->t_status, st);
    set_txt(s->c_left, s->t_left, s->m.state == LV_LIVE ? "Hold" : s->m.state == LV_LOCKED ? "Again" : "Cancel");
    set_txt(s->c_right, s->t_right, s->m.state == LV_LIVE ? (s->m.cal_ok ? "Clear cal" : "Calib") : s->m.state == LV_LOCKED ? "Done" : "");
    level_show(s->b_right, &s->v_right, !(s->m.state == LV_CALA || s->m.state == LV_CALB || s->m.state == LV_HOLD));
    level_show(s->b_set, &s->v_set, s->m.state == LV_LIVE);
    level_show(s->cfg, &s->v_cfg, (u8)(s->cfg_open != 0));
    if (s->cfg_open) {
        put_unsigned(b, (u32)s->m.thr / 10u, 100, 2); set_txt(s->l_thr, s->t_thr, b);
        q = put_unsigned(b, s->m.need / 100u, 10, 1); put(q, " s"); set_txt(s->l_need, s->t_need, b);
        put_unsigned(b, (u32)s->sh_peak / 10u, 100, 2); set_txt(s->l_shake, s->t_shake, b);
        q = put(b, "Sensor "); q = putn(q, s->hz, 1); put(q, " Hz"); set_txt(s->l_rate, s->t_rate, b);
        set_bg_color(s->t_minus, s->m.thr > LV_THR_MIN ? C_BTN : C_BTN_OFF); set_bg_color(s->t_plus, s->m.thr < LV_THR_MAX ? C_BTN : C_BTN_OFF);
        set_bg_color(s->n_minus, s->m.need > LV_NEED_MIN ? C_BTN : C_BTN_OFF); set_bg_color(s->n_plus, s->m.need < LV_NEED_MAX ? C_BTN : C_BTN_OFF);
    }
}

static void level_click(lv_event_t *e) {
    Level *s = (Level *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    if (t == s->b_set) { if (s->m.state == LV_LIVE) { s->cfg_open = 1; s->peak = 0; motor_once(1, 1); level_render(s); } return; }
    if (s->cfg_open) {
        int ch = 0;
        if (t == s->t_minus) ch = lv_thr_step(&s->m, -1);
        else if (t == s->t_plus) ch = lv_thr_step(&s->m, 1);
        else if (t == s->n_minus) ch = lv_need_step(&s->m, -1);
        else if (t == s->n_plus) ch = lv_need_step(&s->m, 1);
        else if (t == s->b_back) { s->cfg_open = 0; level_save(s); }
        if (ch) level_save(s);
        motor_once(1, 1); level_render(s); return;
    }
    if (s->no_sensor) return;
    motor_once(1, 1);
    if (t == s->b_left) {
        if (s->m.state == LV_LIVE) lv_start_hold(&s->m);
        else if (s->m.state == LV_LOCKED) lv_start_hold(&s->m);
        else lv_cancel(&s->m);
    } else if (t == s->b_right) {
        if (s->m.state == LV_LIVE) { if (s->m.cal_ok) { lv_clear_cal(&s->m); level_save(s); } else lv_start_cal(&s->m); }
        else if (s->m.state == LV_LOCKED) lv_cancel(&s->m);
    }
    s->ev_at = 0;
    level_render(s);
}

/* a consistent snapshot of the mailbox, or 0 when the callback kept writing */
static int level_snapshot(u32 *n, u32 *sum) {
    for (int tries = 0; tries < 4; tries++) {
        u32 s1 = MBW(MB_SEQ);
        if (s1 & 1u) continue;
        *n = MBW(MB_N); sum[0] = MBW(MB_SUM); sum[1] = MBW(MB_SUM + 1); sum[2] = MBW(MB_SUM + 2);
        if (MBW(MB_SEQ) == s1) return 1;
    }
    return 0;
}

static void level_tick(lv_timer_t *tm) {
    Level *s = (Level *)timer_user_data(tm);
    u32 n, sum[3], dn, ev, dt, ev_now = 0; i32 bx, by, bz;
    if (!s->held) { s->held = 1; screen_off_disable(1); }      /* keepalive alone is ignored after a wrist raise; restored in level_destroy */
    keep_screen_on();
    if (!s->subscribed && !s->no_sensor) {
        u32 mask = SENSOR_MASK;
        if (!(mask & 0x80000000u) || !(mask & 1u)) { s->no_sensor = 1; }
        else {
            sensor_set_rate(0, LEVEL_RATE); s->rate_set = LEVEL_RATE;
            if (sensor_subscribe(0, level_cb) == 0) { s->subscribed = 1; s->last_blk = lv_tick_get(); s->t_sub = s->last_blk; s->rw_t = s->last_blk; } else s->no_sensor = 1;
        }
    }
    if (s->subscribed && level_snapshot(&n, sum)) {
        dn = n - s->prev_n;
        if (lv_tick_get() - s->rw_t >= 1000u) { u32 w = lv_tick_get() - s->rw_t; s->hz = (n - s->rw_n) * 1000u / w; s->rw_n = n; s->rw_t += w; }
        if (n == 0 && s->rate_set != LEVEL_RATE_FALLBACK && lv_tick_get() - s->t_sub >= 2000u) { sensor_set_rate(0, LEVEL_RATE_FALLBACK); s->rate_set = LEVEL_RATE_FALLBACK; }
        if (dn >= 2u) {
            bx = (i32)(sum[0] - s->prev_sum[0]) / (i32)dn; by = (i32)(sum[1] - s->prev_sum[1]) / (i32)dn; bz = (i32)(sum[2] - s->prev_sum[2]) / (i32)dn;
            s->prev_n = n; s->prev_sum[0] = sum[0]; s->prev_sum[1] = sum[1]; s->prev_sum[2] = sum[2];
            dt = lv_tick_get() - s->last_blk; s->last_blk += dt; if (dt > 500u) dt = 500u;        /* a stalled screen task must not count a long gap as stillness */
            ev = lv_block(&s->m, bx, by, bz, dt);
            s->peak = s->peak * 9 / 10; if (s->m.dev > s->peak) s->peak = s->m.dev;
            if (ev) {
                ev_now = 1; s->last_ev = ev; s->ev_at = lv_tick_get() | 1u;
                if (ev & (LV_EV_LOCKED | LV_EV_CAL_A | LV_EV_CAL_DONE)) motor_once(4, 1);
                else motor_once(1, 1);
                if (ev & LV_EV_CAL_DONE) level_save(s);
            }
        }
    }
    /* the sensor is read every 100 ms, but the screen is only refreshed about 5 times a second, and at once after an event */
    if (ev_now || lv_tick_get() - s->last_draw >= 200u) { s->last_draw = lv_tick_get(); level_render(s); }
}

static int level_back(void *state);
/* Hub layout as before. In a tile the frame is 382 px tall (tile_config.h TILE_TOP_PAD): the tile variant (Y(hub, tile)) moves the lower part up by up to 16 px, so Hold/Calib and the
   settings' Back end at frame y 378 (screen 398) instead of falling off the bottom */
#define Y(hub, tile) (tl ? (tile) : (hub))
static void *level_create(lv_obj_t *root) {
    Level *s = (Level *)app_malloc(sizeof(Level)); LevelFile f; int ok, tl;
    if (!s) return 0;
    fill8(s, 0, sizeof(Level));
    tl = in_tile(root);
    root = tile_root(root);                                     /* in a tile: clear of the carousel page dots */
    tile_swipe_back(root, &s->sw, level_back, s);               /* in a tile: a right swipe goes back inside the app first */
    for (u32 i = 0; i < 6; i++) MBW(i) = 0;
    MBW(0) = 0x4d424f58u;
    f.thr = LV_THR_DEFAULT; f.need = LV_NEED_DEFAULT;
    if (blob_load(LEVEL_PATH, &f, sizeof f) && f.magic == LEVEL_MAGIC) { }
    else if (blob_load(LEVEL_PATH, &f, 16) && f.magic == LEVEL_MAGIC1) { f.thr = LV_THR_DEFAULT; f.need = LV_NEED_DEFAULT; }
    else { f.magic = 0; f.cal_ok = 0; f.thr = LV_THR_DEFAULT; f.need = LV_NEED_DEFAULT; }
    if (f.magic == LEVEL_MAGIC && f.need <= 100u) f.need *= 100u;      /* the first LVL2 files stored blocks of 100 ms, not ms */
    ok = f.magic != 0 && f.cal_ok;
    lv_init(&s->m, ok, ok ? f.ox : 0, ok ? f.oy : 0);
    lv_set_still(&s->m, f.thr, f.need);
    s->dot_cy = Y(104, 102);
    mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Level");               /* y 6 as the other apps */
    mk_box(root, 48, Y(36, 34), 160, 160, 100, C_CARD);
    mk_box(root, 127, Y(36, 34), 2, 160, 0, C_LINE);
    mk_box(root, 48, Y(115, 113), 160, 2, 0, C_LINE);
    s->dot = mk_box(root, 116, s->dot_cy, 24, 24, 100, C_A);
    mk_text(root, 4, Y(202, 198), 124, FT_SMALL, C_MUTED, ALIGN_CENTER, "X deg");
    mk_text(root, 128, Y(202, 198), 124, FT_SMALL, C_MUTED, ALIGN_CENTER, "Y deg");
    s->l_x = mk_text(root, 4, Y(228, 222), 124, FT_NAME, C_WHITE, ALIGN_CENTER, "+0.00");
    s->l_y = mk_text(root, 128, Y(228, 222), 124, FT_NAME, C_WHITE, ALIGN_CENTER, "+0.00");
    s->l_incl = mk_text(root, 0, Y(270, 262), 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "-");
    s->l_status = mk_text(root, 0, Y(302, 290), 256, FT_SMALL, C_A, ALIGN_CENTER, "-");
    s->b_left = mk_pill(root, 6, Y(342, 326), 118, "Hold", &s->c_left, level_click, s);
    s->b_right = mk_pill(root, 132, Y(342, 326), 118, "Calib", &s->c_right, level_click, s);
    s->b_set = mk_box(root, 188, 0, 64, 36, 100, C_BTN);
    mk_text(s->b_set, 0, 4, 64, FT_SMALL, C_WHITE, ALIGN_CENTER, "Set");
    lv_obj_add_event_cb(s->b_set, level_click, 0, s);
    s->cfg = mk_box(root, 0, 0, 256, SCREEN_H - (tl ? TILE_TOP_PAD : 0), 0, C_BLACK);
    mk_text(s->cfg, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Settings");
    mk_text(s->cfg, 0, Y(44, 40), 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "Still limit m/s2");
    s->t_minus = mk_pill(s->cfg, 6, Y(76, 70), 64, "-", 0, level_click, s);
    s->t_plus = mk_pill(s->cfg, 186, Y(76, 70), 64, "+", 0, level_click, s);
    s->l_thr = mk_text(s->cfg, 70, Y(80, 74), 116, FT_NAME, C_WHITE, ALIGN_CENTER, "");
    mk_text(s->cfg, 0, Y(156, 144), 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "Hold time");
    s->n_minus = mk_pill(s->cfg, 6, Y(188, 176), 64, "-", 0, level_click, s);
    s->n_plus = mk_pill(s->cfg, 186, Y(188, 176), 64, "+", 0, level_click, s);
    s->l_need = mk_text(s->cfg, 70, Y(192, 180), 116, FT_NAME, C_WHITE, ALIGN_CENTER, "");
    mk_text(s->cfg, 0, Y(252, 236), 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "Shake now m/s2");
    s->l_shake = mk_text(s->cfg, 0, Y(274, 258), 256, FT_NAME, C_A, ALIGN_CENTER, "");
    s->l_rate = mk_text(s->cfg, 0, Y(312, 294), 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    s->b_back = mk_pill(s->cfg, 6, Y(342, 326), 244, "Back", 0, level_click, s);
    lv_obj_add_flag(s->cfg, FL_HIDDEN);
    s->v_set = 1; s->v_right = 1; s->v_cfg = 0; s->dot_x = 0; s->dot_y = 0; s->dot_lock = 0;
    s->timer = lv_timer_create(level_tick, 200, s);
    level_tick(s->timer);
    return s;
}
#undef Y
static int level_back(void *state) {
    Level *s = (Level *)state;
    if (!s) return 0;
    if (s->cfg_open) { s->cfg_open = 0; level_save(s); level_render(s); return 1; }
    if (s->m.state == LV_LIVE) return 0;
    lv_cancel(&s->m); level_render(s); return 1;
}
static void level_destroy(void *state) {
    Level *s = (Level *)state; u32 t;
    if (!s) return;
    if (s->held) { s->held = 0; screen_off_disable(0); }
    if (s->timer) lv_timer_del(s->timer);
    if (s->subscribed) { s->subscribed = 0; sensor_unsubscribe(0, level_cb); }
    t = lv_tick_get(); while (lv_tick_get() - t < 30u) { }      /* let a callback that was running finish before the code is freed */
    app_free(s);
}
APP_EXPORT(level, "Level", 0, level_create, level_back, level_destroy)
