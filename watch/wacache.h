/* WhatsApp viewer picture cache (docs/notice-dump.md): the band keeps the last WC_SLOTS pictures it received, so
   opening a notification again, or stepping through the images of one band stack, shows the file without asking the phone.
   Freestanding, host-tested (watch/tests/wacache_test.c).

   WHATSAPP_DIR (watch/whatsappdir.h) "/wac0.bin" .. "/wac19.bin": byte copies of the photo file the companion sent (photofile.h layout, CRC-checked on every load).
   WHATSAPP_DIR "/wacidx.bin", WC_BYTES (488): "WAC4", 4 zero bytes, then WC_SLOTS records of WC_REC little-endian u32:
     WC_LO/WC_HI  the message time (ms), WC_TH the title hash, WC_XH the caption hash: time and title select a picture (wc_find);
     WC_GRP       the band stack's id (0: none): the pictures of one stacked band notification share it;
     WC_RANK      the history position, higher is newer; 0 marks an empty slot.
   Written whole by the band: with the target slot's record cleared before its file is overwritten, and again after the copy succeeded. */
#ifndef FIT3_WACACHE_H
#define FIT3_WACACHE_H
#include "whatsappdir.h"
#define WC_SLOTS 20u
#define WC_REC 6u
#define WC_LO 0u
#define WC_HI 1u
#define WC_TH 2u
#define WC_XH 3u
#define WC_GRP 4u
#define WC_RANK 5u
#define WC_BYTES (8u + WC_SLOTS * WC_REC * 4u)
#define WC_PATH_LEN (sizeof(WHATSAPP_DIR "/wac19.bin"))   /* the longest slot path and its NUL */
#define WC_INDEX_PATH WHATSAPP_DIR "/wacidx.bin"
typedef struct { unsigned e[WC_SLOTS][WC_REC]; } WcIndex;

static __attribute__((unused)) unsigned wc_u32(const unsigned char *b) { return (unsigned)b[0] | ((unsigned)b[1] << 8) | ((unsigned)b[2] << 16) | ((unsigned)b[3] << 24); }
/* Parse a whole index file; an invalid or absent one gives an empty cache (returns 0). */
static __attribute__((unused)) int wc_parse(WcIndex *x, const unsigned char *b, unsigned n) {
    unsigned i, j;
    for (i = 0; i < WC_SLOTS; i++) for (j = 0; j < WC_REC; j++) x->e[i][j] = 0;
    if (n != WC_BYTES || b[0] != 'W' || b[1] != 'A' || b[2] != 'C' || b[3] != '4') return 0;
    for (i = 0; i < WC_SLOTS; i++) for (j = 0; j < WC_REC; j++) x->e[i][j] = wc_u32(b + 8u + (i * WC_REC + j) * 4u);
    return 1;
}
static __attribute__((unused)) void wc_encode(const WcIndex *x, unsigned char *b) {
    unsigned i, j, k;
    b[0] = 'W'; b[1] = 'A'; b[2] = 'C'; b[3] = '4'; b[4] = b[5] = b[6] = b[7] = 0;
    for (i = 0; i < WC_SLOTS; i++) for (j = 0; j < WC_REC; j++) for (k = 0; k < 4; k++) b[8u + (i * WC_REC + j) * 4u + k] = (unsigned char)(x->e[i][j] >> (8u * k));
}
static __attribute__((unused)) int wc_used(const WcIndex *x, int s) { return s >= 0 && (unsigned)s < WC_SLOTS && x->e[s][WC_RANK] != 0u; }
static __attribute__((unused)) unsigned wc_count(const WcIndex *x) { unsigned i, n = 0; for (i = 0; i < WC_SLOTS; i++) n += x->e[i][WC_RANK] != 0u; return n; }
/* The slot holding the picture of (message time low, high, title hash), or -1. Time 0 is never cached. */
static __attribute__((unused)) int wc_find(const WcIndex *x, unsigned lo, unsigned hi, unsigned th) {
    unsigned i;
    if (!(lo | hi)) return -1;
    for (i = 0; i < WC_SLOTS; i++) if (x->e[i][WC_RANK] && x->e[i][WC_LO] == lo && x->e[i][WC_HI] == hi && x->e[i][WC_TH] == th) return (int)i;
    return -1;
}
/* The slot to write the picture into: its own when cached already (a damaged copy is replaced in place), else an empty one, else the oldest (lowest rank). */
static __attribute__((unused)) unsigned wc_target(const WcIndex *x, unsigned lo, unsigned hi, unsigned th) {
    int s = wc_find(x, lo, hi, th); unsigned i, best = 0;
    if (s >= 0) return (unsigned)s;
    for (i = 0; i < WC_SLOTS; i++) { if (!x->e[i][WC_RANK]) return i; if (x->e[i][WC_RANK] < x->e[best][WC_RANK]) best = i; }
    return best;
}
static __attribute__((unused)) unsigned wc_top(const WcIndex *x) { unsigned i, t = 0; for (i = 0; i < WC_SLOTS; i++) if (x->e[i][WC_RANK] > t) t = x->e[i][WC_RANK]; return t; }
static __attribute__((unused)) int wc_time_less(const WcIndex *x, unsigned a, unsigned b) { return x->e[a][WC_HI] < x->e[b][WC_HI] || (x->e[a][WC_HI] == x->e[b][WC_HI] && x->e[a][WC_LO] < x->e[b][WC_LO]); }
/* Move slot's stack to the top of the history: slot and every cached picture of the same stack (same WC_GRP, not 0)
   become the newest, in message-time order (the latest message newest). Returns 1 when ranks changed (the index must be written). */
