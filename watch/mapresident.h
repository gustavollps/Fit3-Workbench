/* The Map's resident alert worker (docs/map-app.md, "Background alerts"; footprint: docs/band-hardware.md, "Map alert worker").
   A small RTOS thread that outlives the Map app and vibrates at run alerts while the app's LVGL tick does not run (app closed or
   screen off). After each such vibration it turns the screen on and asks for the Map app back, as the Sets timer does
   (docs/resident-services.md "Remote start of a band app"): the worker bumps wake_seq, and mr_wake_tick, a GUI-thread timer in the same copied
   code, opens the Map's hub slot unless the Map's tick ran after the request (it is already on screen).

   - Shared state: one MapResident block on the app heap, found again through the slot word MR_SLOT_ADDR (the RAM copy of the zero
     flash word MR_SLOT_FLASH, docs/firmware-map.md "Free flash and its allocation"; cleared by every reset).
   - Code: only the worker function is copied (watch/map_app.c mr_thread, alone in section .text.mapres, at most MR_CODE_MAX bytes,
     position independent by construction and checked at attach), not the whole Map image.
   - One rule: the app's strip and the worker both run ma_eval (mapalert.h) on r->st; whoever evaluates takes r->lock first
     (try-lock, never a wait), so each crossing alerts once, and the evaluator vibrates.
   - The worker evaluates only while armed and while the app's heartbeat r->beat is older than MR_STALE_MS; it then reads its own feed:
     MAP_DIR "/mappos.bin" (GPS), or continues the no-GPS estimate the app handed over (time or steps).
   - The app re-reads r->wevals: when the worker evaluated, the app takes back the estimate and the lap before it goes on.
   mr_step is pure and host-tested (watch/tests/mapresident_test.c); the thread loop and attach are in watch/map_app.c. */
#ifndef FIT3_MAPRESIDENT_H
#define FIT3_MAPRESIDENT_H
#include "mapalert.h"
#include "mappos.h"
#include "mapoffline.h"
#include "maproute.h"

#define MR_MAGIC 0x3152504du          /* "MPR1" */
#define MR_ABI 5u                     /* 3: `signal`, the worker parks while nothing is active (mr_park); 4: the wake fields; 5: path[32] for the app data folder */
#define MR_SLOT_ADDR 0x200f6bf0u      /* RAM = flash - 0x0c2b8d1c (reset copy) */
#define MR_SLOT_FLASH 0x2c3af90cu     /* must read 0 in the flashed image, or the worker is not used */
#define MR_CODE_MAX 0x1000u            /* the copied worker code (a build output, checked at attach); map_app.c refuses a larger slice */
#define MR_STACK 4096u                /* the worker's RTOS stack (it calls the firmware's file functions) */
#define MR_PRIORITY 10
#define MR_PERIOD_MS 1000u            /* active feed: check once per second */
#define MR_IDLE_PERIOD_MS 4000u       /* no active feed or disarmed */
#define MR_STALE_MS 2000u             /* the app's tick runs every 10 ms; silent this long = closed or screen off */
#define MR_GPS_FRESH_MS 60000u        /* the app hands over the GPS feed only if a new fix came within this time */
#define MR_WAKE_MS 200u               /* mr_wake_tick's GUI timer period */
#define MR_WAKE_WAIT_MS 400u          /* after the screen is on, the Map's own tick has this long to show it is on screen */
#define MR_BARRIER() __sync_synchronize()
enum { MR_FEED_NONE = 0, MR_FEED_GPS = 1, MR_FEED_TIME = 2, MR_FEED_STEPS = 3 };
enum { MR_LOCK_FREE = 0, MR_LOCK_APP = 1, MR_LOCK_WORKER = 2 };

