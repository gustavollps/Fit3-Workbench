/* Sets timer: choose series and rest, then track which series you are on and
   count the rest down between them. Prototype; logic in sets.h (host-tested).
   Setup:   Series [-] 3 [+], Rest [-] 2:00 [+], Work time [-] Off [+], Start.
   Working: "Series 2 of 3", time in this series, "Rest" (or "Finish" on the last).
            With a work time set, the big digits count down and the series ends by itself
            at 0:00 (three pulses, then Rest or "Workout done"); Rest/Finish still ends it early.
   Rest:    countdown, "Next: series 3 of 3", "Skip rest" (starts the next series at once).
   Ready:   at 0:00 the rest is over but nothing starts by itself: "Series 3 of 3",
            the time past the rest counting up in the big digits (orange),
            "Tap Working", a "Working" pill. Three pulses at once and again every 2 s
            (ST_ALERT_PERIOD_MS) for up to 30 s (ST_ALERT_CAP_MS), then silent; the
            screen keeps waiting. Working starts the next series, timed from the tap.
            The screen stays on during the whole workout (the band cannot vibrate with the screen off).
   Back during a workout returns to setup. The choice is saved on Start (16 bytes; an old 12-byte file still loads). */
#include "ui.h"
#include "tile_app.h"
#include "sets.h"

#define keep_screen_on() F(0x2c224f2c, void, (void))()   /* docs/details.md: call on every tick */
#define screen_off_disable(on) F(0x2c224d60, void, (int))(on)   /* 1: the firmware never turns the screen off by itself (wrist lowered, timeout) */
#define SETS_PATH "/user/sets.sav"
#define SETS_MAGIC 0x32544553u                            /* "SET2": series, rest, work time */
#define SETS_MAGIC_V1 0x31544553u                         /* "SET1": series, rest only */
typedef struct { u32 magic; u32 total; u32 rest_s; u32 work_s; } SetsFile;
typedef struct { u32 magic; u32 total; u32 rest_s; } SetsFileV1;
typedef struct {
    SetsState m;
    lv_obj_t *setup, *run;
    lv_obj_t *s_minus, *s_plus, *r_minus, *r_plus, *w_minus, *w_plus, *start, *l_series, *l_rest, *l_work;
    lv_obj_t *title, *big, *sub, *action, *l_action;
    lv_timer_t *timer;
    u8 held;                               /* 1 while screen-off is disabled for the workout */
    u8 big_small;                          /* 1 while the big time uses FT_POINT (done screen) */
    char t_series[TXT_MAX], t_rest[TXT_MAX], t_work[TXT_MAX], t_title[TXT_MAX], t_big[TXT_MAX], t_sub[TXT_MAX], t_action[TXT_MAX];
} Sets;

