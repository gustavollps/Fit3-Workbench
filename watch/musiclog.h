#ifndef MUSICLOG_H
#define MUSICLOG_H
/* Music engine diagnostic log: two small RAM rings of events (one writer thread each) rendered as ONE text file, rewritten whole at a fixed path
   (docs/band-storage.md, footprint table). No append, no growth: the file is at most MLG_FILE_MAX bytes. Read it with `scripts/band-install read /user/appdata/music/log.txt`. */
#include <stdint.h>
#include <stddef.h>

#include "musicdir.h"
#define MLG_PATH MUSIC_DIR "/log.txt"
#define MLG_FILE_MAX 2048u
#define MLG_BT_N 32u                       /* events of the BT thread (power of two) */
#define MLG_EN_N 16u                       /* events of the engine thread (power of two) */
enum { LK_GAP = 1, LK_UND, LK_LOST, LK_STATE, LK_STALL, LK_CLOSE, LK_ESTEP, LK_PARK };   /* LK_PARK: the engine was parked a seconds with b heartbeats; x 0 = woken by a Music screen, 1 = the semaphore failed (timed sleeps from then on) */
typedef struct { uint32_t t; uint16_t pos, a, b, c, d; uint8_t kind, x; } MlEv;   /* t: tick ms; pos: playback second; a, b, c, x by kind */
typedef struct { MlEv e[MLG_BT_N]; volatile uint32_t n; } MlBtRing;
typedef struct { MlEv e[MLG_EN_N]; volatile uint32_t n; } MlEnRing;

static inline uint16_t mlg_u16(uint32_t v) { return v > 0xffffu ? 0xffffu : (uint16_t)v; }
#define MLG_ADD(ring, cap, T, K, X, POS, A, B, C) do { MlEv *e_ = &(ring)->e[(ring)->n & ((cap) - 1u)]; \
    e_->t = (T); e_->kind = (uint8_t)(K); e_->x = (uint8_t)(X); e_->pos = mlg_u16(POS); e_->a = mlg_u16(A); e_->b = mlg_u16(B); e_->c = mlg_u16(C); e_->d = 0; (ring)->n++; } while (0)

typedef struct { uint32_t up_s, gap_max, und, steps, h100, h250, h1000, units, pacer, wr_ms, wr_max, over_max, over_last, ntracks; } MlSummary;

static inline char *mlg_s(char *o, const char *end, const char *s) { while (*s && o < end) *o++ = *s++; return o; }
static inline char *mlg_n(char *o, const char *end, uint32_t v) {
    char t[10]; unsigned k = 0;
    do { t[k++] = (char)('0' + v % 10u); v /= 10u; } while (v && k < sizeof t);
    while (k && o < end) *o++ = t[--k];
    return o;
}
static inline char *mlg_ev(char *o, const char *end, const MlEv *e, uint32_t t0) {
    uint32_t t = (e->t - t0) / 1000u;
    o = mlg_n(o, end, t); o = mlg_s(o, end, "s p"); o = mlg_n(o, end, e->pos); o = mlg_s(o, end, " ");
    switch (e->kind) {
    case LK_GAP:   o = mlg_s(o, end, "GAP "); o = mlg_n(o, end, e->a); o = mlg_s(o, end, "ms pend "); o = mlg_n(o, end, e->b); o = mlg_s(o, end, " fill "); o = mlg_n(o, end, e->c); o = mlg_s(o, end, " pac "); o = mlg_n(o, end, e->x); break;
    case LK_ESTEP: o = mlg_s(o, end, "ESTEP "); o = mlg_n(o, end, e->a); o = mlg_s(o, end, "ms fill "); o = mlg_n(o, end, e->c); break;
    case LK_CLOSE: o = mlg_s(o, end, "CLOSE ch "); o = mlg_n(o, end, e->x); o = mlg_s(o, end, " reason "); o = mlg_n(o, end, e->a); o = mlg_s(o, end, " pend "); o = mlg_n(o, end, e->b); o = mlg_s(o, end, " av "); o = mlg_n(o, end, e->c); break;
    case LK_UND:   o = mlg_s(o, end, "UND fill "); o = mlg_n(o, end, e->c); o = mlg_s(o, end, " n "); o = mlg_n(o, end, e->a); break;
    case LK_LOST:  o = mlg_s(o, end, "LOST stall "); o = mlg_n(o, end, e->a); o = mlg_s(o, end, "ms pend "); o = mlg_n(o, end, e->b); break;
    case LK_STATE: o = mlg_s(o, end, "ST pl "); o = mlg_n(o, end, e->x); o = mlg_s(o, end, " av "); o = mlg_n(o, end, e->a); o = mlg_s(o, end, " e "); o = mlg_n(o, end, e->b); o = mlg_s(o, end, " rc "); o = mlg_n(o, end, e->c); break;
    case LK_PARK:  o = mlg_s(o, end, "PARK "); o = mlg_n(o, end, e->a); o = mlg_s(o, end, "s beats "); o = mlg_n(o, end, e->b); o = mlg_s(o, end, e->x ? " semfail" : " woke"); break;
    case LK_STALL: o = mlg_s(o, end, "STALL1s pend "); o = mlg_n(o, end, e->b); o = mlg_s(o, end, " fill "); o = mlg_n(o, end, e->c); break;   /* no TX_DONE for 1 s with the window full */
    default:       o = mlg_s(o, end, "?"); break;
    }
    return mlg_s(o, end, "\n");
}
static inline void mlg_ring(char **po, const char *end, const MlEv *e, uint32_t cap, uint32_t n, uint32_t t0) {
    uint32_t first = n > cap ? n - cap : 0u, i;
    for (i = first; i < n; i++) *po = mlg_ev(*po, end, &e[i & (cap - 1u)], t0);
}
/* Renders the whole file (summary, BT events, engine events); returns its length, never more than cap (and at most MLG_FILE_MAX). */
static inline size_t mlg_render(char *buf, size_t cap, const MlSummary *m, const MlBtRing *bt, const MlEnRing *en, uint32_t t0) {
    char *o = buf; const char *end; if (cap > MLG_FILE_MAX) cap = MLG_FILE_MAX; end = buf + cap;
    o = mlg_s(o, end, "musiclog 1 up "); o = mlg_n(o, end, m->up_s); o = mlg_s(o, end, "s");
    o = mlg_s(o, end, "\ngapmax "); o = mlg_n(o, end, m->gap_max); o = mlg_s(o, end, " und "); o = mlg_n(o, end, m->und);
    o = mlg_s(o, end, "\ngaps>100 "); o = mlg_n(o, end, m->h100);
    o = mlg_s(o, end, "\nunits "); o = mlg_n(o, end, m->units); o = mlg_s(o, end, " over "); o = mlg_n(o, end, m->over_max);
    o = mlg_s(o, end, "\nBT\n");
    mlg_ring(&o, end, bt->e, MLG_BT_N, bt->n, t0);
    o = mlg_s(o, end, "EN\n");
    mlg_ring(&o, end, en->e, MLG_EN_N, en->n, t0);
    return (size_t)(o - buf);
}
#endif
