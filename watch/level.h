#ifndef FIT3_LEVEL_H
#define FIT3_LEVEL_H
/* Level meter model: freestanding (no libc, no libm, no floats, no globals), host-testable.
   Input: one block mean of the accelerometer, in thousandths of m/s^2 (x, y, z), with the time the block covers in ms
   (about 100, but the screen task may run slower: all timing is in milliseconds, never in block counts).
   LIVE   shows the smoothed tilt.
   HOLD   waits until the band has been still for LV_STILL_BLOCKS blocks, then LOCKS the mean of that window.
   CAL    two holds with a 180 degree turn between them (same side up): the sensor's x/y offset is half
          the sum of the two readings, because the tilt flips sign and the offset does not.
   Angles are hundredths of a degree from a 46-entry tangent table with linear interpolation. */
typedef unsigned char lv_u8;
typedef unsigned int lv_u32;
typedef int lv_i32;
enum { LV_LIVE = 0, LV_HOLD = 1, LV_LOCKED = 2, LV_CALA = 3, LV_CALB = 4 };
enum { LV_EV_LOCKED = 1, LV_EV_CAL_A = 2, LV_EV_CAL_DONE = 4, LV_EV_CAL_FAIL = 8 };
/* Settings (changed on the Level screen): how long the band must be still, and how far a 100 ms block may stray from the mean of the window so far
   before the window restarts. Defaults: 3.0 s and 0.20 m/s^2. */
#define LV_NEED_DEFAULT 3000u       /* ms */
#define LV_NEED_MIN 1000u
#define LV_NEED_MAX 10000u
#define LV_THR_DEFAULT 200          /* thousandths of m/s^2 */
#define LV_THR_MIN 20
#define LV_THR_MAX 1000
#define LV_MOVED_THR 100            /* calibration: a block this far from the window counts as "the band was moved" even when the still limit is looser */
#define LV_CLAMP 30000

typedef struct {
    lv_u8 state, have, moved, cal_ok;
    lv_u32 still;                   /* ms the current still window has lasted */
    lv_u32 cnt;                     /* blocks in the window */
    lv_u32 need;                    /* ms the window must reach to lock */
    lv_i32 thr;                     /* still limit, thousandths of m/s^2 */
    lv_i32 dev;                     /* how far the last block was from the smoothed value (shake meter) */
    lv_i32 sum[3];                  /* running sum of the window */
    lv_i32 smooth[3];
    lv_i32 lock[3];
    lv_i32 cal_a[3];
    lv_i32 ox, oy;                  /* calibration offset (valid when cal_ok) */
} LevelState;

/* IEEE-754 single bits -> thousandths, integer only; saturates at about +-2 million units */
static lv_i32 lv_milli(lv_u32 bits) {
    lv_u32 e = (bits >> 23) & 0xffu, m = (bits & 0x7fffffu) | 0x800000u, v;
    lv_i32 ex = (lv_i32)e - 127;
    if (e == 0 || ex < -10) v = 0;
    else if (ex > 20) v = 2000000000u;
    else if (ex >= 15) v = ((m >> 8) * 1000u) << (ex - 15);
    else { lv_u32 sh = (lv_u32)(15 - ex); v = (((m >> 8) * 1000u) + (1u << (sh - 1))) >> sh; }
    return (bits >> 31) ? -(lv_i32)v : (lv_i32)v;
}
static lv_u32 lv_isqrt(lv_u32 v) { lv_u32 r = 0, bit = 1u << 30; while (bit > v) bit >>= 2; while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; } return r; }
static lv_i32 lv_clamp(lv_i32 v) { return v > LV_CLAMP ? LV_CLAMP : v < -LV_CLAMP ? -LV_CLAMP : v; }
static lv_i32 lv_abs(lv_i32 v) { return v < 0 ? -v : v; }