static void sets_render(Sets *s) {
    char b[TXT_MAX], *p; u32 now=lv_tick_get(); u8 small;
    if (s->m.phase==ST_SETUP) {
        lv_obj_clear_flag(s->setup, FL_HIDDEN); lv_obj_add_flag(s->run, FL_HIDDEN);
        putn(b, s->m.total, 1); set_txt(s->l_series, s->t_series, b);
        fmt_dur(b, s->m.rest_s); set_txt(s->l_rest, s->t_rest, b);
        if (s->m.work_s) fmt_dur(b, s->m.work_s); else put(b, "Off");
        set_txt(s->l_work, s->t_work, b);
        set_bg_color(s->w_minus, s->m.work_s ? C_BTN : C_BTN_OFF);
        set_bg_color(s->w_plus, s->m.work_s<ST_WORK_MAX ? C_BTN : C_BTN_OFF);
        set_bg_color(s->s_minus, s->m.total>ST_SERIES_MIN ? C_BTN : C_BTN_OFF);
        set_bg_color(s->s_plus, s->m.total<ST_SERIES_MAX ? C_BTN : C_BTN_OFF);
        set_bg_color(s->r_minus, s->m.rest_s>ST_REST_MIN ? C_BTN : C_BTN_OFF);
        set_bg_color(s->r_plus, s->m.rest_s<ST_REST_MAX ? C_BTN : C_BTN_OFF);
        return;
    }
    lv_obj_add_flag(s->setup, FL_HIDDEN); lv_obj_clear_flag(s->run, FL_HIDDEN);
    /* FT_HUGE (86 px, digits and ":-/" only, so no "+") fits "59:59" in 256 px; a
       workout total or a forgotten READY overrun can reach "1:02:00", so those use
       the 44 px font. Switch only on change. */
    small=(u8)(s->m.phase==ST_DONE || st_overrun(&s->m, now)>=3600u);
    if (small != s->big_small) {
        s->big_small=small;
        set_text_font(s->big, s->big_small ? FT_POINT : FT_HUGE);
    }
    if (s->m.phase==ST_DONE) {
        set_txt(s->title, s->t_title, "Workout done");
        fmt_dur(b, st_elapsed(&s->m, now)); set_txt(s->big, s->t_big, b);
        p=putn(b, s->m.total, 1); put(p, " series done");
        set_txt(s->sub, s->t_sub, b);
        set_text_color(s->big, C_WHITE);
        set_txt(s->l_action, s->t_action, "Again"); set_bg_color(s->action, C_BTN);
        return;
    }
    p=put(b, "Series "); p=putn(p, s->m.series+(s->m.phase==ST_READY ? 1u : 0u), 1); p=put(p, " of "); putn(p, s->m.total, 1);
    set_txt(s->title, s->t_title, b);
    if (s->m.phase==ST_WORK) {
        fmt_dur(b, s->m.work_s ? st_work_left(&s->m, now) : st_elapsed(&s->m, now)); set_txt(s->big, s->t_big, b);
        set_text_color(s->big, C_WHITE);
        set_txt(s->sub, s->t_sub, s->m.work_s ? "Time left" : "Working");
        set_txt(s->l_action, s->t_action, s->m.series>=s->m.total ? "Finish" : "Rest");
        set_bg_color(s->action, s->m.series>=s->m.total ? C_WARN : C_BTN);
    } else if (s->m.phase==ST_READY) {
        fmt_dur(b, st_overrun(&s->m, now)); set_txt(s->big, s->t_big, b);   /* time past the rest */
        set_text_color(s->big, C_WARN);
        set_txt(s->sub, s->t_sub, "Tap Working");
        set_txt(s->l_action, s->t_action, "Working"); set_bg_color(s->action, C_WARN);
    } else {
        fmt_dur(b, st_rest_left(&s->m, now)); set_txt(s->big, s->t_big, b);
        set_text_color(s->big, C_SERVE);
        p=put(b, "Next: series "); putn(p, s->m.series+1u, 1);
        set_txt(s->sub, s->t_sub, b);
        set_txt(s->l_action, s->t_action, "Skip rest"); set_bg_color(s->action, C_BTN_OFF);
    }
}
static void sets_click(lv_event_t *e) {
    Sets *s=(Sets *)lv_event_get_user_data(e); lv_obj_t *t=lv_event_get_target(e); u32 now=lv_tick_get();
    if (lv_event_get_code(e)!=EV_CLICKED) return;
    if (t==s->s_minus) st_series_add(&s->m, -1);
    else if (t==s->s_plus) st_series_add(&s->m, 1);
    else if (t==s->r_minus) st_rest_add(&s->m, -1);
    else if (t==s->r_plus) st_rest_add(&s->m, 1);
    else if (t==s->w_minus) st_work_add(&s->m, -1);
    else if (t==s->w_plus) st_work_add(&s->m, 1);
    else if (t==s->start) {
        SetsFile f; f.magic=SETS_MAGIC; f.total=s->m.total; f.rest_s=s->m.rest_s; f.work_s=s->m.work_s;
        blob_save(SETS_PATH, &f, sizeof f);
        st_start(&s->m, now);
    }
    else if (t==s->action) {
        if (s->m.phase==ST_WORK) st_series_done(&s->m, now);
        else if (s->m.phase==ST_REST) st_skip_rest(&s->m, now);
        else if (s->m.phase==ST_READY) st_working(&s->m, now);
        else if (s->m.phase==ST_DONE) st_reset(&s->m);
    }
    motor_once(1, 1);
    sets_render(s);
}
/* A sleeping screen also stops the vibration motor, so the screen stays on for the whole workout. Resetting the
   timeout is not enough: after a wrist raise the firmware uses a 4 s timer that keepalive ignores, and lowering
   the wrist turned the screen off. Disable screen-off while working, restore it on setup, done and exit. */
