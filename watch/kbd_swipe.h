/* kbd_swipe.h: the Keyboard app's word guesses (docs/kbd-app.md, "Predictions"): the word a finger drew over the letter keys, or the words that fit the keys tapped so far.
 *
 * Copyright 2026 z4hida1i (ask-ai, band/swipe.h). SPDX-License-Identifier: Apache-2.0
 * Modified by fit3-home-control: the pt-BR dictionary is read through kbd_dict.h (kd_iter over the first x last buckets of both tiers) instead of ask-ai's d.bin, and every guess is a
 * kd_entry so its accents and capitals can be restored (kd_restore); offensive entries are skipped. Removed: the learning memory (own words, pairs, aim), the built-in word list, the
 * Write page (drawn letters) and autocorrection. Every division is by a constant or guarded against zero (the Cortex-M4 traps on a division by zero). Built with fit3-toolkit c9ecea8a.
 *
 * A line: the drawn line and the line through the keys of a word are cut into the same number of equal steps; the closest wins (the idea of SHARK2, Kristensson and Zhai, 2004).
 * Taps: how far each tap lies from the key it should have hit; one letter too many, missing or two swapped is seen too, and longer words that begin with the taps are offered.
 * How common a word is counts in both. Whole numbers only. Distances are 16ths of a pixel; a row counts as SW_ROW pixels, whatever the height of the keys.
 * Freestanding (no libc, no globals); host-tested in tests/kbd_app_test.c. The caller gives the time source (tick) and an opened kd_dict, or none (then nothing is found). */
#ifndef KBD_SWIPE_H
#define KBD_SWIPE_H
#include "kbd_dict.h"
#define SW_STEPS 24
#define SW_POINTS 96u
#define SW_ROW 62
#define SW_WORST (32 * 16)
#define SW_NEAR 36                 /* pixels: so far from the line's ends may a word begin and end in the first search */
#define SW_FAR 64                  /* the same in the second search, when the first found nothing */
#define SW_LOOSE 2                 /* and so many times further from the line it may lie */
#define SW_RARE_MS 300u            /* the rare tier is searched while the whole search is younger than this */
#define SW_MS 1200u                /* and the common tier */
#define SW_W_COMMON 8              /* line cost of one rank (of 31) less common */
#define SW_T_COMMON 14             /* the same for taps */
#define SW_BEST 4
#define SW_EXACT 3                 /* spellings of exactly the tapped letters kept aside ("nao": "não"), so one pass serves both */
#define SW_WL (KD_MAX_LEN + 2u)
#define SW_FN static __attribute__((unused))
enum { SW_LINE = 0, SW_TAPS };

typedef struct {
    const kd_dict *d;                                                 /* 0: no dictionary */
    unsigned (*tick)(void);                                           /* milliseconds; 0: no time limit */
    int x[26], y[26], pitch; unsigned short far[26][26];              /* the middles of the letter keys (16ths), and how far apart they are */
    int px[SW_POINTS], py[SW_POINTS], len; unsigned n;                /* the finger's line, in pixels until sw_guess */
    int ax[SW_STEPS], ay[SW_STEPS], bx[SW_STEPS], by[SW_STEPS], kx[SW_WL], ky[SW_WL], seg[SW_POINTS], all;
    unsigned mode, loose, t0, took, last;                             /* took: the slowest search so far, last: the latest (ms) */
    int err;                                                          /* the last kd_* error (negative), 0 */
    char tw[SW_WL]; int tx[SW_WL], ty[SW_WL]; unsigned tn;            /* the word being tapped: folded letters and where each was tapped (16ths) */
    kd_entry best[SW_BEST]; int cost[SW_BEST]; unsigned found;
    kd_entry exact[SW_EXACT]; unsigned n_exact;                      /* from sw_taps: the dictionary's spellings of tw, most common first */
    unsigned rare_off;                                                /* first letters (bits, a = bit 0) whose rare tier is not searched (not in memory) */
} Swipe;

