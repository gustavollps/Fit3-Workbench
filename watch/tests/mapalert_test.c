/* Host test of mapalert.h: the one run alert rule shared by the Map app's strip and its resident vibration worker. */
#include <assert.h>
#include <stdio.h>
#include "../mapalert.h"

static int ev(MaState *s, const MaCfg *c, md_u32 pct, md_u32 m, md_u32 *v) { MaSample x; x.valid = 1; x.percent = pct; x.done_m = m; return ma_eval(s, c, &x, v); }

int main(void) {
    MaCfg pc = { MC_F_ALL, 25, 0 }, mc = { MC_F_ALL, 25, 500 }, off = { 0, 0, 0 }; MaState s; MaSample bad = { 0, 0, 0 }; md_u32 v = 0;
    /* percent steps: the first sample is a baseline (what is already passed is not announced) */
    ma_init(&s, 0); assert(s.lap == 1);
    assert(ev(&s, &pc, 30, 300, &v) == MA_NONE);
    assert(ev(&s, &pc, 49, 490, &v) == MA_NONE);
    assert(ev(&s, &pc, 50, 500, &v) == MA_STEP && v == 50);
    assert(ev(&s, &pc, 51, 510, &v) == MA_NONE);
    assert(ev(&s, &pc, 48, 480, &v) == MA_NONE && ev(&s, &pc, 52, 520, &v) == MA_NONE);   /* back and forward again: no repeat */
    assert(ev(&s, &pc, 74, 740, &v) == MA_NONE);                     /* not yet 75: the step is crossed at 75 */
    assert(ev(&s, &pc, 80, 800, &v) == MA_STEP && v == 75);
    assert(ev(&s, &pc, 99, 990, &v) == MA_NONE);
    /* a lap: from >= 75 % to <= 25 %; the 0 % step that comes with the wrap is folded into the lap */
    assert(ev(&s, &pc, 2, 20, &v) == MA_LAP && v == 2 && s.lap == 2);
    assert(ev(&s, &pc, 20, 200, &v) == MA_NONE);
    assert(ev(&s, &pc, 26, 260, &v) == MA_STEP && v == 25);
    /* a lap wrap that lands past a step announces the lap only, and the step it landed past is taken */
    assert(ev(&s, &pc, 90, 900, &v) == MA_STEP && v == 75);
    assert(ev(&s, &pc, 25, 250, &v) == MA_LAP && v == 3 && ev(&s, &pc, 30, 300, &v) == MA_NONE);
    /* laps off: a wrap is a plain jump back, and the steps behind it are not announced again */
    { MaCfg nl = { MC_F_VIBRATE, 25, 0 }; ma_init(&s, 1);
      assert(ev(&s, &nl, 90, 0, &v) == MA_NONE && ev(&s, &nl, 5, 0, &v) == MA_NONE && s.lap == 1);
      assert(ev(&s, &nl, 30, 0, &v) == MA_NONE); }                   /* last stays 3 from the 90 % baseline: 25 % is behind it */
    /* unknown progress resets: the next sample is a new baseline */
    ma_init(&s, 1); assert(ev(&s, &pc, 10, 100, &v) == MA_NONE);
    assert(ma_eval(&s, &pc, &bad, &v) == MA_NONE && !s.has_prev);
    assert(ev(&s, &pc, 60, 600, &v) == MA_NONE && ev(&s, &pc, 76, 760, &v) == MA_STEP && v == 75);
    /* metres: every 500 m along the route, whatever the percent */
    ma_init(&s, 1); assert(ev(&s, &mc, 1, 120, &v) == MA_NONE);
    assert(ev(&s, &mc, 3, 499, &v) == MA_NONE);
    assert(ev(&s, &mc, 3, 500, &v) == MA_STEP && v == 500);
    assert(ev(&s, &mc, 4, 990, &v) == MA_NONE && ev(&s, &mc, 4, 1001, &v) == MA_STEP && v == 1000);
    assert(ev(&s, &mc, 3, 900, &v) == MA_NONE && ev(&s, &mc, 4, 1100, &v) == MA_NONE);  /* GPS jitter back and forth: once */
    assert(ev(&s, &mc, 30, 2600, &v) == MA_STEP && v == 2500);       /* a long gap announces the latest step only */
    /* step alerts off (0 %, no metres): only laps */
    { MaCfg lo = { MC_F_ALL, 0, 0 }; ma_init(&s, 1);
      assert(ev(&s, &lo, 10, 0, &v) == MA_NONE && ev(&s, &lo, 60, 0, &v) == MA_NONE && ev(&s, &lo, 80, 0, &v) == MA_NONE);
      assert(ev(&s, &lo, 1, 0, &v) == MA_LAP && v == 2); }
    /* the setting changed mid-run: only what comes next is announced */
    ma_init(&s, 1); assert(ev(&s, &pc, 30, 3000, &v) == MA_NONE);
    ma_rebase(&s, &mc); assert(s.last == 6);
    assert(ev(&s, &mc, 32, 3200, &v) == MA_NONE && ev(&s, &mc, 35, 3500, &v) == MA_STEP && v == 3500);
    /* vibrations */
    assert(ma_buzzes(&pc, MA_STEP) == 1 && ma_buzzes(&pc, MA_LAP) == 2 && ma_buzzes(&pc, MA_NONE) == 0);
    assert(ma_buzzes(&off, MA_STEP) == 0 && ma_buzzes(&off, MA_LAP) == 0);
    assert(ma_done_m(1000, 250) == 750 && ma_done_m(1000, 1200) == 0);
    puts("mapalert_test passed");
    return 0;
}