typedef struct {
    md_u32 magic, abi, size;
    volatile md_u32 armed;            /* written by the app: 1 while a run may alert; the Map's Exit clears it */
    volatile md_u32 beat;             /* the app's tick time, written every tick */
    volatile md_u32 lock;             /* MR_LOCK_*: the evaluator of r->st (and of the fields below) */
    volatile md_u32 wevals;           /* +1 for each worker evaluation: the app takes the state back when it changed */
    MaCfg cfg; MaState st;
    md_u32 feed, map_crc, need_crc, route_m, total16, speed, stride, off_t, pos_seq;
    MoTrack off; MoSteps steps;
    md_u32 pos_last, overlay_seq, overlay_n; int overlay_scale;
    md_u8 overlay_pts[4u * MR_MAX_POINTS]; /* own geometry: no pointers into MapApp */
    md_u32 buzz2, buzz2_at, wbuzz;     /* the pending second lap vibration; worker vibrations (diagnostic) */
    char path[32], mode[4], name[12];  /* the feed path, "r" and the thread name live here: the copied code holds no pointers */
    void *code, *thread; md_u32 code_size;
    void *volatile signal;            /* binary semaphore (rtos.h), or 0: the idle worker (mr_park) waits on it without a timeout; the app gives it when mr_active turns on */
    volatile md_u32 wake_seq;         /* +1 by the worker at each vibration it makes: a request to bring the Map app back */
    md_u32 wake_seen, wake_pending, wake_stage, wake_since, wake_slot;   /* GUI thread only (mr_wake_tick and the app); wake_slot 1..16, 0 = unknown */
    void *wake_timer;                 /* the GUI timer running mr_wake_tick from the copied code; created once by the app */
    char hub_path[20], app_name[24];  /* /user/hub/aNN.f3x of wake_slot and the Map's F3X name: mr_wake_tick checks the slot still holds it */
    struct { const char *name; md_u32 attr_bits; void *cb_mem; md_u32 cb_size; void *stack_mem; md_u32 stack_size; int priority; md_u32 tz_module, reserved; } attr;
} MapResident;
/* the permanent footprint bound (struct + code slice); the RTOS stack MR_STACK comes on top */
#define MR_FOOTPRINT (sizeof(MapResident) + MR_CODE_MAX + MR_STACK)
typedef char mr_size_bound[(sizeof(MapResident) + MR_CODE_MAX + MR_STACK <= 10u * 1024u) ? 1 : -1];

static inline int mr_try_lock(MapResident *r, md_u32 who) { return __sync_bool_compare_and_swap(&r->lock, (md_u32)MR_LOCK_FREE, who); }
static inline void mr_unlock(MapResident *r) { MR_BARRIER(); r->lock = MR_LOCK_FREE; }
/* the worker is the evaluator: armed, and the app's tick has been silent for MR_STALE_MS */
static inline int mr_due(const MapResident *r, md_u32 now) { return r->armed && (int)(now - r->beat) >= (int)MR_STALE_MS; }
/* a feed that can move the run on its own: phone fixes, or a playing time/step estimate (only the app starts or stops the playing) */
static inline int mr_active(const MapResident *r) {
    return r->armed && (r->feed == MR_FEED_GPS || ((r->feed == MR_FEED_TIME || r->feed == MR_FEED_STEPS) && r->off.playing));
}
/* nothing can change until the app publishes again (disarmed by Exit, no feed, or a paused/unstarted estimate) and no second lap vibration is due:
   the worker parks on its semaphore; the app gives it when mr_active turns on (docs/resident-services.md "Park the workers") */
static inline int mr_park(const MapResident *r) { return !mr_active(r) && !r->buzz2; }
static inline md_u32 mr_period(const MapResident *r) { return mr_active(r) ? MR_PERIOD_MS : MR_IDLE_PERIOD_MS; }

/* One worker evaluation (call with the lock held). `b`/`n` = the bytes read from the feed file (GPS feed), `steps_ok`/`count` = the step
   counter (steps feed). Returns MA_* and *value as ma_eval. Dedups GPS fixes by sequence and applies the app's map checks; continues the
   no-GPS estimate as offline_tick does (wrapping at the end of the route when laps are on). */
static inline int mr_step(MapResident *r, md_u32 now, const md_u8 *b, md_u32 n, int steps_ok, md_u32 count, md_u32 *value) {
    MaSample x;
    if (r->feed == MR_FEED_GPS) {
        MpFix f;
        if (!n || !mp_parse(b, n, &f) || (f.has_map ? f.map_crc != r->map_crc : r->need_crc != 0u) || f.seq == r->pos_seq) return MA_NONE;
        r->pos_seq = f.seq; r->pos_last = now;
        if (r->overlay_n) {
            f.has_progress = mr_project(r->overlay_pts, r->overlay_n, r->overlay_scale, r->route_m,
                                        f.x16, f.y16, f.accuracy_m, r->st.has_prev, r->st.prev_pct,
                                        &f.percent, &f.remaining_m);
        }
        x.valid = f.has_progress; x.percent = f.percent; x.done_m = ma_done_m(r->route_m, f.remaining_m);
    } else if (r->feed == MR_FEED_TIME || r->feed == MR_FEED_STEPS) {
        md_u32 t = r->total16, d;
        if (r->feed == MR_FEED_TIME) mo_advance(&r->off, now - r->off_t, r->speed, t);
        else mo_steps_sample(&r->off, &r->steps, steps_ok, count, r->stride, t);
        r->off_t = now;
        if ((r->cfg.flags & MC_F_LAPS) && t && r->off.distance16 >= t) { r->off.distance16 = 0; r->off.rem = 0; r->off.playing = 1; mo_steps_rebase(&r->steps); }
        if (!t) return MA_NONE;
        d = r->off.distance16;
        x.valid = 1; x.percent = (mo_fraction(d, t) * 100u) >> 16; x.done_m = ma_done_m(r->route_m, (t - d) / 16u);
    } else return MA_NONE;
    r->wevals++;
    return ma_eval(&r->st, &r->cfg, &x, value);
}
#endif
