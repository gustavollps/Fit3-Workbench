/* Offline route estimate; no files or persistent writes. Distances use 1/16 m.
   MCF1 speed is tenths of km/h. A whole route is capped at 1,000 km so all
   arithmetic fits 32 bits on the band without libgcc. */
#ifndef FIT3_MAPOFFLINE_H
#define FIT3_MAPOFFLINE_H
#include "mapfile.h"
#define MO_FN static __attribute__((unused))
#define MO_DEFAULT_SPEED 45u
#define MO_MAX_SPEED 1200u
#define MO_MAX_LENGTH 1000000u

/* The speed editor uses tenths of km/h, the pace editor seconds per km.
   Rounding is done in the destination units, not through an intermediate
   rounded speed or pace, so changing view picks the closest displayed value. */
#define MO_EDIT_MIN_SPEED 30u
#define MO_EDIT_MAX_SPEED MO_MAX_SPEED
#define MO_EDIT_MIN_PACE 30u
#define MO_EDIT_MAX_PACE 1200u
MO_FN md_u32 mo_edit_speed(md_u32 speed) {
    if (speed < MO_EDIT_MIN_SPEED) speed = MO_EDIT_MIN_SPEED;
    if (speed > MO_EDIT_MAX_SPEED) speed = MO_EDIT_MAX_SPEED;
    return ((speed + 2u) / 5u) * 5u;
}
MO_FN md_u32 mo_step_speed(md_u32 speed, int faster, int repeating) {
    md_u32 step;
    speed = mo_edit_speed(speed);
    step = repeating && (speed > 400u || (faster && speed == 400u)) ? 40u : 5u;
    if (faster) {
        if (speed >= MO_EDIT_MAX_SPEED - step) return MO_EDIT_MAX_SPEED;
        if (speed < 400u && speed + step > 400u) return 400u;
        return speed + step;
    }
    if (speed <= MO_EDIT_MIN_SPEED + step) return MO_EDIT_MIN_SPEED;
    if (speed > 400u && speed - step < 400u) return 400u;
    return speed - step;
}
MO_FN md_u32 mo_edit_pace(md_u32 speed) {
    md_u32 pace;
    if (speed < MO_EDIT_MIN_SPEED) speed = MO_EDIT_MIN_SPEED;
    if (speed > MO_EDIT_MAX_SPEED) speed = MO_EDIT_MAX_SPEED;
    pace = ((7200u + speed / 2u) / speed) * 5u;
    if (pace < MO_EDIT_MIN_PACE) return MO_EDIT_MIN_PACE;
    if (pace > MO_EDIT_MAX_PACE) return MO_EDIT_MAX_PACE;
    return pace;
}
MO_FN md_u32 mo_pace_speed(md_u32 pace) {
    if (pace < MO_EDIT_MIN_PACE) pace = MO_EDIT_MIN_PACE;
    if (pace > MO_EDIT_MAX_PACE) pace = MO_EDIT_MAX_PACE;
    return (36000u + pace / 2u) / pace;
}
MO_FN md_u32 mo_step_pace(md_u32 pace, int faster) {
    if (pace < MO_EDIT_MIN_PACE) pace = MO_EDIT_MIN_PACE;
    if (pace > MO_EDIT_MAX_PACE) pace = MO_EDIT_MAX_PACE;
    pace = ((pace + 2u) / 5u) * 5u;
    if (faster) return pace <= MO_EDIT_MIN_PACE + 5u ? MO_EDIT_MIN_PACE : pace - 5u;
    return pace >= MO_EDIT_MAX_PACE - 5u ? MO_EDIT_MAX_PACE : pace + 5u;
}

typedef struct { md_u32 distance16, rem, playing; } MoTrack;
MO_FN md_u32 mo_total(const MfMap *m) { return m->length_m && m->length_m <= MO_MAX_LENGTH ? m->length_m * 16u : 0u; }
/* GPS progress is an integer percent. Unknown progress clears the previous seed. */
typedef struct { md_u32 valid, percent; } MoSeed;
MO_FN void mo_seed_record(MoSeed *seed, md_u32 valid, md_u32 percent) {
    seed->valid = valid && percent <= 100u;
    seed->percent = seed->valid ? percent : 0u;
}
MO_FN void mo_start(MoTrack *track, const MoSeed *seed, md_u32 total) {
    /* Division first keeps all intermediates bounded even at MO_MAX_LENGTH. */
    md_u32 pct = seed->valid && seed->percent <= 100u ? seed->percent : 0u;
    track->distance16 = (total / 100u) * pct + ((total % 100u) * pct) / 100u;
    track->rem = 0; track->playing = 0;
}
/* At 120 km/h, a 200000 ms block times speed times 16, plus a remainder
   below 36000, fits in an unsigned 32-bit word. */
MO_FN void mo_advance(MoTrack *t, md_u32 dt, md_u32 speed, md_u32 total) {
    if (!t->playing || !total || !speed || speed > MO_MAX_SPEED) return;
    if (t->distance16 >= total) { t->distance16 = total; t->playing = 0; t->rem = 0; return; }
    while (dt) {
        md_u32 step = dt > 200000u ? 200000u : dt;
        md_u32 numerator = step * speed * 16u + t->rem, add = numerator / 36000u;
        t->rem = numerator % 36000u; dt -= step;
        if (add >= total - t->distance16) { t->distance16 = total; t->playing = 0; t->rem = 0; break; }
        t->distance16 += add;
    }
}
MO_FN void mo_adjust(MoTrack *t, md_u32 total, int forward) {
    md_u32 step = (total + 100u) / 200u;
    if (!step) step = 1;
    if (forward) t->distance16 = step >= total - t->distance16 ? total : t->distance16 + step;
    else t->distance16 = step >= t->distance16 ? 0 : t->distance16 - step;
    if (t->distance16 == total) t->playing = 0;
    t->rem = 0;
}
/* A sample taken after a pause, lost sensor, or counter reset seeds a new
   baseline. The caller must rebase immediately on pause/resume or mode change. */