static void sets_hold(Sets *s, u8 on) {
    if (s->held==on) return;
    s->held=on; screen_off_disable(on);
}
static void sets_tick(lv_timer_t *t) {
    Sets *s=(Sets *)timer_user_data(t);
    u32 now=lv_tick_get();
    sets_hold(s, (u8)(s->m.phase!=ST_SETUP && s->m.phase!=ST_DONE));
    if (s->held) keep_screen_on();
    /* work time or rest over, then every ST_ALERT_PERIOD_MS until Working (capped): three pulses.
       A very late tick can end the work time and the rest: one burst for both. */
    {
        int buzz=st_tick(&s->m, now);
        if (buzz) st_tick(&s->m, now);
        if (buzz || st_alert_due(&s->m, now)) motor_once(4, 1);
    }
    sets_hold(s, (u8)(s->m.phase!=ST_SETUP && s->m.phase!=ST_DONE));
    if (s->m.phase!=ST_SETUP) sets_render(s);
}
static lv_obj_t *sets_value_row(Sets *s, lv_obj_t *parent, i32 y, const char *name, lv_obj_t **minus, lv_obj_t **plus, lv_obj_t **value) {
    mk_text(parent, 0, y, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, name);
    *minus=mk_pill(parent, 6, y+28, 64, "-", 0, sets_click, s);
    *plus=mk_pill(parent, 186, y+28, 64, "+", 0, sets_click, s);
    *value=mk_text(parent, 70, y+32, 116, FT_NAME, C_WHITE, ALIGN_CENTER, "");
    return *value;
}
static void *sets_create(lv_obj_t *root) {
    Sets *s=(Sets *)app_malloc(sizeof(Sets)); SetsFile f; int tl; i32 h, py;
    if (!s) return 0;
    fill8(s, 0, sizeof(Sets));
    tl=in_tile(root); root=tile_root(root);            /* in a tile: clear of the carousel page dots */
    h=SCREEN_H-(tl ? TILE_TOP_PAD : 0); py=tl ? 318 : 330;     /* a tile's frame is 382 px tall: the bottom pill ends at frame y 369 there (Hub layout unchanged) */
    SetsFileV1 f1;
    if (blob_load(SETS_PATH, &f, sizeof f) && f.magic==SETS_MAGIC) {
        st_init(&s->m, (st_u8)(f.total<=255 ? f.total : 0), (st_u16)(f.rest_s<=0xffff ? f.rest_s : 0));
        st_set_work(&s->m, f.work_s);
    } else if (blob_load(SETS_PATH, &f1, sizeof f1) && f1.magic==SETS_MAGIC_V1)
        st_init(&s->m, (st_u8)(f1.total<=255 ? f1.total : 0), (st_u16)(f1.rest_s<=0xffff ? f1.rest_s : 0));
    else st_init(&s->m, 3, 120);
    s->setup=mk_box(root, 0, 0, 256, h, 0, C_BLACK);
    mk_text(s->setup, 0, 8, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Sets timer");
    sets_value_row(s, s->setup, 34, "Series", &s->s_minus, &s->s_plus, &s->l_series);
    sets_value_row(s, s->setup, 122, "Rest between", &s->r_minus, &s->r_plus, &s->l_rest);
    sets_value_row(s, s->setup, 210, "Work time", &s->w_minus, &s->w_plus, &s->l_work);
    s->start=mk_pill(s->setup, 6, py, 244, "Start", 0, sets_click, s);
    s->run=mk_box(root, 0, 0, 256, h, 0, C_BLACK);
    s->title=mk_text(s->run, 0, 40, 256, FT_NAME, C_WHITE, ALIGN_CENTER, "");
    s->big=mk_text(s->run, 0, 110, 256, FT_HUGE, C_WHITE, ALIGN_CENTER, "0:00");
    s->sub=mk_text(s->run, 0, 240, 256, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    s->action=mk_pill(s->run, 6, py, 244, "", &s->l_action, sets_click, s);
    s->timer=lv_timer_create(sets_tick, 200, s);
    sets_render(s);
    return s;
}
static int sets_back(void *state) {
    Sets *s=(Sets *)state;
    if (!s || s->m.phase==ST_SETUP) return 0;          /* leave the app */
    st_reset(&s->m); sets_hold(s, 0); sets_render(s); return 1;         /* workout -> setup */
}
static void sets_destroy(void *state) {
    Sets *s=(Sets *)state; if (!s) return; sets_hold(s, 0); if (s->timer) lv_timer_del(s->timer); app_free(s);
}
APP_EXPORT(sets_timer, "Sets timer", 0, sets_create, sets_back, sets_destroy)
