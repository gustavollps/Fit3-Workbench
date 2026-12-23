#ifndef FIT3_GESTURE_H
#define FIT3_GESTURE_H
/* gesture.h: arm-gesture rules (docs/gestures.md). Integer only, no libc, no globals, no firmware calls: the same code runs in the sensor-hub callback on
   the band, in the host test and in watch/gesture_report.py. Time is counted in samples, so the caller states the sample rate.

   gs_punches is the rule an app uses, on the accelerometer alone. It knows two gestures, a double punch forward (hits along the forearm, towards -x) and one towards the
   screen side (-z). Both are: the arm at rest, two hits in the same direction with a swing back between them, the arm at rest again. Anything else is ignored.
   Limits: from recordings (docs/gestures.md "Rules and limits").

   gs_feed is the general meter of the Gesture probe: movement on all axes without gravity (a slow average), in strokes that oppose the previous one.
   Units: acceleration in 0.01 m/s^2 (1 g is about 981). */
typedef unsigned int gs_u32;
typedef int gs_i32;
#define GS_STILL 2500          /* 25 m/s^2 without gravity: less than this on every axis counts as rest */
#define GS_STILL_MS 700u       /* rest needed before the gesture */
#define GS_END_MS 350u         /* rest that ends it */
#define GS_FORWARD_MIN 5000    /* 50 m/s^2; a hit must also be the strongest axis. Needs 50 Hz: an impact is short */
#define GS_SIDE_MIN 4000
#define GS_BACK 2500           /* the swing back between the hits */
#define GS_APART_MS 150u       /* samples of one hit are not counted twice */
#define GS_GAP_MIN_MS 240u     /* between the hits */
#define GS_GAP_MAX_MS 500u
#define GS_LEAD_MS 300u        /* from the first movement to the first hit */
#define GS_LONG_MS 1200u       /* whole gesture, with the rest that ends it */
#define GS_HI_DEFAULT 1200     /* gs_feed: 12 m/s^2, about 1.2 g on top of gravity */
#define GS_GAP_MS 450u
#define GS_GRAV_MS 600         /* time constant of the gravity average */
#define GS_CLAMP 32767

/* IEEE-754 single bits -> value * mul (mul 1..255), saturating at GS_CLAMP; NaN and infinity saturate too */
static inline gs_i32 gs_scale(gs_u32 bits, gs_u32 mul) {
    gs_i32 ex = (gs_i32)((bits >> 23) & 0xffu) - 127, v;
    if (ex < -8) return 0;
    if (ex > 14) v = GS_CLAMP;
    else { gs_u32 sh = (gs_u32)(23 - ex); v = (gs_i32)((((bits & 0x7fffffu) | 0x800000u) * mul + (1u << (sh - 1u))) >> sh); if (v > GS_CLAMP) v = GS_CLAMP; }
    return (bits >> 31) ? -v : v;
}
#define gs_centi(bits) gs_scale(bits, 100u)          /* m/s^2 -> 0.01 m/s^2 */
static inline gs_u32 gs_isqrt(gs_u32 v) {
    gs_u32 r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
    return r;
}

typedef struct {
    gs_i32 g16[3];             /* gravity estimate, 1/16 of a unit */
    gs_i32 ref[3];             /* strongest movement of the current stroke, /8 */
    gs_u32 ref2, dt, quiet, strokes, started;
    gs_i32 hi;
    gs_u32 mag, burst_peak, last_peak;   /* |d| now; the strongest of the running and of the last finished burst */
} GsDetector;