SW_FN int sw_apart(int dx, int dy) { int a, b; dx = dx < 0 ? -dx : dx; dy = dy < 0 ? -dy : dy; a = dx > dy ? dx : dy; b = dx > dy ? dy : dx; return b * 2 > a ? (a * 27 + b * 18) / 32 : (a * 31 + b * 9) / 32; }      /* within 3% */
SW_FN int sw_same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
SW_FN void sw_ecopy(kd_entry *d, const kd_entry *s) { unsigned char *a = (unsigned char *)d; const unsigned char *b = (const unsigned char *)s; unsigned n = sizeof *d; while (n--) *a++ = *b++; }
SW_FN unsigned sw_now(const Swipe *s) { return s->tick ? s->tick() : 0u; }

/* keep the SW_BEST cheapest, one per folded key (the first spelling of a key is its most common one, so it is never replaced by an equal cost) */
SW_FN void sw_offer(Swipe *s, const kd_entry *e, int cost) {
    int i, k;
    for (i = 0; i < (int)s->found; i++) if (sw_same(s->best[i].key, e->key)) {
        if (cost >= s->cost[i]) return;
        for (k = i; k + 1 < (int)s->found; k++) { sw_ecopy(&s->best[k], &s->best[k + 1]); s->cost[k] = s->cost[k + 1]; }
        s->found--; break;
    }
    for (i = 0; i < (int)SW_BEST; i++) if (i >= (int)s->found || cost < s->cost[i]) break;
    if (i == (int)SW_BEST) return;
    if (s->found < SW_BEST) s->found++;
    for (k = (int)s->found - 1; k > i; k--) { sw_ecopy(&s->best[k], &s->best[k - 1]); s->cost[k] = s->cost[k - 1]; }
    sw_ecopy(&s->best[i], e); s->cost[i] = cost;
}

/* ---- lines ---- */
/* n points with segment lengths seg (seg[0] unused) and total `all` -> SW_STEPS points equally far apart */
SW_FN void sw_cut(const int *x, const int *y, const int *seg, int all, unsigned n, int *ox, int *oy) {
    int done = 0, want = all / (SW_STEPS - 1); unsigned i, k = 1;
    if (!n) { for (k = 0; k < SW_STEPS; k++) ox[k] = oy[k] = 0; return; }
    ox[0] = x[0]; oy[0] = y[0];
    for (i = 1; i < n && k < SW_STEPS; i++) {
        int d = seg[i];
        while (k < SW_STEPS && want <= done + d) {
            int t = want - done;
            if (d > 0) { ox[k] = x[i - 1] + (x[i] - x[i - 1]) * t / d; oy[k] = y[i - 1] + (y[i] - y[i - 1]) * t / d; } else { ox[k] = x[i]; oy[k] = y[i]; }
            k++; want = all * (int)k / (SW_STEPS - 1);
        }
        done += d;
    }
    for (; k < SW_STEPS; k++) { ox[k] = x[n - 1]; oy[k] = y[n - 1]; }
}
SW_FN void sw_line_word(Swipe *s, const kd_entry *e) {
    unsigned n = 0, i; int d = 0, f = 0, mx = 0, my = 0, all = 0, el, seg[SW_WL], lim, c = -1, k;
    for (i = 0; i < e->len; i++) if ((k = e->key[i] - 'a') != c) { if (k < 0 || k > 25) return; seg[n] = c >= 0 ? s->far[c][k] : 0; all += seg[n]; s->kx[n] = s->x[k]; s->ky[n++] = s->y[k]; c = k; }
    el = all - s->all; el = el < 0 ? -el : el;
    if (n < 2 || el > (s->loose ? s->all / 2 + 960 : s->all / 3 + 480)) return;
    sw_cut(s->kx, s->ky, seg, all, n, s->bx, s->by); lim = SW_WORST * SW_STEPS * (s->loose ? SW_LOOSE : 1);
    for (i = 0; i < SW_STEPS; i++) { int q = sw_apart(s->ax[i] - s->bx[i], s->ay[i] - s->by[i]); d += i && i < SW_STEPS - 1 ? q : q * 2; if (d > lim) return; mx += s->ax[i] - s->bx[i]; my += s->ay[i] - s->by[i]; }
    mx /= SW_STEPS; my /= SW_STEPS;
    for (i = 0; i < SW_STEPS; i++) f += sw_apart(s->ax[i] - s->bx[i] - mx, s->ay[i] - s->by[i] - my);   /* the shape alone: the same line a little beside the keys */
    d = (d + f) / 2;
    sw_offer(s, e, d / SW_STEPS + el / 40 + (31 - (int)e->rank) * SW_W_COMMON + ((e->flags & KD_F_CAPS) ? 100 : 0));
}