static __attribute__((unused)) int wc_promote(WcIndex *x, unsigned slot) {
    unsigned m[WC_SLOTS], k = 0, i, j, top, g;
    if (slot >= WC_SLOTS || !x->e[slot][WC_RANK]) return 0;
    g = x->e[slot][WC_GRP];
    for (i = 0; i < WC_SLOTS; i++) if (x->e[i][WC_RANK] && (i == slot || (g && x->e[i][WC_GRP] == g))) {
        for (j = k; j > 0 && wc_time_less(x, i, m[j - 1u]); j--) m[j] = m[j - 1u];
        m[j] = i; k++;
    }
    top = wc_top(x);
    for (i = 0; i < k && x->e[m[i]][WC_RANK] == top - (k - 1u - i); i++) {}
    if (i == k) {                                   /* already the k newest, in order, unless another picture shares one of those ranks */
        unsigned above = 0; for (j = 0; j < WC_SLOTS; j++) above += x->e[j][WC_RANK] > top - k;
        if (above == k) return 0;
    }
    for (i = 0; i < k; i++) x->e[m[i]][WC_RANK] = top + 1u + i;
    return 1;
}
/* Record that slot now holds the picture (call after the file was copied whole): key and stack id; then it goes to the top with its stack. */
static __attribute__((unused)) void wc_commit(WcIndex *x, unsigned slot, unsigned lo, unsigned hi, unsigned th, unsigned xh, unsigned grp) {
    unsigned *e = x->e[slot];
    e[WC_LO] = lo; e[WC_HI] = hi; e[WC_TH] = th; e[WC_XH] = xh; e[WC_GRP] = grp;
    e[WC_RANK] = wc_top(x) + 1u;
    wc_promote(x, slot);
}
/* Forget slot before its file is overwritten, so an interrupted copy never leaves a valid key on another picture's bytes. */
static __attribute__((unused)) void wc_clear(WcIndex *x, unsigned slot) {
    unsigned j;
    if (slot < WC_SLOTS) for (j = 0; j < WC_REC; j++) x->e[slot][j] = 0;
}
/* History order: by rank, newest first. */
static __attribute__((unused)) int wc_newest(const WcIndex *x) {
    unsigned i; int b = -1;
    for (i = 0; i < WC_SLOTS; i++) if (x->e[i][WC_RANK] && (b < 0 || x->e[i][WC_RANK] > x->e[b][WC_RANK])) b = (int)i;
    return b;
}
/* The slot of the picture older than slot cur (cur -1: none shown yet, so the newest), or -1 at the end of the history. */
static __attribute__((unused)) int wc_older(const WcIndex *x, int cur) {
    unsigned i, r; int b = -1;
    if (cur < 0) return wc_newest(x);
    if (!wc_used(x, cur)) return -1;
    r = x->e[cur][WC_RANK];
    for (i = 0; i < WC_SLOTS; i++) if (x->e[i][WC_RANK] && x->e[i][WC_RANK] < r && (b < 0 || x->e[i][WC_RANK] > x->e[b][WC_RANK])) b = (int)i;
    return b;
}
/* The slot of the picture newer than slot cur, or -1 when cur is the newest (or unknown). */
static __attribute__((unused)) int wc_newer(const WcIndex *x, int cur) {
    unsigned i, r; int b = -1;
    if (!wc_used(x, cur)) return -1;
    r = x->e[cur][WC_RANK];
    for (i = 0; i < WC_SLOTS; i++) if (x->e[i][WC_RANK] > r && (b < 0 || x->e[i][WC_RANK] < x->e[b][WC_RANK])) b = (int)i;
    return b;
}
/* WHATSAPP_DIR "/wac<slot>.bin" into out (at least WC_PATH_LEN bytes). */
static __attribute__((unused)) void wc_path(char *out, unsigned slot) {
    const char *p = WHATSAPP_DIR "/wac"; char *o = out;
    while (*p) *o++ = *p++;
    if (slot >= 10u) *o++ = (char)('0' + slot / 10u);
    *o++ = (char)('0' + slot % 10u);
    p = ".bin"; while (*p) *o++ = *p++;
    *o = 0;
}
#endif
