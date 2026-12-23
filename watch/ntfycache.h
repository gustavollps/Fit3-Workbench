/* ntfy viewer picture cache: the band keeps the last NC_SLOTS pictures it received, so opening a notification again shows the file
   without asking the phone. A smaller sibling of wacache.h (no stacks). Freestanding, host-tested (watch/tests/ntfycache_test.c).

   /user/appdata/ntfy/c0.bin .. c4.bin: byte copies of the photo file the companion sent (photofile.h layout, CRC-checked on every load).
   /user/appdata/ntfy/cidx.bin, NC_BYTES: "NTC1", 4 zero bytes, then NC_SLOTS records of NC_REC little-endian u32:
     NC_LO/NC_HI the message time (ms), NC_TH the title hash, NC_XH the text hash: time and title select a picture (nc_find);
     NC_RANK the history position, higher is newer; 0 marks an empty slot.
   Written whole by the band: the target slot's record is cleared before its file is overwritten, and set again after the copy succeeded. */
#ifndef FIT3_NTFYCACHE_H
#define FIT3_NTFYCACHE_H
#include "ntfydir.h"
#define NC_SLOTS 5u
#define NC_REC 5u
#define NC_LO 0u
#define NC_HI 1u
#define NC_TH 2u
#define NC_XH 3u
#define NC_RANK 4u
#define NC_BYTES (8u + NC_SLOTS * NC_REC * 4u)
#define NC_INDEX_PATH NTFY_DIR "/cidx.bin"
typedef struct { unsigned e[NC_SLOTS][NC_REC]; } NcIndex;