/* ---- taps ---- */
SW_FN void sw_taps_word(Swipe *s, const kd_entry *e) {
    const char *c = e->key; unsigned m = e->len, n = s->tn, i, j, bad = 0, wrong = 0; int cost = 0, done = 1;
    if (!n || m + 1u < n) return;
    if (m == n && s->n_exact < SW_EXACT && sw_same(c, s->tw)) sw_ecopy(&s->exact[s->n_exact++], e);
    if (m >= n) for (i = 0; i < n; i++) {
        int d;
        if (c[i] == s->tw[i]) continue;
        d = sw_apart(s->tx[i] - s->x[c[i] - 'a'], s->ty[i] - s->y[c[i] - 'a']);
        if (++bad > 1u + n / 5u || (d > 46 * 16 && (wrong++ || m != n || n < 5))) { done = 0; break; }
        cost += d > 46 * 16 ? 190 : 70 + d / 3;
    }
    if (m < n || !done) {                                             /* one letter too many, missing, or two swapped */
        if (n < 3 || m > n + 1u) return;
        for (i = 0; i < n && i < m && c[i] == s->tw[i]; i++) {}
        if (m == n) { if (i + 1u >= n || c[i] != s->tw[i + 1] || c[i + 1] != s->tw[i]) return; i += 2; j = i; }
        else if (m > n) j = i + 1u; else { j = i; i++; }
        while (i < n && j < m && s->tw[i] == c[j]) { i++; j++; }
        if (i < n || j < m) return;
        cost = 170; m = n;
    }
    cost += (31 - (int)e->rank) * SW_T_COMMON + ((e->flags & KD_F_CAPS) ? 60 : 0);
    if (m != n) cost += 60 + 10 * (int)(m - n);                       /* a longer word that begins with the taps */
    sw_offer(s, e, cost);
}

/* every word of the dictionary that begins with one of `from` and ends with one of `to` (bits, a = bit 0); the rare tier too when `rare` */
SW_FN void sw_run(Swipe *s, unsigned mode, unsigned from, unsigned to, int rare) {
    unsigned t, k, i; kd_iter it; kd_entry e; int r = 0;
    s->mode = mode; s->t0 = sw_now(s); s->found = 0; s->err = 0;
    if (!s->d) return;
    for (t = 0; t < 2u && !s->err; t++) {
        if (t && !rare) break;
        for (k = 0; k < 26u && !s->err; k++) if ((from >> k & 1u) && !(t && (s->rare_off >> k & 1u))) for (i = 0; i < 26u; i++) if (to >> i & 1u) {
            if ((r = kd_iter_init(&it, s->d, (int)t, (char)('a' + k), (char)('a' + i)))) { s->err = r; break; }
            while ((r = kd_iter_next(&it, &e)) == 1) { if (e.flags & KD_F_OFFENSIVE) continue; if (mode == SW_LINE) sw_line_word(s, &e); else sw_taps_word(s, &e); }
            if (r < 0) { s->err = r; break; }
            if (s->tick && sw_now(s) - s->t0 > (t ? SW_RARE_MS : SW_MS)) goto out;
        }
    }
out:
    s->last = sw_now(s) - s->t0; if (s->last > s->took) s->took = s->last;
}

