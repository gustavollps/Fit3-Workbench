#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../level.h"
static void feed(LevelState *m, int n, int x, int y, int z, unsigned *ev) { for (int i = 0; i < n; i++) *ev |= lv_block(m, x, y, z, 100); }
int main(void) {
    LevelState m; unsigned ev;
    /* milli(): float bits */
    { float f[] = { 0.012f, -0.003f, -1.0f, 9.875f, 100.0f, 0.5f, -2.25f, 0.0f, 1234.5f, 0.0004f }; int want[] = { 12, -3, -1000, 9875, 100000, 500, -2250, 0, 1234500, 0 };
      for (unsigned i = 0; i < sizeof f / sizeof *f; i++) { unsigned b; memcpy(&b, &f[i], 4); int g = lv_milli(b); assert(abs(g - want[i]) <= (want[i] > 100000 ? 100 : 1)); } }
    /* atan against libm: every 0.05 degree of a 0..90 sweep, error below 0.02 degree */
    for (int i = 0; i <= 1800; i++) { double a = i * 0.05 * M_PI / 180; unsigned num = (unsigned)lround(sin(a) * 10000), den = (unsigned)lround(cos(a) * 10000);
        int got = (int)lv_atan_cd(num, den); double want = atan2(num, den) * 18000 / M_PI; assert(fabs(got - want) <= 3.0); }
    assert(lv_atan_cd(0, 0) == 0 && lv_atan_cd(5, 0) == 9000 && lv_atan_cd(1000, 1000) == 4500 && lv_atan_cd(0, 10) == 0);
    /* tilt of x at 1 m/s^2 on 9.8 of gravity: 5.83 degrees */
    assert(abs(lv_tilt_cd(1000, 0, -9800) - 583) <= 2 && abs(lv_tilt_cd(-1000, 0, 9800) + 583) <= 2);
    assert(lv_tilt_cd(0, 5, 5) == 0);
    /* inclination of the screen: matches acos(|z| / |a|), is the same either side up, and does not change when the band is turned about z */
    assert(lv_incl_cd(0, 0, -9800) == 0 && lv_incl_cd(0, 0, 9800) == 0 && lv_incl_cd(9800, 0, 0) == 9000 && lv_incl_cd(0, 0, 0) == 0);
    for (int i = 0; i < 360; i += 7) for (int j = 1; j <= 89; j += 4) {
        double inc = j * M_PI / 180, rot = i * M_PI / 180, g = 9800;
        int x = (int)lround(g * sin(inc) * cos(rot)), y = (int)lround(g * sin(inc) * sin(rot)), z = (int)lround(-g * cos(inc));
        int got = (int)lv_incl_cd(x, y, z); assert(abs(got - j * 100) <= 8);
        assert(abs((int)lv_incl_cd(x, y, -z) - got) <= 1);
    }
    /* x and y tilts of a 10 degree inclination at 0, 45 and 90 degrees of rotation: (10, 0), (about 7, about 7), (0, 10) */
    { double g = 9800, inc = 10 * M_PI / 180; int rots[3] = { 0, 45, 90 };
      for (int r = 0; r < 3; r++) { double rot = rots[r] * M_PI / 180; int x = (int)lround(g * sin(inc) * cos(rot)), y = (int)lround(g * sin(inc) * sin(rot)), z = (int)lround(-g * cos(inc));
        assert(abs((int)lv_incl_cd(x, y, z) - 1000) <= 5); } }
    /* live: smoothing converges */
    lv_init(&m, 0, 0, 0); ev = 0; feed(&m, 40, 1000, -500, -9800, &ev);
    { int x, y, z; lv_view(&m, &x, &y, &z); assert(abs(x - 1000) <= 4 && abs(y + 500) <= 4 && z == -9800 && ev == 0); }
    /* hold: 29 still blocks do not lock, the 30th does, and the lock is the window mean */
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_hold(&m);
    feed(&m, 29, 1000, 0, -9800, &ev); assert(!(ev & LV_EV_LOCKED) && m.state == LV_HOLD);   /* the first block starts the window and counts */
    feed(&m, 1, 1000, 0, -9800, &ev); assert((ev & LV_EV_LOCKED) && m.state == LV_LOCKED && m.lock[0] == 1000);
    { int x, y, z; lv_view(&m, &x, &y, &z); assert(x == 1000 && z == -9800); feed(&m, 50, 0, 0, -9800, &ev); lv_view(&m, &x, &y, &z); assert(x == 1000); }   /* stays locked */
    lv_cancel(&m); assert(m.state == LV_LIVE);
    /* hold: a bump restarts the window */
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_hold(&m);
    feed(&m, 20, 1000, 0, -9800, &ev); feed(&m, 1, 1300, 0, -9800, &ev); feed(&m, 28, 1300, 0, -9800, &ev);
    assert(!(ev & LV_EV_LOCKED)); feed(&m, 1, 1300, 0, -9800, &ev); assert(ev & LV_EV_LOCKED && m.lock[0] == 1300);
    /* hold: slow noise inside the threshold still locks, and the mean is exact to the noise */
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_hold(&m);
    for (int i = 0; i < 40; i++) ev |= lv_block(&m, 500 + (i % 2 ? 30 : -30), 20, -9800 + (i % 3) * 10, 100);
    assert(ev & LV_EV_LOCKED && abs(m.lock[0] - 500) <= 30);
    /* calibration: true tilt (500, 300), offset (200, -150): A = true + o, B (turned 180 degrees) = -true + o */
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_cal(&m);
    feed(&m, 30, 700, 150, -9800, &ev); assert((ev & LV_EV_CAL_A) && m.state == LV_CALB);
    ev = 0; feed(&m, 40, 700, 150, -9800, &ev); assert(!(ev & LV_EV_CAL_DONE) && m.state == LV_CALB);   /* not turned: no calibration */
    ev = 0; feed(&m, 1, 0, 0, -9800, &ev); feed(&m, 40, -300, -450, -9800, &ev);
    assert((ev & LV_EV_CAL_DONE) && m.cal_ok && abs(m.ox - 200) <= 1 && abs(m.oy + 150) <= 1 && m.state == LV_LIVE);
    ev = 0; feed(&m, 60, 700, 150, -9800, &ev);                                                      /* corrected live view = true tilt */
    { int x, y, z; lv_view(&m, &x, &y, &z); assert(abs(x - 500) <= 3 && abs(y - 300) <= 3); }
    lv_clear_cal(&m); { int x, y, z; lv_view(&m, &x, &y, &z); assert(abs(x - 700) <= 3); }
    /* calibration with the other side up is refused */
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_cal(&m); feed(&m, 32, 700, 150, -9800, &ev); feed(&m, 1, 0, 0, 9800, &ev); ev = 0; feed(&m, 40, -300, -450, 9800, &ev);
    assert((ev & LV_EV_CAL_FAIL) && !m.cal_ok && m.state == LV_LIVE);
    /* saved calibration is applied from the start; garbage offsets are clamped */
    lv_init(&m, 1, 99999999, -5); assert(m.cal_ok && m.ox == LV_CLAMP && m.oy == -5);
    /* settings: defaults, clamping, steps */
    lv_init(&m, 0, 0, 0); assert(m.thr == 200 && m.need == 3000);
    lv_set_still(&m, 5, 3); assert(m.thr == 20 && m.need == 1000); lv_set_still(&m, 99999, 99999); assert(m.thr == 1000 && m.need == 10000);
    lv_set_still(&m, 200, 3000);
    assert(lv_thr_step(&m, 1) && m.thr == 300 && lv_thr_step(&m, 1) && m.thr == 500 && lv_thr_step(&m, -1) && m.thr == 300);
    lv_set_still(&m, 1000, 3000); assert(!lv_thr_step(&m, 1) && m.thr == 1000);
    lv_set_still(&m, 20, 3000); assert(!lv_thr_step(&m, -1) && m.thr == 20);
    lv_set_still(&m, 170, 3000); assert(lv_thr_step(&m, 1) && m.thr == 200); lv_set_still(&m, 170, 3000); assert(lv_thr_step(&m, -1) && m.thr == 150);   /* an off-table value steps to its neighbours */
    lv_set_still(&m, 200, 10000); assert(!lv_need_step(&m, 1) && m.need == 10000 && lv_need_step(&m, -1) && m.need == 9000);
    lv_set_still(&m, 200, 1000); assert(!lv_need_step(&m, -1) && m.need == 1000);
    /* a looser limit tolerates a bump that a tight one restarts; a shorter hold time locks sooner */
    lv_init(&m, 0, 0, 0); lv_set_still(&m, 500, 1000); ev = 0; lv_start_hold(&m);
    feed(&m, 5, 1000, 0, -9800, &ev); feed(&m, 1, 1300, 0, -9800, &ev); feed(&m, 3, 1000, 0, -9800, &ev); assert(!(ev & LV_EV_LOCKED));
    feed(&m, 1, 1000, 0, -9800, &ev); assert(ev & LV_EV_LOCKED && abs(m.lock[0] - 1030) <= 5);          /* 10 blocks, one of them 300 off: mean 1030 */
    lv_init(&m, 0, 0, 0); lv_set_still(&m, 100, 1000); ev = 0; lv_start_hold(&m);
    feed(&m, 5, 1000, 0, -9800, &ev); feed(&m, 1, 1300, 0, -9800, &ev); feed(&m, 8, 1300, 0, -9800, &ev); assert(!(ev & LV_EV_LOCKED)); feed(&m, 1, 1300, 0, -9800, &ev); assert(ev & LV_EV_LOCKED);
    /* a vibrating surface: blocks scatter +-150 around the truth. Locks with the default 0.20 limit and gives the true mean; never locks with 0.10 */
    { int jit[] = { 120, -150, 90, -60, 150, -120, 30, -90, 140, -140 };
      lv_init(&m, 0, 0, 0); ev = 0; lv_start_hold(&m); for (int i = 0; i < 60; i++) ev |= lv_block(&m, 700 + jit[i % 10], 0, -9800, 100);
      assert((ev & LV_EV_LOCKED) && abs(m.lock[0] - 700) <= 40);
      lv_init(&m, 0, 0, 0); lv_set_still(&m, 100, 3000); ev = 0; lv_start_hold(&m); for (int i = 0; i < 300; i++) ev |= lv_block(&m, 700 + jit[i % 10], 0, -9800, 100);
      assert(!(ev & LV_EV_LOCKED)); }
    /* shake meter */
    lv_init(&m, 0, 0, 0); ev = 0; feed(&m, 20, 1000, 0, -9800, &ev); assert(m.dev == 0); feed(&m, 1, 1250, 0, -9800, &ev); assert(m.dev == 250);
    /* calibration still works with a loose limit when the turn is detected by movement */
    lv_init(&m, 0, 0, 0); lv_set_still(&m, 1000, 3000); ev = 0; lv_start_cal(&m); feed(&m, 30, 700, 150, -9800, &ev); assert(ev & LV_EV_CAL_A);
    ev = 0; feed(&m, 40, 700, 150, -9800, &ev); assert(!(ev & LV_EV_CAL_DONE));
    feed(&m, 1, 300, 0, -9800, &ev); feed(&m, 40, -300, -450, -9800, &ev); assert(ev & LV_EV_CAL_DONE);
    /* timing is in milliseconds: the same 3 s whether the screen task delivers blocks every 100 ms or every 333 ms */
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_hold(&m);
    for (int i = 0; i < 9; i++) { ev |= lv_block(&m, 800, 0, -9800, 333); }
    assert(!(ev & LV_EV_LOCKED));
    ev |= lv_block(&m, 800, 0, -9800, 333); assert(ev & LV_EV_LOCKED && m.lock[0] == 800);
    lv_init(&m, 0, 0, 0); ev = 0; lv_start_hold(&m);
    for (int i = 0; i < 2; i++) { ev |= lv_block(&m, 800, 0, -9800, 1000); }
    assert(!(ev & LV_EV_LOCKED)); ev |= lv_block(&m, 800, 0, -9800, 1000); assert(ev & LV_EV_LOCKED);
    puts("level_test ok"); return 0;
}
