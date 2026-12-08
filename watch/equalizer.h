/* Ten-band live graphic EQ for 48 kHz interleaved stereo PCM.
 * Nine first-order crossovers divide the signal into overlapping, smooth bands;
 * adjacent controls therefore affect intermediate frequencies rather than bins.
 * No allocation, floating point, division, or external library is needed.
 */
#ifndef FIT3_EQUALIZER_H
#define FIT3_EQUALIZER_H
#include <stdint.h>

enum { EQ_BANDS = 10, EQ_MIN_DB = -6, EQ_MAX_DB = 6 };
typedef struct EqState {
    int8_t db[EQ_BANDS];
    uint8_t on;                              /* 0: curve ignored, gains glide back to unity */
    int32_t gain[EQ_BANDS], target[EQ_BANDS]; /* Q15, 32768 is unity */
    int32_t low[2][EQ_BANDS - 1];            /* independent low passes, Q8 */
} EqState;

static inline void eq_init(EqState *e) {
    unsigned i, c;
    e->on = 1;
    for (i = 0; i < EQ_BANDS; ++i) { e->db[i] = 0; e->gain[i] = e->target[i] = 32768; }
    for (c = 0; c < 2; ++c) for (i = 0; i < EQ_BANDS - 1; ++i) e->low[c][i] = 0;
}
/* Reserve headroom equal to the largest boost. All frequencies are scaled by
 * the same amount, preserving the selected relative curve. The output is also
 * saturated as a final guard against overshoot in crossover transients. */
static inline void eq_retarget(EqState *e) {
    static const int32_t level[13] = {8231,9235,10362,11627,13045,14637,16423,18427,20675,23198,26029,29205,32768};
    unsigned i; int maximum = 0;
    for (i = 0; i < EQ_BANDS; ++i) if (e->db[i] > maximum) maximum = e->db[i];
    for (i = 0; i < EQ_BANDS; ++i) e->target[i] = e->on ? level[12 + e->db[i] - maximum] : 32768;
}
static inline void eq_set(EqState *e, unsigned band, int db) {
    if (band >= EQ_BANDS) return;
    if (db < EQ_MIN_DB) db = EQ_MIN_DB;
    if (db > EQ_MAX_DB) db = EQ_MAX_DB;
    e->db[band] = (int8_t)db;
    eq_retarget(e);
}
/* Off keeps the chosen curve but glides every gain back to unity (no click); on glides back to the curve. */
static inline void eq_enable(EqState *e, int on) { e->on = on ? 1 : 0; eq_retarget(e); }
/* Process in place. Gain changes converge gradually to prevent clicks. The
 * filter history stays warm even when flat, which makes the flat path exactly
 * bit transparent without a transient when a control is moved. */
static inline void eq_process(EqState *e, int16_t *pcm, unsigned frames) {
    static const int32_t alpha[EQ_BANDS - 1] = {190,377,750,1484,2896,5537,10138,17142,25316}; /* crossovers 44, 88, 177, 354, 707, 1414, 2828, 5657, 11314 Hz (midpoints of the octave centres 31 Hz .. 16 kHz); Q15 */
    unsigned n, c, i;
    for (n = 0; n < frames; ++n) {
        int flat = 1;
        for (i = 0; i < EQ_BANDS; ++i) {
            int32_t d = e->target[i] - e->gain[i];
            if (d) { int32_t step = d / 512; if (!step) step = d > 0 ? 1 : -1; e->gain[i] += step; }
            if (e->gain[i] != 32768) flat = 0;
        }
        for (c = 0; c < 2; ++c) {
            int32_t x = pcm[n * 2u + c], prev = 0;
            int64_t sum = 0;
            for (i = 0; i < EQ_BANDS - 1; ++i) {
                int32_t *z = &e->low[c][i];
                *z += (int32_t)(((int64_t)((x * 256) - *z) * alpha[i]) >> 15);
                { int32_t l = *z >> 8; sum += (int64_t)(l - prev) * e->gain[i]; prev = l; }
            }
            sum += (int64_t)(x - prev) * e->gain[EQ_BANDS - 1];
            if (!flat) {
                int32_t out = (int32_t)(sum >> 15);
                if (out > 32767) out = 32767;
                if (out < -32768) out = -32768;
                pcm[n * 2u + c] = (int16_t)out;
            }
        }
    }
}
#endif