/* ---- from outside ---- */
/* s->x, s->y hold the middles of the letter keys in pixels; pitch is the height of a row in pixels */
SW_FN void sw_keys(Swipe *s, int pitch) {
    unsigned i, k; s->pitch = pitch > 0 ? pitch : SW_ROW;
    for (i = 0; i < 26u; i++) { s->x[i] *= 16; s->y[i] = s->y[i] * 16 * SW_ROW / s->pitch; }
    for (i = 0; i < 26u; i++) for (k = 0; k < 26u; k++) s->far[i][k] = (unsigned short)sw_apart(s->x[i] - s->x[k], s->y[i] - s->y[k]);
}
SW_FN void sw_start(Swipe *s, int x, int y) { s->n = 1; s->len = 0; s->px[0] = x; s->py[0] = y; }
SW_FN int sw_add(Swipe *s, int x, int y) {                           /* 1: the finger moved on */
    int d; unsigned i;
    if (!s->n) { sw_start(s, x, y); return 0; }
    d = sw_apart(x - s->px[s->n - 1], y - s->py[s->n - 1]); if (d < 4) return 0;
    s->len += d;
    if (s->n == SW_POINTS) { for (i = 1; i < SW_POINTS / 2u; i++) { s->px[i] = s->px[2u * i]; s->py[i] = s->py[2u * i]; } s->n = SW_POINTS / 2u; }
    s->px[s->n] = x; s->py[s->n++] = y; return 1;
}
/* the words for the line drawn since sw_start (consumes it): how many, the best first in s->best */
SW_FN unsigned sw_guess(Swipe *s) {
    unsigned i, from = 0, to = 0; int pitch = s->pitch > 0 ? s->pitch : SW_ROW;
    s->found = 0; s->all = 0; s->seg[0] = 0;
    if (s->n < 2u) return 0;
    for (i = 0; i < s->n; i++) { s->px[i] = s->px[i] * 16; s->py[i] = s->py[i] * 16 * SW_ROW / pitch; if (i) { s->seg[i] = sw_apart(s->px[i] - s->px[i - 1], s->py[i] - s->py[i - 1]); s->all += s->seg[i]; } }
    s->n = 0;
    if (s->all <= 0) return 0;
    sw_cut(s->px, s->py, s->seg, s->all, SW_POINTS < 1u ? 0u : i, s->ax, s->ay);
    for (s->loose = 0; s->loose < 2u; s->loose++) {                  /* a fast finger cuts corners and ends beside its letter: nothing found, so once more and less strict */
        int r = (s->loose ? SW_FAR : SW_NEAR) * 16;
        for (i = 0; i < 26u; i++) { if (sw_apart(s->x[i] - s->ax[0], s->y[i] - s->ay[0]) < r) from |= 1u << i; if (sw_apart(s->x[i] - s->ax[SW_STEPS - 1], s->y[i] - s->ay[SW_STEPS - 1]) < r) to |= 1u << i; }
        sw_run(s, SW_LINE, from, to, !s->loose); if (s->found || s->err) break;
    }
    return s->found;
}
/* the taps of the current word: clear, then one per letter (a-z, where it was tapped in pixels from the keys' top-left) */
SW_FN void sw_tap_clear(Swipe *s) { s->tn = 0; s->tw[0] = 0; }
SW_FN int sw_tap_add(Swipe *s, char c, int x, int y) {
    int pitch = s->pitch > 0 ? s->pitch : SW_ROW;
    if (c < 'a' || c > 'z' || s->tn >= KD_MAX_LEN) return 0;
    s->tw[s->tn] = c; s->tx[s->tn] = x * 16; s->ty[s->tn] = y * 16 * SW_ROW / pitch; s->tw[++s->tn] = 0; return 1;
}
/* the best words for s->tw: those that fit the taps, then longer ones that begin with them */
SW_FN unsigned sw_taps(Swipe *s) {
    unsigned i, from, k = 26; int m = 0, d, f;
    s->n_exact = 0;
    if (!s->tn) { s->found = 0; return 0; }
    f = s->tw[0] - 'a'; from = 1u << f;
    if (s->tx[0] - s->x[f] > 5 * 16 || s->x[f] - s->tx[0] > 5 * 16) {  /* near the edge of a key: the one beside it too */
        for (i = 0; i < 26u; i++) if (!(from >> i & 1u)) { d = sw_apart(s->x[i] - s->tx[0], s->y[i] - s->ty[0]); if (k == 26u || d < m) { k = i; m = d; } }
        if (k < 26u) from |= 1u << k;
    }
    sw_run(s, SW_TAPS, from, 0x3ffffffu, s->tn > 3u);
    return s->found;
}
#endif
