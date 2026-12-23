/* battlog.h: the Battery app's log of the band's battery percent since the last charge (docs/battery-app.md).
   The resident worker (watch/battery_app.c br_thread) adds one sample every BL_PERIOD_MIN minutes; the app draws the samples.

   - A sample is a percent (0..100) and the minutes since the previous sample (dt, capped at 255). BL_GAP on the percent marks a
     sample taken after a band restart (or a log loaded from the file): the time between it and the previous one is unknown.
   - Charge detection, from the percent only (no charger-state getter is known): a rise of BL_RISE or more over the previous sample
     starts a charge; it goes on while the percent keeps rising; the first sample that does not rise ends it, and the log restarts at
     the highest sample (the charge's end), followed by the new sample. A restart gap with a rise of BL_RISE starts a charge too
     (the band was charged while off), so the charge's end time is then only a lower bound (approx).
   - Full log (BL_MAX samples): the oldest sample is dropped and the log is marked `cut` (time since the charge is a lower bound).
   - File: BL_HDR_BYTES header, then pct[n], then dt[n]; at most BL_FILE_MAX bytes, rewritten whole after each sample.

   Header-only, C99, no libc, no allocation, no firmware calls; everything is inlined into the copied worker (flatten), so no
   memcpy-style loops are left to the compiler to replace and no 64-bit arithmetic is used. Host-tested in watch/tests/battlog_test.c. */
#ifndef FIT3_BATTLOG_H
#define FIT3_BATTLOG_H
#include <stdint.h>

#define BL_MAX 640u                    /* samples: 640 x 30 min = 13.3 days */
#define BL_PERIOD_MIN 30u              /* the worker's sampling period */
#define BL_RISE 2u                     /* percent rise that starts a charge (a 1-point rise can be gauge noise) */
#define BL_GAP 0x80u
#define BL_MAGIC 0x31544142u           /* "BAT1" */
#define BL_HDR_BYTES 16u
#define BL_FILE_MAX (BL_HDR_BYTES + 2u * BL_MAX)
enum { BL_F_CHARGING = 1, BL_F_SEEN = 2, BL_F_CUT = 4, BL_F_APPROX = 8 };
enum { BL_EV_NONE = 0, BL_EV_CHARGING = 1, BL_EV_CHARGED = 2 };

typedef struct {
    uint8_t pct[BL_MAX];               /* percent | BL_GAP */
    uint8_t dt[BL_MAX];                /* minutes since the previous sample (dt[0] unused) */
    uint32_t n;
    uint32_t flags;                    /* BL_F_*: charging now, a charge end seen, oldest dropped, the charge end time is a lower bound */
    uint32_t from, to;                 /* the last charge: percent before and at its end */
    uint32_t peak;                     /* while charging: the highest percent */
} BlLog;

static inline uint32_t bl_pct(const BlLog *l, uint32_t i) { return l->pct[i] & 0x7fu; }
static inline void bl_clear(BlLog *l) { l->n = 0; l->flags = 0; l->from = l->to = l->peak = 0; }
static inline void bl_push(BlLog *l, uint32_t pct, uint32_t dt, int gap) {
    uint32_t i;
    if (l->n >= BL_MAX) {               /* drop the oldest */
        for (i = 1; i < BL_MAX; i++) { l->pct[i - 1] = l->pct[i]; l->dt[i - 1] = l->dt[i]; }
        l->n = BL_MAX - 1u; l->flags |= BL_F_CUT;
    }
    l->pct[l->n] = (uint8_t)(pct | (gap ? BL_GAP : 0u)); l->dt[l->n] = (uint8_t)(dt > 255u ? 255u : dt); l->n++;
}
/* Add one sample: `pct` the percent read now, `dt` the minutes since the previous sample, `gap` 1 when the time since the previous
   sample is unknown (first sample after a restart). Returns BL_EV_*. */
