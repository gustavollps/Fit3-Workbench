/* The Map's run alert rule (docs/map-app.md, "Run alerts"): one function decides, from a progress sample, whether a step alert or a lap
   alert is due. The app's strip and the resident vibration worker (mapresident.h) both call ma_eval on the one shared MaState, so there is
   a single rule and one alert per crossing. Freestanding, no allocation, host-tested (watch/tests/mapalert_test.c). */
#ifndef FIT3_MAPALERT_H
#define FIT3_MAPALERT_H
#include "mapcfg.h"

#define MA_FN static __attribute__((unused))
#define MA_LAP_HIGH 75u           /* a lap: the previous sample at or above this percent ... */
#define MA_LAP_LOW 25u            /* ... and this one at or below this percent (the route wrapped) */
#define MA_BUZZ_GAP_MS 450u       /* a lap alert vibrates twice: the second this much after the first */
enum { MA_NONE = 0, MA_STEP = 1, MA_LAP = 2 };

/* flags: MC_F_*; the step: every `metres` along the route when not 0, else every `pct` percent (0 = no step alerts) */
typedef struct { md_u32 flags, pct, metres; } MaCfg;
/* one progress sample: valid = the progress is known; percent 0..100; done_m = metres along the route */
typedef struct { md_u32 valid, percent, done_m; } MaSample;
/* the previous sample, the last announced step index of this lap, the lap number (1 first) */
typedef struct { md_u32 has_prev, prev_pct, prev_m, last, lap; } MaState;

MA_FN md_u32 ma_index(const MaCfg *c, md_u32 percent, md_u32 done_m) {
    if (c->metres) return done_m / c->metres;
    return c->pct ? percent / c->pct : 0u;
}
MA_FN void ma_init(MaState *s, md_u32 lap) { s->has_prev = 0; s->prev_pct = 0; s->prev_m = 0; s->last = 0; s->lap = lap ? lap : 1u; }
/* The step setting changed: from now on announce only what comes next. */
MA_FN void ma_rebase(MaState *s, const MaCfg *c) { s->last = s->has_prev ? ma_index(c, s->prev_pct, s->prev_m) : 0u; }
/* MA_NONE, MA_STEP (*value = the crossed step in percent or metres) or MA_LAP (*value = the new lap number).
   - The first valid sample (after open, reopen or unknown progress) is only a baseline: what is already passed is not announced.
   - A lap needs MC_F_LAPS and a wrap from >= MA_LAP_HIGH % to <= MA_LAP_LOW %; a step passed together with the wrap is folded into the lap.
   - A step fires once per index and only while moving forward, so the advance/reverse buttons and GPS jitter do not repeat it. */
MA_FN int ma_eval(MaState *s, const MaCfg *c, const MaSample *x, md_u32 *value) {
    int ev = MA_NONE; md_u32 idx;
    if (!x->valid) { s->has_prev = 0; s->last = 0; return MA_NONE; }
    idx = ma_index(c, x->percent, x->done_m);
    if (!s->has_prev) s->last = idx;
    else if ((c->flags & MC_F_LAPS) && s->prev_pct >= MA_LAP_HIGH && x->percent <= MA_LAP_LOW) { s->lap++; s->last = idx; *value = s->lap; ev = MA_LAP; }
    else if ((c->metres || c->pct) && idx > s->last && (c->metres ? x->done_m > s->prev_m : x->percent > s->prev_pct)) {
        s->last = idx; *value = c->metres ? idx * c->metres : idx * c->pct; ev = MA_STEP;
    }
    s->has_prev = 1; s->prev_pct = x->percent; s->prev_m = x->done_m;
    return ev;
}
/* How many vibrations an event asks for with these settings: 0, 1 (step) or 2 (lap; the second MA_BUZZ_GAP_MS later). */
MA_FN md_u32 ma_buzzes(const MaCfg *c, int ev) { return !(c->flags & MC_F_VIBRATE) || ev == MA_NONE ? 0u : ev == MA_LAP ? 2u : 1u; }
/* metres along the route from its length and the metres left (both as the ring text uses them) */
MA_FN md_u32 ma_done_m(md_u32 route_m, md_u32 remaining_m) { return route_m > remaining_m ? route_m - remaining_m : 0u; }
#endif