static __attribute__((unused)) unsigned nc_u32(const unsigned char *b) { return (unsigned)b[0] | ((unsigned)b[1] << 8) | ((unsigned)b[2] << 16) | ((unsigned)b[3] << 24); }
/* Parse a whole index file; an invalid or absent one gives an empty cache (returns 0). */
static __attribute__((unused)) int nc_parse(NcIndex *x, const unsigned char *b, unsigned n) {
    unsigned i, j;
    for (i = 0; i < NC_SLOTS; i++) for (j = 0; j < NC_REC; j++) x->e[i][j] = 0;
    if (n != NC_BYTES || b[0] != 'N' || b[1] != 'T' || b[2] != 'C' || b[3] != '1') return 0;
    for (i = 0; i < NC_SLOTS; i++) for (j = 0; j < NC_REC; j++) x->e[i][j] = nc_u32(b + 8u + (i * NC_REC + j) * 4u);
    return 1;
}
static __attribute__((unused)) void nc_encode(const NcIndex *x, unsigned char *b) {
    unsigned i, j, k;
    b[0] = 'N'; b[1] = 'T'; b[2] = 'C'; b[3] = '1'; b[4] = b[5] = b[6] = b[7] = 0;
    for (i = 0; i < NC_SLOTS; i++) for (j = 0; j < NC_REC; j++) for (k = 0; k < 4; k++) b[8u + (i * NC_REC + j) * 4u + k] = (unsigned char)(x->e[i][j] >> (8u * k));
}
static __attribute__((unused)) int nc_used(const NcIndex *x, int s) { return s >= 0 && (unsigned)s < NC_SLOTS && x->e[s][NC_RANK] != 0u; }
static __attribute__((unused)) unsigned nc_count(const NcIndex *x) { unsigned i, n = 0; for (i = 0; i < NC_SLOTS; i++) n += x->e[i][NC_RANK] != 0u; return n; }
/* The slot holding the picture of (message time low, high, title hash), or -1. Time 0 is never cached. */
static __attribute__((unused)) int nc_find(const NcIndex *x, unsigned lo, unsigned hi, unsigned th) {
    unsigned i;
    if (!(lo | hi)) return -1;
    for (i = 0; i < NC_SLOTS; i++) if (x->e[i][NC_RANK] && x->e[i][NC_LO] == lo && x->e[i][NC_HI] == hi && x->e[i][NC_TH] == th) return (int)i;
    return -1;
}
/* The slot to write into: its own when cached already, else an empty one, else the oldest (lowest rank). */
static __attribute__((unused)) unsigned nc_target(const NcIndex *x, unsigned lo, unsigned hi, unsigned th) {
    int s = nc_find(x, lo, hi, th); unsigned i, best = 0;
    if (s >= 0) return (unsigned)s;
    for (i = 0; i < NC_SLOTS; i++) { if (!x->e[i][NC_RANK]) return i; if (x->e[i][NC_RANK] < x->e[best][NC_RANK]) best = i; }
    return best;
}
static __attribute__((unused)) unsigned nc_top(const NcIndex *x) { unsigned i, t = 0; for (i = 0; i < NC_SLOTS; i++) if (x->e[i][NC_RANK] > t) t = x->e[i][NC_RANK]; return t; }
/* Make slot the newest picture; returns 1 when ranks changed (the index must be written). */
static __attribute__((unused)) int nc_promote(NcIndex *x, unsigned slot) {
    if (slot >= NC_SLOTS || !x->e[slot][NC_RANK] || x->e[slot][NC_RANK] == nc_top(x)) return 0;
    x->e[slot][NC_RANK] = nc_top(x) + 1u;
    return 1;
}
/* Record that slot now holds the picture (call after the file was copied whole); it becomes the newest. */
static __attribute__((unused)) void nc_commit(NcIndex *x, unsigned slot, unsigned lo, unsigned hi, unsigned th, unsigned xh) {
    unsigned *e = x->e[slot];
    e[NC_LO] = lo; e[NC_HI] = hi; e[NC_TH] = th; e[NC_XH] = xh;
    e[NC_RANK] = 0; e[NC_RANK] = nc_top(x) + 1u;
}
/* Forget slot before its file is overwritten, so an interrupted copy never leaves a valid key on another picture's bytes. */
static __attribute__((unused)) void nc_clear(NcIndex *x, unsigned slot) {
    unsigned j;
    if (slot < NC_SLOTS) for (j = 0; j < NC_REC; j++) x->e[slot][j] = 0;
}
/* History order: by rank, newest first. nc_newest: the newest slot or -1; nc_older/nc_newer: the neighbour of slot cur (-1 at the end). */
static __attribute__((unused)) int nc_newest(const NcIndex *x) {
    unsigned i; int b = -1;
    for (i = 0; i < NC_SLOTS; i++) if (x->e[i][NC_RANK] && (b < 0 || x->e[i][NC_RANK] > x->e[b][NC_RANK])) b = (int)i;
    return b;
}
static __attribute__((unused)) int nc_older(const NcIndex *x, int cur) {
    unsigned i, r; int b = -1;
    if (!nc_used(x, cur)) return -1;
    r = x->e[cur][NC_RANK];
    for (i = 0; i < NC_SLOTS; i++) if (x->e[i][NC_RANK] && x->e[i][NC_RANK] < r && (b < 0 || x->e[i][NC_RANK] > x->e[b][NC_RANK])) b = (int)i;
    return b;
}
static __attribute__((unused)) int nc_newer(const NcIndex *x, int cur) {
    unsigned i, r; int b = -1;
    if (!nc_used(x, cur)) return -1;
    r = x->e[cur][NC_RANK];
    for (i = 0; i < NC_SLOTS; i++) if (x->e[i][NC_RANK] > r && (b < 0 || x->e[i][NC_RANK] < x->e[b][NC_RANK])) b = (int)i;
    return b;
}
/* NTFY_DIR "/c<slot>.bin" into out (at least 32 bytes); slot below 10. */
static __attribute__((unused)) void nc_path(char *out, unsigned slot) {
    const char *p = NTFY_DIR "/c"; char *o = out;
    while (*p) *o++ = *p++;
    *o++ = (char)('0' + slot % 10u);
    p = ".bin"; while (*p) *o++ = *p++;
    *o = 0;
}
#endif