static inline int bl_add(BlLog *l, uint32_t pct, uint32_t dt, int gap) {
    uint32_t prev;
    if (pct > 100u) pct = 100u;
    if (!l->n) { bl_push(l, pct, 0, gap); return BL_EV_NONE; }
    prev = bl_pct(l, l->n - 1u);
    if (l->flags & BL_F_CHARGING) {
        if (pct > prev) { if (pct > l->peak) l->peak = pct; bl_push(l, pct, dt, gap); return BL_EV_NONE; }
        /* the charge ended at the last sample: restart the log there (its gap flag kept: a charge seen across a restart) */
        {
            uint32_t g = l->pct[l->n - 1u] & BL_GAP;
            l->pct[0] = (uint8_t)(prev | g); l->dt[0] = 0; l->n = 1;
            l->to = prev; l->flags = (l->flags & BL_F_APPROX) | BL_F_SEEN; l->peak = 0;
        }
        bl_push(l, pct, dt, gap);
        return BL_EV_CHARGED;
    }
    if (pct >= prev + BL_RISE) {
        l->flags = (l->flags & ~(uint32_t)BL_F_APPROX) | BL_F_CHARGING | (gap ? BL_F_APPROX : 0u);
        l->from = prev; l->peak = pct;
        bl_push(l, pct, dt, gap);
        return BL_EV_CHARGING;
    }
    bl_push(l, pct, dt, gap);
    return BL_EV_NONE;
}
/* Minutes covered by the log (first to last sample); *approx = 1 when that is a lower bound (a gap after the first sample, or the oldest dropped). */
static inline uint32_t bl_span_min(const BlLog *l, int *approx) {
    uint32_t i, m = 0; int a = (l->flags & BL_F_CUT) != 0;
    for (i = 1; i < l->n; i++) { m += l->dt[i]; if (l->pct[i] & BL_GAP) a = 1; }
    if (approx) *approx = a;
    return m;
}
/* Drain over the log in tenths of a percent per day; 0 when not measurable yet (charging, under 2 h, or under 2 points used). */
static inline uint32_t bl_rate_tenths_day(const BlLog *l) {
    uint32_t m, p0, p1;
    if (l->n < 2u || (l->flags & BL_F_CHARGING)) return 0;
    m = bl_span_min(l, 0); p0 = bl_pct(l, 0); p1 = bl_pct(l, l->n - 1u);
    if (m < 120u || p1 + 2u > p0) return 0;
    return ((p0 - p1) * 14400u + m / 2u) / m;
}
/* Hours left at that rate (rounded down), or 0xffffffff when unknown. */
static inline uint32_t bl_hours_left(const BlLog *l) {
    uint32_t r = bl_rate_tenths_day(l);
    return r ? bl_pct(l, l->n - 1u) * 240u / r : 0xffffffffu;
}
/* The graph: `cols` columns over the log's time span, out[c] = the percent of the last sample in column c, the previous column's
   where a column has none, 0xff before the first sample. */
static inline void bl_columns(const BlLog *l, uint32_t cols, uint8_t *out) {
    uint32_t i, c, t = 0, span = bl_span_min(l, 0);
    uint8_t last = 0xffu;
    for (c = 0; c < cols; c++) out[c] = 0xffu;
    if (!l->n || !cols) return;
    for (i = 0; i < l->n; i++) {
        if (i) t += l->dt[i];
        c = span ? t * (cols - 1u) / span : 0u;
        out[c] = (uint8_t)bl_pct(l, i);
    }
    for (c = 0; c < cols; c++) { if (out[c] != 0xffu) last = out[c]; else out[c] = last; }
    if (!span) for (c = 0; c < cols; c++) out[c] = (uint8_t)bl_pct(l, l->n - 1u);
}

/* ---- the file ---- */
static inline uint32_t bl_sum(const BlLog *l) {
    uint32_t i, s = l->n * 2654435761u ^ l->flags ^ (l->from << 8) ^ (l->to << 16) ^ (l->peak << 24);
    for (i = 0; i < l->n; i++) s = (s << 5 | s >> 27) ^ (l->pct[i] | (uint32_t)l->dt[i] << 8);
    return s;
}
static inline void bl_put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static inline uint32_t bl_get32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
/* The header for the file; the body is pct[0..n) then dt[0..n). */
static inline void bl_header(const BlLog *l, uint8_t *h) {
    bl_put32(h, BL_MAGIC);
    h[4] = (uint8_t)l->n; h[5] = (uint8_t)(l->n >> 8); h[6] = (uint8_t)l->flags; h[7] = (uint8_t)l->from;
    h[8] = (uint8_t)l->to; h[9] = (uint8_t)l->peak; h[10] = 0; h[11] = 0;
    bl_put32(h + 12, bl_sum(l));
}
/* Parse a whole file (`b`, `len` bytes) into `l`. Returns 1, or 0 (and an empty log) when it is not a valid log. */
static inline int bl_parse(BlLog *l, const uint8_t *b, uint32_t len) {
    uint32_t n, i;
    bl_clear(l);
    if (len < BL_HDR_BYTES || bl_get32(b) != BL_MAGIC) return 0;
    n = b[4] | (uint32_t)b[5] << 8;
    if (n > BL_MAX || len != BL_HDR_BYTES + 2u * n || b[7] > 100u || b[8] > 100u || b[9] > 100u) return 0;
    for (i = 0; i < n; i++) { l->pct[i] = b[BL_HDR_BYTES + i]; l->dt[i] = b[BL_HDR_BYTES + n + i]; if ((l->pct[i] & 0x7fu) > 100u) { bl_clear(l); return 0; } }
    l->n = n; l->flags = b[6] & 15u; l->from = b[7]; l->to = b[8]; l->peak = b[9];
    if (bl_sum(l) != bl_get32(b + 12)) { bl_clear(l); return 0; }
    return 1;
}
#endif