/* tan(i degrees) * 65536, i = 0..45 */
static const lv_u32 lv_tan[46] = {
    0, 1144, 2289, 3435, 4583, 5734,
    6888, 8047, 9210, 10380, 11556, 12739,
    13930, 15130, 16340, 17560, 18792, 20036,
    21294, 22566, 23853, 25157, 26478, 27818,
    29179, 30560, 31964, 33392, 34846, 36327,
    37837, 39378, 40951, 42560, 44205, 45889,
    47615, 49385, 51202, 53070, 54991, 56970,
    59009, 61113, 63287, 65536,
};
/* atan(num / den) in hundredths of a degree, num >= 0, den >= 0 (den = 0 -> 90 degrees); num and den at most LV_CLAMP*2 */
static lv_u32 lv_atan_cd(lv_u32 num, lv_u32 den) {
    lv_u32 r, i, frac; int flip = 0;
    if (den == 0) return num ? 9000u : 0u;
    if (num > den) { lv_u32 t = num; num = den; den = t; flip = 1; }
    r = (num << 16) / den;                                   /* num <= den: 0..65536 */
    for (i = 0; i < 45 && lv_tan[i + 1] <= r; i++) { }
    frac = i < 45 ? (r - lv_tan[i]) * 100u / (lv_tan[i + 1] - lv_tan[i]) : 0u;
    r = i * 100u + frac;
    return flip ? 9000u - r : r;
}
/* tilt of the axis `n` out of the plane of the other two, signed hundredths of a degree */
static lv_i32 lv_tilt_cd(lv_i32 n, lv_i32 a, lv_i32 b) {
    lv_u32 den, num;
    n = lv_clamp(n); a = lv_clamp(a); b = lv_clamp(b);
    den = lv_isqrt((lv_u32)(a * a) + (lv_u32)(b * b)); num = (lv_u32)lv_abs(n);
    return n < 0 ? -(lv_i32)lv_atan_cd(num, den) : (lv_i32)lv_atan_cd(num, den);
}
/* inclination of the screen: the angle between the screen's normal (the z axis) and the vertical, 0 (flat, either side up) to 90 (upright), in hundredths of a degree.
   It does not depend on how the band is turned about z, which only decides how the inclination splits into the x and y tilts. */
static lv_u32 lv_incl_cd(lv_i32 x, lv_i32 y, lv_i32 z) {
    lv_u32 h; x = lv_clamp(x); y = lv_clamp(y); z = lv_clamp(z);
    h = lv_isqrt((lv_u32)(x * x) + (lv_u32)(y * y));
    return lv_atan_cd(h, (lv_u32)lv_abs(z));
}