static inline void gs_init(GsDetector *d, gs_u32 hz, gs_i32 hi) {
    gs_u32 i;
    for (i = 0; i < 3; i++) { d->g16[i] = 0; d->ref[i] = 0; }
    d->ref2 = 0; d->quiet = 0; d->strokes = 0; d->started = 0; d->mag = 0; d->burst_peak = 0; d->last_peak = 0;
    d->hi = hi; d->dt = hz ? 1000u / hz : 10u;
    if (d->dt < 1u) d->dt = 1u;
    if (d->dt > 200u) d->dt = 200u;
}
/* One sample. Returns 0, or the number of strokes of the burst that has just ended. */
static inline gs_u32 gs_feed(GsDetector *d, gs_i32 x, gs_i32 y, gs_i32 z) {
    gs_i32 a[3], m[3], i, dot = 0; gs_u32 m2 = 0, out = 0;
    a[0] = x; a[1] = y; a[2] = z;
    if (!d->started) { d->started = 1; for (i = 0; i < 3; i++) d->g16[i] = a[i] * 16; }
    for (i = 0; i < 3; i++) {
        gs_i32 e = a[i] * 16 - d->g16[i];
        m[i] = e / 128;                                             /* /16 to units, /8 so that three squares and the dot product fit 32 bits */
        d->g16[i] += e * (gs_i32)d->dt / (GS_GRAV_MS + (gs_i32)d->dt);   /* |e| <= 2^20, dt <= 200 */
        m2 += (gs_u32)(m[i] * m[i]); dot += m[i] * d->ref[i];
    }
    d->mag = gs_isqrt(m2) * 8u;
    d->quiet += d->dt;
    if (d->mag >= (gs_u32)d->hi) {
        if (!d->strokes || dot < 0) { d->strokes++; d->quiet = 0; d->ref2 = 0; }
        if (m2 > d->ref2) { d->ref2 = m2; for (i = 0; i < 3; i++) d->ref[i] = m[i]; }
        if (d->mag > d->burst_peak) d->burst_peak = d->mag;
    }
    if (d->strokes && d->quiet >= GS_GAP_MS) {
        out = d->strokes; d->last_peak = d->burst_peak;
        d->strokes = 0; d->burst_peak = 0; d->ref2 = 0;
        for (i = 0; i < 3; i++) d->ref[i] = 0;
    }
    return out;
}

/* The two double punches. All limits lean to missing a gesture rather than firing by mistake: a missed one is repeated. */
enum { GS_NONE, GS_FORWARD, GS_SIDE };
typedef struct { gs_i32 g16[3]; gs_u32 dt, started, busy, still, t, last, hits, kind, back, bad; } GsPunches;      /* g16: gravity, 1/16 of a unit; still, t, last: ms */
static inline void gs_punches_init(GsPunches *c, gs_u32 hz) {
    c->g16[0] = c->g16[1] = c->g16[2] = 0; c->started = c->busy = c->still = c->t = c->last = c->hits = c->kind = c->back = c->bad = 0;
    c->dt = hz ? 1000u / hz : 10u;
    if (c->dt < 1u) c->dt = 1u;
    if (c->dt > 200u) c->dt = 200u;
}
/* One accelerometer sample, 0.01 m/s^2. Returns GS_FORWARD or GS_SIDE once per gesture, GS_END_MS after the arm has come to rest; GS_NONE otherwise. */
static inline gs_u32 gs_punches(GsPunches *c, gs_i32 x, gs_i32 y, gs_i32 z) {
    gs_i32 a[3], m[3], i, most = 0; gs_u32 kind;
    a[0] = x; a[1] = y; a[2] = z;
    for (i = 0; i < 3; i++) {
        gs_i32 e, v;
        if (!c->started) c->g16[i] = a[i] * 16;
        e = a[i] * 16 - c->g16[i]; m[i] = e / 16; v = m[i] < 0 ? -m[i] : m[i];
        c->g16[i] += e * (gs_i32)c->dt / (GS_GRAV_MS + (gs_i32)c->dt);
        if (v > most) most = v;
    }
    c->started = 1;
    if (!c->busy) {
        if (most < GS_STILL) { if (c->still < GS_STILL_MS) c->still += c->dt; return GS_NONE; }
        kind = c->still < GS_STILL_MS;                 /* it did not start from rest: wait for the end of this movement */
        c->busy = 1; c->bad = kind; c->t = c->last = c->hits = c->kind = c->back = 0;
    } else c->t += c->dt;
    c->still = most < GS_STILL ? c->still + c->dt : 0;
    kind = -m[0] == most && most >= GS_FORWARD_MIN ? GS_FORWARD : -m[2] == most && most >= GS_SIDE_MIN ? GS_SIDE : GS_NONE;
    if (kind && (!c->hits || c->t - c->last >= GS_APART_MS)) {
        if (!c->hits) { c->kind = kind; if (c->t > GS_LEAD_MS) c->bad = 1; }
        else if (kind != c->kind || c->hits > 1 || !c->back || c->t - c->last < GS_GAP_MIN_MS || c->t - c->last > GS_GAP_MAX_MS) c->bad = 1;
        c->hits++; c->last = c->t;
    }
    if (c->hits == 1 && m[c->kind == GS_FORWARD ? 0 : 2] >= GS_BACK) c->back = 1;
    if (c->t > GS_LONG_MS) c->bad = 1;
    if (c->still < GS_END_MS) return GS_NONE;
    c->busy = 0;
    return !c->bad && c->hits == 2 ? c->kind : GS_NONE;
}
#endif