#define MO_MAX_STEP_DELTA 100000u
typedef struct { md_u32 valid, last, rem; } MoSteps;
MO_FN void mo_steps_rebase(MoSteps *s) { s->valid = 0; }
MO_FN void mo_steps_sample(MoTrack *t, MoSteps *s, int available, md_u32 count, md_u32 stride_cm, md_u32 total) {
    md_u32 delta, numerator, add;
    if (!t->playing || !total || stride_cm < 20u || stride_cm > 200u) { mo_steps_rebase(s); return; }
    if (!available) return; /* retain last good baseline until the source recovers */
    if (!s->valid || count < s->last) { s->last = count; s->valid = 1; return; }
    delta = count - s->last; s->last = count;
    if (delta > MO_MAX_STEP_DELTA) return;
    numerator = delta * stride_cm * 16u + s->rem;
    add = numerator / 100u; s->rem = numerator % 100u;
    if (t->distance16 >= total || add >= total - t->distance16) {
        t->distance16 = total; t->playing = 0; s->rem = 0; mo_steps_rebase(s); return;
    }
    t->distance16 += add;
}
/* Fraction in Q16, via binary long division to avoid 64-bit division. */
MO_FN md_u32 mo_fraction(md_u32 part, md_u32 total) {
    md_u32 q = 0, i; if (!total) return 0; if (part >= total) return 65536u;
    for (i = 0; i < 16u; i++) { part *= 2u; q *= 2u; if (part >= total) { part -= total; q++; } }
    return q;
}
MO_FN md_u32 mo_scale(md_u32 n, md_u32 q) { return (n >> 16) * q + (((n & 65535u) * q) >> 16); }
/* The estimate (distance16 of total, 1/16 m) against the GPS (done_m of a route len_m, which may be a different route): the gap in seconds at the
   configured pace (tenths of km/h). *late = 1 when the estimate is ahead of the GPS, so the walker is behind the plan. Compared as route fractions. */
MO_FN md_u32 mo_delta_s(md_u32 distance16, md_u32 total, md_u32 done_m, md_u32 len_m, md_u32 speed, int *late) {
    md_u32 est_m, d, secs;
    *late = 0;
    if (!total || !len_m || !speed) return 0;
    est_m = mo_scale(len_m, mo_fraction(distance16, total));
    *late = est_m > done_m; d = *late ? est_m - done_m : done_m - est_m;
    secs = d * 36u / speed;                               /* metres per second = tenths of km/h / 36 */
    return secs > 5999u ? 5999u : secs;
}
/* floor(n * part / total) without a 64-bit divide. Route lengths are bounded
   by MO_MAX_LENGTH * 16, so twice a remainder plus part fits in 32 bits. */
MO_FN md_u32 mo_route_scale(md_u32 n, md_u32 part, md_u32 total) {
    md_u32 q = 0, r = 0, i;
    if (!total) return 0;
    if (part >= total) return n;
    for (i = 0; i < 32u; i++) {
        r = r * 2u + ((n & 0x80000000u) ? part : 0u); n <<= 1; q <<= 1;
        if (r >= total) { r -= total; q++; }
        if (r >= total) { r -= total; q++; }
    }
    return q;
}
MO_FN md_u32 mo_seglen(int sc, const md_u8 *p) {
    int dx = (mf_pt(sc, p + 4) - mf_pt(sc, p)) * 16, dy = (mf_pt(sc, p + 6) - mf_pt(sc, p + 2)) * 16;
    return mf_isqrt((md_u32)(dx * dx + dy * dy));
}
MO_FN int mo_position(const MfMap *m, md_u32 distance16, int *x, int *y) {
    md_u32 i, total = 0, target, q; const md_u8 *p;
    if (m->nroute < 2u || !mo_total(m)) return 0;
    for (i = 0; i + 1u < m->nroute; i++) total += mo_seglen(m->scale, m->buf + m->route_off + i * 4u);
    target = mo_route_scale(total, distance16, mo_total(m));
    for (i = 0; i + 1u < m->nroute; i++) {
        md_u32 len; int ax, ay, dx, dy; p = m->buf + m->route_off + i * 4u; len = mo_seglen(m->scale, p);
        if (target > len && i + 2u < m->nroute) { target -= len; continue; }
        ax = mf_pt(m->scale, p) * 16; ay = mf_pt(m->scale, p + 2) * 16;
        dx = mf_pt(m->scale, p + 4) * 16 - ax; dy = mf_pt(m->scale, p + 6) * 16 - ay;
        q = mo_fraction(target, len);
        *x = ax + (dx < 0 ? -(int)mo_scale((md_u32)-dx, q) : (int)mo_scale((md_u32)dx, q));
        *y = ay + (dy < 0 ? -(int)mo_scale((md_u32)-dy, q) : (int)mo_scale((md_u32)dy, q)); return 1;
    }
    return 0;
}
#endif