static const lv_i32 lv_thr_tab[9] = { 20, 50, 100, 150, 200, 300, 500, 750, 1000 };
static void lv_set_still(LevelState *m, lv_i32 thr, lv_u32 need) {
    m->thr = thr < LV_THR_MIN ? LV_THR_MIN : thr > LV_THR_MAX ? LV_THR_MAX : thr;
    m->need = need < LV_NEED_MIN ? LV_NEED_MIN : need > LV_NEED_MAX ? LV_NEED_MAX : need;
}
/* step the still limit to the next (dir > 0) or previous table value; returns 1 when it changed */
static int lv_thr_step(LevelState *m, int dir) {
    int i, best = 0;
    for (i = 1; i < 9; i++) if (lv_abs(lv_thr_tab[i] - m->thr) < lv_abs(lv_thr_tab[best] - m->thr)) best = i;
    if (dir > 0 && lv_thr_tab[best] <= m->thr) best++;
    else if (dir < 0 && lv_thr_tab[best] >= m->thr) best--;
    if (best < 0 || best > 8) return 0;
    m->thr = lv_thr_tab[best]; return 1;
}
static int lv_need_step(LevelState *m, int dir) {
    lv_u32 n = m->need;
    if (dir > 0) n += 1000u; else if (n > 1000u) n -= 1000u; else n = 0;
    if (n < LV_NEED_MIN || n > LV_NEED_MAX) return 0;
    m->need = n; return 1;
}
static void lv_init(LevelState *m, int cal_ok, lv_i32 ox, lv_i32 oy) {
    lv_u32 i; for (i = 0; i < sizeof *m; i++) ((lv_u8 *)m)[i] = 0;
    lv_set_still(m, LV_THR_DEFAULT, LV_NEED_DEFAULT);
    m->cal_ok = (lv_u8)(cal_ok != 0); m->ox = cal_ok ? lv_clamp(ox) : 0; m->oy = cal_ok ? lv_clamp(oy) : 0;
}
static void lv_restart_window(LevelState *m, const lv_i32 *b, lv_u32 dt) {
    int k; m->still = dt ? dt : 1u; m->cnt = 1; for (k = 0; k < 3; k++) m->sum[k] = b[k];
}
static void lv_cancel(LevelState *m) { m->state = LV_LIVE; m->still = 0; m->cnt = 0; m->moved = 0; }
static void lv_start_hold(LevelState *m) { m->state = LV_HOLD; m->still = 0; m->cnt = 0; m->moved = 0; }
static void lv_start_cal(LevelState *m) { m->state = LV_CALA; m->still = 0; m->cnt = 0; m->moved = 0; }
static void lv_clear_cal(LevelState *m) { m->cal_ok = 0; m->ox = 0; m->oy = 0; }
/* the value a view should show: x and y with the offset removed, z as measured */
static void lv_view(const LevelState *m, lv_i32 *x, lv_i32 *y, lv_i32 *z) {
    const lv_i32 *s = m->state == LV_LOCKED ? m->lock : m->smooth;
    *x = s[0] - m->ox; *y = s[1] - m->oy; *z = s[2];
}
/* feed one 100 ms block mean; returns LV_EV_* flags */
static lv_u32 lv_block(LevelState *m, lv_i32 bx, lv_i32 by, lv_i32 bz, lv_u32 dt) {
    lv_i32 b[3]; int k;
    b[0] = lv_clamp(bx); b[1] = lv_clamp(by); b[2] = lv_clamp(bz);
    if (!m->have) { for (k = 0; k < 3; k++) m->smooth[k] = b[k]; m->have = 1; m->dev = 0; }
    else {
        lv_i32 d = 0; for (k = 0; k < 3; k++) { lv_i32 e = lv_abs(b[k] - m->smooth[k]); if (e > d) d = e; }
        m->dev = d;
        for (k = 0; k < 3; k++) m->smooth[k] += (b[k] - m->smooth[k]) / 4;
    }
    if (m->state != LV_HOLD && m->state != LV_CALA && m->state != LV_CALB) return 0;
    if (m->still == 0) { lv_restart_window(m, b, dt); return 0; }
    { lv_i32 far = 0; for (k = 0; k < 3; k++) { lv_i32 e = lv_abs(b[k] - m->sum[k] / (lv_i32)m->cnt); if (e > far) far = e; }
      if (m->state == LV_CALB && far > LV_MOVED_THR) m->moved = 1;
      if (far > m->thr) { lv_restart_window(m, b, dt); return 0; } }
    for (k = 0; k < 3; k++) m->sum[k] += b[k];
    m->cnt++; m->still += dt;
    if (m->still < m->need) return 0;
    if (m->state == LV_CALB && !m->moved) { m->still = 0; m->cnt = 0; return 0; }   /* not turned yet: keep waiting */
    for (k = 0; k < 3; k++) m->lock[k] = m->sum[k] / (lv_i32)m->cnt;
    m->still = 0; m->cnt = 0;
    if (m->state == LV_HOLD) { m->state = LV_LOCKED; return LV_EV_LOCKED; }
    if (m->state == LV_CALA) { for (k = 0; k < 3; k++) m->cal_a[k] = m->lock[k]; m->state = LV_CALB; m->moved = 0; return LV_EV_CAL_A; }
    /* CALB: the same side must face up */
    if ((m->lock[2] < 0) != (m->cal_a[2] < 0)) { m->state = LV_LIVE; return LV_EV_CAL_FAIL; }
    m->ox = (m->cal_a[0] + m->lock[0]) / 2; m->oy = (m->cal_a[1] + m->lock[1]) / 2; m->cal_ok = 1;
    m->state = LV_LIVE; return LV_EV_CAL_DONE;
}
#endif
