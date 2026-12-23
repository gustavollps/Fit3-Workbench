/* Keyboard (band app, docs/kbd-app.md): the reply keyboard for the "Write reply" row (watch/reply_host.c, reply_app.h). QWERTY with swipe typing and word chips, or a T9 pad with
 * multi-tap (dictionary words on request); a symbols page behind Aa; accents come only from the predictions (watch/kbd_dict.h). One dictionary language at a time, chosen
 * with the language chip among the KB_LANGS whose file is on the band (the companion installs each language on its own); the choice is kept in KB_LANG_PATH. Opened from the Hub (no ReplyCtx) it is a scratch pad with Send disabled.
 *
 * Copyright 2026 z4hida1i (ask-ai, band/ask.c). SPDX-License-Identifier: Apache-2.0
 * Modified by fit3-home-control: only the keyboard idea and layout of ask-ai's Ask page remain (letter rows, word strip over the keys, swipe on the letters); the question/answer
 * page, the learning memory, the Write page and every network part were removed. New: the reply buffer and byte limit (kbd_text.h), T9 and multi-tap, the pt-BR dictionary read from
 * RAM copies of its sections loaded by a timer (no file seek on the band, docs/band-data-paths.md), ReplyCtx submission. Built with fit3-toolkit c9ecea8a.
 *
 * The dictionary is only ever read through f_open/f_read, forward. The one file written is KB_LANG_PATH (KB_LANG_BYTES, rewritten whole when the language chip changes it). */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "tile_app.h"
#include "reply_app.h"
#include "accent_font.h"

/* struct copies inside kbd_dict.h / kbd_text.h may become memcpy calls; the image has no libc */
static __attribute__((unused, used)) void *memcpy(void *d, const void *s, __SIZE_TYPE__ n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; while (n--) *a++ = *b++; return d; }
#include "kbd_text.h"
#include "kbddir.h"
#include "kbd_swipe.h"

#define keep_screen_on()             F(0x2c224f2c, void, (void))()
#define lv_indev_get_point(i, p)     F(0x2c279310, void, (lv_indev_t *, void *))(i, p)   /* writes {i32 x, i32 y}, screen coordinates */
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define lv_obj_get_height(o)         F(0x2c277d90, i32, (const lv_obj_t *))(o)            /* as ask-ai band/ask.c */
#define EV_PRESSING 2
#define EV_PRESS_LOST 3
#define EV_RELEASED 8
#define FL_GESTURE_BUBBLE (1u << 15)
#define FL_SCROLL_CHAIN ((1u << 8) | (1u << 9))
#define LABEL_CLIP 4u                                                 /* as home_controls.c HOME_LABEL_CLIP; the dot mode walked the text back past its start in the emulator */
#define ALIGN_RIGHT 3
#define FT_20 ROBOTO_MEDIUM(10)
#define C_KEY 0x3186
#define C_SIDE 0x2104
#define C_NEXT 0x2a0c

#if KT_MAX != REPLY_MAX_LEN
#error "kbd_text.h KT_MAX must equal reply_app.h REPLY_MAX_LEN"
#endif

#define KB_SURF_H 226                /* the key surface: its top is always 176 px down the screen */
#define KB_Q_PITCH 56
#define KB_Q_KEY 52
#define KB_T_PITCH 45
#define KB_T_KEY 41
#define KB_CHIP_H 36
#define KB_CHUNK 4096u               /* the loader reads the file forward in these */
#define KB_CHUNKS_PER_TICK 6u
#define KB_TICK_MS 30u
#define KB_THINK_MS 70u              /* predictions after this long without a key */
#define KB_MOVE 16                   /* px: a press that moves further is a swipe */
#define KB_KEYS 40

enum { K_SHIFT = 1, K_DEL, K_LAYER, K_SEND };
enum { SP_HEAD, SP_T9I, SP_PAIRS, SP_BIG, SP_WIN, SP_N };
enum { DS_NONE, DS_LOAD, DS_OK, DS_BAD, DS_NOMEM };
enum { CH_WORD = 1, CH_NEXT, CH_SWIPE, CH_T9, CH_MODE, CH_LANG };
#define KB_LANG_PATH KBD_DIR "/lang.cfg"   /* 'K' 'L' and the two-letter tag: the dictionary language; missing, unknown or not installed means the first installed (docs/band-storage.md) */
#define KB_LANG_BYTES 4u
/* Every language the app knows, one fixed dictionary path each; a new language appends a row (tag: two capital letters, the chip text). */
static const struct { const char *tag, *path; } KB_LANGS[] = { { "PT", KD_PATH }, { "EN", KD_PATH_EN } };
#define KB_NLANG (sizeof KB_LANGS / sizeof KB_LANGS[0])
#define KB_HEAD_BYTES (KD_HEADER_BYTES + 2u * (KD_BUCKETS + 1u) * 4u)
#define KB_T9I_BYTES ((KD_T9_BUCKETS + 1u) * 4u)

typedef struct { u8 *p; u32 lo, hi, cap, kind; u8 ready, pend, pad[2]; } Span;
typedef struct { lv_obj_t *o, *l; short x0, x1, row; u16 color; char code; } Key;
typedef struct { kd_entry e; char txt[KD_UTF8_MAX]; u32 kind; lv_obj_t *o, *l; } Chip;

typedef struct {
    ReplyCtx *ctx;
    lv_obj_t *root, *surf, *view, *txt, *diag, *count;
    lv_timer_t *timer;
    TileSwipe tsw;
    lv_font_t acc24;
    i32 scr_h, top, top_abs, gone;
    KText t;
    Swipe sw;
    kd_dict d;
    Key keys[KB_KEYS]; u32 nkeys, layer, mt, want_layer, shown_upper;
    Chip chip[3]; u32 nchips;
    i32 pt[2], x0, y0, down, moved; u32 rep_at;
    u32 sw_from, sw_end, auto_sp, think_at, think_due, search_ms, searched;
    char note[28]; u32 note_until;
    u32 ds, pos, size, crc, pre, t0, dict_ms; i32 fd; u8 *chunk; Span sp[SP_N];
    kd_entry cands[KT_T9_CANDS]; int ncand;
    char disp[KT_MAX + 4], diag_c[TXT_MAX], count_c[TXT_MAX];
    u32 crc_tab[256];
    u32 sym, want_sym, lang, langs; /* the symbols page shown; the dictionary language (KB_LANGS index); installed languages (bit per KB_LANGS row) */
} Kb;

static u32 kb_ms(void) { return lv_tick_get(); }
static void kb_buzz(void) { motor_once(1, 1); }
static int kb_pad(const Kb *k) { return k->layer && !k->sym; }      /* the T9 pad geometry (5 rows); QWERTY and the symbols page use 4 */

/* ---- the dictionary in RAM: section copies the read callback serves; a byte outside them is an error, never a file read ---- */
static int kb_read(void *ctx, kd_u32 off, kd_u8 *buf, kd_u32 n) {
    Kb *k = (Kb *)ctx; u32 i;
    for (i = 0; i < SP_N; i++) {
        Span *s = &k->sp[i];
        if (s->ready && s->p && off >= s->lo && off <= s->hi && n <= s->hi - off) { mcopy(buf, s->p + (off - s->lo), n); return 0; }
    }
    return -1;
}
static int kb_big(const Kb *k, u32 kind) { return k->ds == DS_OK && k->sp[SP_BIG].ready && k->sp[SP_BIG].kind == kind; }
static u32 kb_idx(const Kb *k, u32 tier, u32 b) { return kd_u32le(k->sp[SP_HEAD].p + KD_HEADER_BYTES + 4u * (tier * (KD_BUCKETS + 1u) + b)); }
static void kb_want(Kb *k, u32 s, u32 lo, u32 hi, u32 kind) {
    Span *p = &k->sp[s];
    if (k->ds != DS_OK || !p->p || hi < lo || hi - lo > p->cap) return;
    if ((p->ready || p->pend) && p->lo == lo && p->hi == hi) return;
    p->lo = lo; p->hi = hi; p->kind = kind; p->ready = hi == lo; p->pend = hi != lo;   /* an empty window needs no read */
    if (p->ready) return;
    if (k->fd >= 0 && k->pos > lo) { f_close(k->fd); k->fd = -1; }   /* behind us: no seek, so start the file again */
}
static void kb_want_big(Kb *k, u32 kind) {
    if (k->ds != DS_OK) return;
    if (kind) kb_want(k, SP_BIG, k->d.h[KD_H_T9], k->d.h[KD_H_PAIRS], 1);
    else kb_want(k, SP_BIG, kb_idx(k, 0, 0), kb_idx(k, 0, KD_BUCKETS), 0);
}
static void kb_want_win(Kb *k, char c) {
    u32 l = (u32)(c - 'a');
    if (k->ds != DS_OK || l > 25u) return;
    kb_want(k, SP_WIN, kb_idx(k, 1, l * 26u), kb_idx(k, 1, l * 26u + 26u), l);
}
static u32 kb_rare_off(const Kb *k) {
    const Span *w = &k->sp[SP_WIN];
    return w->ready && w->kind < 26u ? 0x3ffffffu & ~(1u << w->kind) : 0x3ffffffu;
}
static u32 kb_crc(const Kb *k, u32 c, const u8 *p, u32 n) { while (n--) c = k->crc_tab[(c ^ *p++) & 255u] ^ (c >> 8); return c; }
static void kb_dict_fail(Kb *k, u32 ds) {
    u32 i;
    if (k->fd >= 0) f_close(k->fd);
    k->fd = -1; k->ds = ds;
    for (i = 0; i < SP_N; i++) { if (k->sp[i].p) app_free(k->sp[i].p); k->sp[i].p = 0; k->sp[i].ready = k->sp[i].pend = 0; }
}
static int kb_alloc(Kb *k, u32 s, u32 lo, u32 hi, u32 cap) {
    Span *p = &k->sp[s];
    p->p = (u8 *)app_malloc(cap ? cap : 4u); if (!p->p) return 0;
    p->cap = cap; p->lo = lo; p->hi = hi; p->ready = 0; p->pend = 1; p->kind = 0;
    return 1;
}
/* the first chunk: header and index known, the copies allocated (0: damaged or no memory, already reported) */
static int kb_head(Kb *k, const u8 *b, u32 n) {
    u32 h[16], i, t0, t1, big;
    if (n < KD_HEADER_BYTES + (KD_BUCKETS + 1u) * 4u) { kb_dict_fail(k, DS_BAD); return 0; }
    for (i = 0; i < 16u; i++) h[i] = kd_u32le(b + 4u * i);
    t0 = kd_u32le(b + KD_HEADER_BYTES); t1 = kd_u32le(b + KD_HEADER_BYTES + 4u * KD_BUCKETS);
    if (h[KD_H_MAGIC] != KD_MAGIC || h[KD_H_VERSION] != KD_VERSION || h[KD_H_SIZE] > KD_MAX_BYTES || (h[KD_H_SIZE] & 3u) || h[KD_H_INDEX] != KD_HEADER_BYTES
        || t0 != KB_HEAD_BYTES || t1 < t0 || h[KD_H_T9] < t1 || h[KD_H_PAIRS] < h[KD_H_T9] + KB_T9I_BYTES || h[KD_H_PAIRS] > h[KD_H_SIZE]
        || h[KD_H_PAIRS_LEN] > KD_PAIRS_MAX || h[KD_H_PAIRS_LEN] > h[KD_H_SIZE] - h[KD_H_PAIRS] || h[KD_H_SIZE] < n) { kb_dict_fail(k, DS_BAD); return 0; }
    k->size = h[KD_H_SIZE];
    big = t1 - t0 > h[KD_H_PAIRS] - h[KD_H_T9] ? t1 - t0 : h[KD_H_PAIRS] - h[KD_H_T9];
    if (!kb_alloc(k, SP_HEAD, 0, KB_HEAD_BYTES, KB_HEAD_BYTES) || !kb_alloc(k, SP_T9I, h[KD_H_T9], h[KD_H_T9] + KB_T9I_BYTES, KB_T9I_BYTES)
        || !kb_alloc(k, SP_PAIRS, h[KD_H_PAIRS], h[KD_H_PAIRS] + h[KD_H_PAIRS_LEN], h[KD_H_PAIRS_LEN]) || !kb_alloc(k, SP_BIG, t0, t1, big)) { kb_dict_fail(k, DS_NOMEM); return 0; }
    if (k->layer && !k->mt) { k->sp[SP_BIG].lo = h[KD_H_T9]; k->sp[SP_BIG].hi = h[KD_H_PAIRS]; k->sp[SP_BIG].kind = 1; }
    return 1;
}
/* the whole file was read once: CRC, then kd_open from the copies, then the rare-tier window */
static void kb_preloaded(Kb *k) {
    u32 l, m = 0, a, b; u8 one[4];
    if (f_read(k->fd, one, 1u) > 0) { kb_dict_fail(k, DS_BAD); return; }     /* longer than its header says */
    f_close(k->fd); k->fd = -1; k->pre = 0;
    if (~k->crc != kd_u32le(k->sp[SP_HEAD].p + 4u * KD_H_CRC)) { kb_dict_fail(k, DS_BAD); return; }
    if (kd_open(&k->d, kb_read, k, k->size)) { kb_dict_fail(k, DS_BAD); return; }
    for (l = 0; l < 26u; l++) {
        a = kb_idx(k, 1, l * 26u); b = kb_idx(k, 1, l * 26u + 26u);
        if (b < a) { kb_dict_fail(k, DS_BAD); return; }
        if (b - a > m) m = b - a;
    }
    k->ds = DS_OK; k->dict_ms = kb_ms() - k->t0;
    k->sp[SP_WIN].p = (u8 *)app_malloc(m ? m : 4u);
    if (k->sp[SP_WIN].p) { k->sp[SP_WIN].cap = m; k->sp[SP_WIN].kind = 26u; }    /* no memory for it: no rare words, the rest works */
    k->think_due = 1; k->think_at = 0;
}
static u32 kb_fill(Kb *k, u32 n) {
    u32 got = 0; i32 r;
    while (got < n) { r = f_read(k->fd, k->chunk + got, n - got); if (r <= 0) break; got += (u32)r; }
    return got;
}
/* one chunk of the forward pass: 0 when there is nothing more to read now */
static int kb_step(Kb *k) {
    u32 i, n, got, lim = 0;                                          /* a span behind the position was restarted by kb_want */
    for (i = 0; i < SP_N; i++) if (k->sp[i].pend && k->sp[i].hi > lim) lim = k->sp[i].hi;
    if (k->pre) lim = k->size ? k->size : KB_CHUNK;
    else if (!lim) { if (k->fd >= 0) { f_close(k->fd); k->fd = -1; } return 0; }
    if (k->fd < 0) { k->fd = f_open(KB_LANGS[k->lang].path, "r"); k->pos = 0; if (k->fd < 0) { kb_dict_fail(k, DS_BAD); return 0; } }
    n = lim - k->pos; if (n > KB_CHUNK) n = KB_CHUNK;
    got = kb_fill(k, n);
    if (k->pre && !k->size) { if (!kb_head(k, k->chunk, got)) return 0; if (got > k->size) got = k->size; n = got; }
    if (got < n || !got) { kb_dict_fail(k, DS_BAD); return 0; }
    if (k->pre) {                                                     /* CRC of bytes [16, size) */
        u32 s = k->pos < 16u ? 16u - k->pos : 0u;
        if (s < got) k->crc = kb_crc(k, k->crc, k->chunk + s, got - s);
    }
    for (i = 0; i < SP_N; i++) {
        Span *p = &k->sp[i]; u32 a, b;
        if (!p->pend) continue;
        a = p->lo > k->pos ? p->lo : k->pos; b = p->hi < k->pos + got ? p->hi : k->pos + got;
        if (a < b) mcopy(p->p + (a - p->lo), k->chunk + (a - k->pos), b - a);
        if (k->pos + got >= p->hi) { p->pend = 0; p->ready = 1; if (!k->pre && (i == SP_BIG || i == SP_WIN)) { k->think_due = 1; k->think_at = 0; } }
    }
    k->pos += got;
    if (k->pre && k->pos >= k->size) { kb_preloaded(k); return 0; }
    return 1;
}

/* ---- text width with the accent font and its slot fallback (chip sizes) ---- */
static u32 kb_cp(const char **s) {
    const u8 *p = (const u8 *)*s; u32 c = p[0];
    if (c >= 0xc0 && c < 0xe0 && (p[1] & 0xc0) == 0x80) { *s += 2; return (c & 0x1fu) << 6 | (p[1] & 0x3fu); }
    *s += 1; return c;
}
static i32 kb_text_w(const Kb *k, const char *s) {
    typedef int (*Glyph)(const void *, void *, u32, u32);
    const lv_font_t *f = (const lv_font_t *)FT_SMALL; i32 w = 0;
    while (*s) {
        u32 d[5], c = kb_cp(&s);
        if (((Glyph)k->acc24.get_glyph_dsc)(&k->acc24, d, c, 0) || (f && ((Glyph)f->get_glyph_dsc)(f, d, c, 0))) w += *(u16 *)((u8 *)d + 4);
        else w += 14;
    }
    return w;
}

/* ---- screen ---- */
static void kb_status(Kb *k) {
    char b[TXT_MAX], *p = b; const char *s = 0;
    if (k->gone) return;
    if (k->note[0]) s = k->note;
    else if (k->ds == DS_LOAD) s = "Loading...";
    else if (k->ds == DS_NONE) s = "No dictionary";
    else if (k->ds == DS_BAD) s = "Dictionary damaged";
    else if (k->ds == DS_NOMEM) s = "No memory";
    else if (k->searched) { p = put(p, "Search "); p = putn(p, k->search_ms, 1); put(p, " ms"); }
    else if (!k->ctx) s = "Scratch pad";
    else { p = put(p, "Dict "); p = putn(p, k->dict_ms, 1); put(p, " ms"); }
    set_txt(k->diag, k->diag_c, s ? s : b);
    p = putn(b, k->t.len, 1); p = put(p, "/"); putn(p, KT_MAX, 1);
    set_txt(k->count, k->count_c, b);
    set_text_color(k->count, k->t.len >= 90u ? C_WARN : C_MUTED);
}
static void kb_note(Kb *k, const char *s, u32 ms) { u32 i; for (i = 0; i + 1u < sizeof k->note && s[i]; i++) k->note[i] = s[i]; k->note[i] = 0; k->note_until = ms ? kb_ms() + ms : 0; kb_status(k); }
static void kb_caps(Kb *k) {
    u32 up = (u32)kt_upper(&k->t), i; char s[2];
    for (i = 0; i < k->nkeys; i++) {
        Key *y = &k->keys[i];
        if (y->code == K_SHIFT) set_bg_color(y->o, up || k->sym ? C_BTN : C_SIDE);
        else if (!k->layer && !k->sym && y->code >= 'a' && y->code <= 'z' && up != k->shown_upper) { s[0] = up ? (char)(y->code - 32) : y->code; s[1] = 0; lv_label_set_text(y->l, s); }
    }
    k->shown_upper = up;
}
static void kb_show(Kb *k) {
    u32 i; i32 vh, th;
    if (k->gone) return;
    for (i = 0; i < k->t.len; i++) k->disp[i] = k->t.buf[i];
    k->disp[i++] = '_'; k->disp[i] = 0;
    lv_label_set_text(k->txt, k->disp);
    lv_obj_update_layout(k->txt); th = lv_obj_get_height(k->txt); vh = k->top - KB_CHIP_H - 6 - 28;
    lv_obj_set_pos(k->txt, 6, th > vh - 4 ? vh - 2 - th : 2);               /* the last lines stay in view */
    kb_caps(k); kb_status(k);
}
static void kb_chips_show(Kb *k) {
    i32 w[3], sum = 0, x = 2; u32 i;
    if (k->gone) return;
    for (i = 0; i < 3u; i++) {
        w[i] = 0;
        if (i < k->nchips) { w[i] = kb_text_w(k, k->chip[i].txt) + 20; if (w[i] < 44) w[i] = 44; sum += w[i]; }
    }
    for (i = 0; i < 3u; i++) {
        Chip *c = &k->chip[i];
        if (i >= k->nchips) { lv_obj_add_flag(c->o, FL_HIDDEN); continue; }
        if (sum > 256 - 4 - 4 * (i32)k->nchips) w[i] = w[i] * (256 - 4 - 4 * (i32)k->nchips) / (sum ? sum : 1);
        lv_obj_set_size(c->o, w[i], KB_CHIP_H); lv_obj_set_pos(c->o, x, k->top - KB_CHIP_H - 2); x += w[i] + 4;
        set_bg_color(c->o, c->kind == CH_NEXT ? C_NEXT : c->kind == CH_MODE || c->kind == CH_LANG ? C_SIDE : C_CARD);
        lv_obj_set_size(c->l, w[i] - 8, 30); lv_obj_set_pos(c->l, 4, 3);
        lv_label_set_text(c->l, c->txt);
        lv_obj_clear_flag(c->o, FL_HIDDEN);
    }
}
static void kb_chips_clear(Kb *k) { if (k->nchips) { k->nchips = 0; kb_chips_show(k); } }
static int kb_chip_add(Kb *k, const kd_entry *e, u32 kind, int cap) {
    Chip *c; u32 i;
    if (k->nchips >= 3u) return 0;
    c = &k->chip[k->nchips];
    if (e) { sw_ecopy(&c->e, e); if (kd_restore(e, c->txt, (int)sizeof c->txt) <= 0) return 0; if (cap) kt_cap_first(c->txt); }
    for (i = 0; i < k->nchips; i++) if (sw_same(k->chip[i].txt, c->txt)) return 0;
    c->kind = kind; k->nchips++; return 1;
}
static void kb_chip_text(Kb *k, const char *s, u32 kind) {
    Chip *c; u32 i;
    if (k->nchips >= 3u) return;
    c = &k->chip[k->nchips];
    for (i = 0; s[i] && i + 1u < sizeof c->txt; i++) c->txt[i] = s[i];
    c->txt[i] = 0; c->kind = kind; k->nchips++;
}

/* ---- predictions ---- */
static void kb_pairs(Kb *k, u32 max) {
    char prev[KD_MAX_LEN + 1]; kd_entry e[4]; int n, i, cap = kt_upper(&k->t);
    if (k->ds != DS_OK || !kt_prev(&k->t, prev, sizeof prev)) return;
    n = kd_pairs(&k->d, prev, e, 4);
    for (i = 0; i < n && k->nchips < max; i++) kb_chip_add(k, &e[i], CH_NEXT, cap);
}
/* the language chip, only while no word is offered; the mode chip on the T9 pad (the other mode's name) */
static void kb_chips_end(Kb *k) {
    if (!k->nchips) kb_chip_text(k, KB_LANGS[k->lang].tag, CH_LANG);
    if (k->layer && k->ds == DS_OK) { if (k->nchips > 2u) k->nchips = 2u; kb_chip_text(k, k->mt ? "Predict" : "Tap", CH_MODE); }
}
static void kb_t9_chips(Kb *k) {
    int i, from;
    k->nchips = 0;
    if (k->t.ndg && k->ncand > 0) {
        from = k->cands[0].len == k->t.ndg ? 1 : 0;
        for (i = from; i < k->ncand && k->nchips < 2u; i++) if (k->cands[i].len >= k->t.ndg) kb_chip_add(k, &k->cands[i], CH_T9, (int)k->t.t9_up);
    } else if (!k->t.ndg) kb_pairs(k, 2);
    kb_chips_end(k);
}
static void kb_think(Kb *k) {
    char w[KD_MAX_LEN + 1], typed[KT_MAX + 1]; int cx[26], cy[26]; u32 at, wl, i, cap;
    if (k->layer && !k->mt) { if (k->t.ndg) { k->ncand = kt_t9_show(&k->t, kb_big(k, 1) ? &k->d : 0, k->cands, KT_T9_CANDS); if (k->ncand < 0) k->ncand = 0; kb_show(k); } kb_t9_chips(k); kb_chips_show(k); return; }
    if (k->sw_end == k->t.len) { if (!k->nchips) { kb_chips_end(k); kb_chips_show(k); } return; }   /* a swiped word keeps its alternatives */
    k->nchips = 0;                                                     /* QWERTY and multi-tap: the word being typed, by its letters */
    at = kt_word(&k->t);
    if (at == k->t.len) { if (k->t.len && k->t.buf[k->t.len - 1] == ' ') kb_pairs(k, 3); kb_chips_end(k); kb_chips_show(k); return; }
    wl = kt_fold(k->t.buf + at, k->t.len - at, w, sizeof w);
    if (!wl) { kb_chips_end(k); kb_chips_show(k); return; }
    kb_want_win(k, w[0]);
    if (!kb_big(k, 0)) { kb_chips_end(k); kb_chips_show(k); return; }
    if (k->sw.tn != wl || !sw_same(k->sw.tw, w)) {                    /* taps lost (deleted, chip, accent): the key middles stand in */
        kt_letter_centers(cx, cy, 0, KB_Q_PITCH, KB_Q_KEY); sw_tap_clear(&k->sw);
        for (i = 0; i < wl; i++) sw_tap_add(&k->sw, w[i], cx[w[i] - 'a'], cy[w[i] - 'a']);
    }
    k->sw.d = &k->d; k->sw.rare_off = kb_rare_off(k);
    sw_taps(&k->sw); k->search_ms = k->sw.last; k->searched = 1;
    for (i = 0; at + i < k->t.len; i++) typed[i] = k->t.buf[at + i];
    typed[i] = 0; cap = (u32)kt_is_cap(typed);
    for (i = 0; i < k->sw.n_exact; i++) { if (kb_chip_add(k, &k->sw.exact[i], CH_WORD, (int)cap) && sw_same(k->chip[k->nchips - 1].txt, typed)) k->nchips--; }
    for (i = 0; i < k->sw.found; i++) { if (kb_chip_add(k, &k->sw.best[i], CH_WORD, (int)cap) && sw_same(k->chip[k->nchips - 1].txt, typed)) k->nchips--; }
    kb_chips_end(k); kb_chips_show(k); kb_status(k);
}
static void kb_changed(Kb *k) { kb_show(k); k->think_due = 1; k->think_at = kb_ms(); if (!k->layer || k->mt) kb_chips_clear(k); }

/* ---- keys ---- */
static void kb_key_add(Kb *k, i32 x0, i32 x1, i32 row, char code, const char *label, const void *font, u16 color) {
    Key *y; i32 pitch = kb_pad(k) ? KB_T_PITCH : KB_Q_PITCH, kh = kb_pad(k) ? KB_T_KEY : KB_Q_KEY, ly;
    if (k->nkeys >= KB_KEYS) return;
    y = &k->keys[k->nkeys++];
    y->x0 = (short)x0; y->x1 = (short)x1; y->row = (short)row; y->code = code; y->color = color;
    y->o = mk_box(k->surf, x0 + 1, row * pitch, x1 - x0 - 2, kh, 6, color);
    lv_obj_clear_flag(y->o, FL_CLICKABLE);
    ly = font == FT_20 ? (kh - 24) / 2 : (kh - 29) / 2;
    y->l = mk_text(y->o, 0, ly, x1 - x0 - 2, font, k->ctx || code != K_SEND ? C_WHITE : C_MUTED, ALIGN_CENTER, label);
}
static void kb_build(Kb *k) {
    static const char r0[] = "qwertyuiop", r1[] = "asdfghjkl", r2[] = "zxcvbnm";
    char s[2]; i32 i;
    lv_obj_clean(k->surf); k->nkeys = 0; s[1] = 0;
    k->shown_upper = (u32)kt_upper(&k->t);
    if (k->sym) {                                                      /* the symbols page, QWERTY geometry, on either layer */
        static const char d0[] = "1234567890", d1[] = "!?@#$%&*()", d2[] = "\"'<>-+/:";
        for (i = 0; i < 10; i++) { s[0] = d0[i]; kb_key_add(k, 256 * i / 10, 256 * (i + 1) / 10, 0, d0[i], s, FT_SMALL, C_KEY); }
        for (i = 0; i < 10; i++) { s[0] = d1[i]; kb_key_add(k, 256 * i / 10, 256 * (i + 1) / 10, 1, d1[i], s, FT_SMALL, C_KEY); }
        kb_key_add(k, 0, 38, 2, K_SHIFT, "abc", FT_20, C_SIDE);
        for (i = 0; i < 8; i++) { s[0] = d2[i]; kb_key_add(k, 38 + 180 * i / 8, 38 + 180 * (i + 1) / 8, 2, d2[i], s, FT_SMALL, C_KEY); }
        kb_key_add(k, 218, 256, 2, K_DEL, "Del", FT_20, C_SIDE);
        kb_key_add(k, 0, 42, 3, K_LAYER, k->layer ? "T9" : "ABC", FT_20, C_SIDE);
        kb_key_add(k, 42, 70, 3, ',', ",", FT_SMALL, C_KEY);
        kb_key_add(k, 70, 160, 3, ' ', "space", FT_20, C_KEY);
        kb_key_add(k, 160, 188, 3, '.', ".", FT_SMALL, C_KEY);
    } else if (!k->layer) {
        for (i = 0; i < 10; i++) { s[0] = k->shown_upper ? (char)(r0[i] - 32) : r0[i]; kb_key_add(k, 256 * i / 10, 256 * (i + 1) / 10, 0, r0[i], s, FT_SMALL, C_KEY); }
        for (i = 0; i < 9; i++) { s[0] = k->shown_upper ? (char)(r1[i] - 32) : r1[i]; kb_key_add(k, 13 + 230 * i / 9, 13 + 230 * (i + 1) / 9, 1, r1[i], s, FT_SMALL, C_KEY); }
        kb_key_add(k, 0, 38, 2, K_SHIFT, "Aa", FT_20, C_SIDE);
        for (i = 0; i < 7; i++) { s[0] = k->shown_upper ? (char)(r2[i] - 32) : r2[i]; kb_key_add(k, 38 + 180 * i / 7, 38 + 180 * (i + 1) / 7, 2, r2[i], s, FT_SMALL, C_KEY); }
        kb_key_add(k, 218, 256, 2, K_DEL, "Del", FT_20, C_SIDE);
        kb_key_add(k, 0, 42, 3, K_LAYER, "T9", FT_20, C_SIDE);
        kb_key_add(k, 42, 70, 3, ',', ",", FT_SMALL, C_KEY);
        kb_key_add(k, 70, 160, 3, ' ', "space", FT_20, C_KEY);
        kb_key_add(k, 160, 188, 3, '.', ".", FT_SMALL, C_KEY);
    } else {
        static const char lab[9][7] = { "1 .,?", "2 abc", "3 def", "4 ghi", "5 jkl", "6 mno", "7 pqrs", "8 tuv", "9 wxyz" };
        for (i = 0; i < 9; i++) kb_key_add(k, 256 * (i % 3) / 3, 256 * (i % 3 + 1) / 3, i / 3, (char)('1' + i), lab[i], FT_SMALL, C_KEY);
        kb_key_add(k, 0, 85, 3, K_SHIFT, "Aa", FT_20, C_SIDE);
        kb_key_add(k, 85, 171, 3, '0', "0 space", FT_20, C_KEY);
        kb_key_add(k, 171, 256, 3, K_DEL, "Del", FT_20, C_SIDE);
        kb_key_add(k, 0, 72, 4, K_LAYER, "ABC", FT_20, C_SIDE);
        kb_key_add(k, 72, 112, 4, ',', ",", FT_SMALL, C_KEY);
        kb_key_add(k, 112, 152, 4, '.', ".", FT_SMALL, C_KEY);
    }
    kb_key_add(k, kb_pad(k) ? 152 : 188, 256, kb_pad(k) ? 4 : 3, K_SEND, "Send", FT_20, k->ctx ? C_A : C_BTN_OFF);
    kb_caps(k);
}
static int kb_hit(const Kb *k, i32 x, i32 y) {
    i32 pitch = kb_pad(k) ? KB_T_PITCH : KB_Q_PITCH, rows = kb_pad(k) ? 5 : 4, row = y < 0 ? 0 : y / pitch, best = -1, bd = 0, d; u32 i;
    if (row >= rows) row = rows - 1;
    for (i = 0; i < k->nkeys; i++) {
        const Key *q = &k->keys[i];
        if (q->row != row) continue;
        d = x < q->x0 ? q->x0 - x : x >= q->x1 ? x - q->x1 + 1 : 0;
        if (best < 0 || d < bd) { best = (i32)i; bd = d; }
    }
    return best;
}
static void kb_set_page(Kb *k, u32 layer, u32 sym) {
    kt_t9_end(&k->t); k->t.mt_key = 0; sw_tap_clear(&k->sw); k->sw_end = 0xffffffffu; k->ncand = 0;
    k->layer = layer; k->want_layer = layer; k->sym = sym; k->want_sym = sym;   /* mt is the session's choice (CH_MODE) */
    kb_want_big(k, layer && !k->mt);
    kb_build(k); k->nchips = 0; kb_chips_show(k); kb_changed(k);
}
static void kb_end_word(Kb *k) { kt_t9_end(&k->t); k->t.mt_key = 0; }
static void kb_send(Kb *k) {
    int r;
    kb_end_word(k);
    while (k->t.len && k->t.buf[k->t.len - 1] == ' ') k->t.len--;
    k->t.buf[k->t.len] = 0; kb_show(k);
    if (!k->ctx) { kb_buzz(); kb_note(k, "Open from a notification", 1500); return; }
    if (!k->t.len) { kb_buzz(); return; }
    r = reply_submit(k->ctx, k->t.buf, k->t.len);
    kb_note(k, r == REPLY_OK ? "Sending..." : r == REPLY_E_LINK ? "No phone link" : r == REPLY_E_BUSY ? "Busy" : "Text refused", r == REPLY_OK ? 0 : 1500);
    if (r != REPLY_OK) kb_buzz();
}
static void kb_del(Kb *k) {
    if (k->layer && !k->mt) { k->ncand = kt_t9_back(&k->t, kb_big(k, 1) ? &k->d : 0, k->cands, KT_T9_CANDS); if (k->ncand < 0) k->ncand = 0; }
    else kt_del(&k->t);
    if (k->sw.tn) k->sw.tn--, k->sw.tw[k->sw.tn] = 0;
    k->auto_sp = 0; k->sw_end = 0xffffffffu; kb_changed(k);
}
static void kb_punct(Kb *k, char c) {
    char s[2]; s[0] = c; s[1] = ' ';
    kb_end_word(k);
    if (k->auto_sp && k->t.len && k->t.buf[k->t.len - 1] == ' ') { if (!kt_put(&k->t, k->t.len - 1, s, 2)) kb_buzz(); }
    else if (!kt_add(&k->t, s, 1)) kb_buzz();
    k->auto_sp = 0; k->sw_end = 0xffffffffu; kb_changed(k);
}
static void kb_sym(Kb *k, char c) {
    char s[1]; s[0] = c;
    if (c == '!' || c == '?' || c == ':') { kb_punct(k, c); return; }
    kb_end_word(k);
    if (!kt_add(&k->t, s, 1)) kb_buzz();
    k->auto_sp = 0; k->sw_end = 0xffffffffu; kb_changed(k);
}
static void kb_key(Kb *k, const Key *y, i32 x, i32 py) {
    char c = y->code; int r;
    if (k->sym && c > ' ' && c != ',' && c != '.') kb_sym(k, c);      /* digits and symbols type themselves */
    else if (c >= 'a' && c <= 'z') {
        if (kt_word(&k->t) == k->t.len) sw_tap_clear(&k->sw);
        if (!kt_letter(&k->t, c)) { kb_buzz(); return; }
        sw_tap_add(&k->sw, c, x, py);
        k->auto_sp = 0; k->sw_end = 0xffffffffu; kb_changed(k);
    } else if (c >= '2' && c <= '9') {
        if (k->mt) r = kt_multitap(&k->t, c, kb_ms());
        else { r = kt_t9_press(&k->t, c, kb_big(k, 1) ? &k->d : 0, k->cands, KT_T9_CANDS); k->ncand = r > 0 ? r : 0; r = r != -1; }
        if (!r) kb_buzz();
        k->auto_sp = 0; kb_changed(k);
    } else if (c == '1') { kt_t9_end(&k->t); if (!kt_multitap(&k->t, '1', kb_ms())) kb_buzz(); k->auto_sp = 0; kb_changed(k); }
    else if (c == '0' || c == ' ') { kb_end_word(k); if (!kt_add(&k->t, " ", 1)) kb_buzz(); k->auto_sp = 0; k->sw_end = 0xffffffffu; kb_changed(k); }
    else if (c == ',' || c == '.') kb_punct(k, c);
    else if (c == K_SHIFT) {                                           /* Aa: lower -> Upper -> symbols -> lower */
        if (k->sym) { k->want_sym = 0; k->t.shift = KT_LOW; }
        else if (kt_upper(&k->t)) { kb_end_word(k); k->want_sym = 1; k->t.shift = KT_AUTO; }
        else { kt_shift_tap(&k->t); kb_caps(k); }
    }
    else if (c == K_LAYER) { if (k->sym) k->want_sym = 0; else k->want_layer = !k->layer; }
    else if (c == K_SEND) kb_send(k);
}
static void kb_swiped(Kb *k) {
    char w[KD_UTF8_MAX]; u32 i, from;
    k->sw.d = kb_big(k, 0) ? &k->d : 0; k->sw.rare_off = kb_rare_off(k);
    if (!sw_guess(&k->sw)) { kb_buzz(); if (k->sw.d) k->search_ms = k->sw.last, k->searched = 1; kb_status(k); return; }
    k->search_ms = k->sw.last; k->searched = 1;
    if (kd_restore(&k->sw.best[0], w, (int)sizeof w) <= 0) return;
    if (k->t.len && k->t.buf[k->t.len - 1] != ' ' && !kt_add(&k->t, " ", 1)) { kb_buzz(); return; }
    if (kt_upper(&k->t)) kt_cap_first(w);
    from = k->t.len;
    if (!kt_add(&k->t, w, kt_slen(w)) || !kt_add(&k->t, " ", 1)) { k->t.len = from; k->t.buf[from] = 0; kb_buzz(); kb_show(k); return; }
    k->t.shift = KT_AUTO; sw_tap_clear(&k->sw);
    k->sw_from = from; k->sw_end = k->t.len; k->auto_sp = 1; k->nchips = 0;
    for (i = 1; i < k->sw.found; i++) kb_chip_add(k, &k->sw.best[i], CH_SWIPE, kt_is_cap(w));
    kb_show(k); kb_chips_show(k);
}
/* which dictionaries are on the band: bit i set when KB_LANGS[i]'s file opens. Probed once when the window opens (no dictionary is open yet, so never two
 * files at once); a language installed while the Keyboard is open shows up on the next opening. The file's contents are checked when it loads. */
static u32 kb_lang_probe(void) {
    u32 i, m = 0; i32 fd;
    for (i = 0; i < KB_NLANG; i++) { fd = f_open(KB_LANGS[i].path, "r"); if (fd >= 0) { f_close(fd); m |= 1u << i; } }
    return m;
}
/* the first installed language from i on, wrapping (i itself counts); i when none is installed */
static u32 kb_lang_from(u32 have, u32 i) {
    u32 n, j;
    for (n = 0; n < KB_NLANG; n++) { j = (i + n) % KB_NLANG; if (have & (1u << j)) return j; }
    return i % KB_NLANG;
}
/* the language: KB_LANG_PATH holds 'K' 'L' and a KB_LANGS tag; a missing or unknown tag means the first language; either way, the first installed from there */
static u32 kb_lang_load(u32 have) {
    u8 b[KB_LANG_BYTES + 1]; i32 fd = f_open(KB_LANG_PATH, "r"), n = 0; u32 i;
    if (fd >= 0) { n = f_read(fd, b, sizeof b); f_close(fd); }
    if (n == (i32)KB_LANG_BYTES && b[0] == 'K' && b[1] == 'L')
        for (i = 0; i < KB_NLANG; i++) if ((u8)KB_LANGS[i].tag[0] == b[2] && (u8)KB_LANGS[i].tag[1] == b[3]) return kb_lang_from(have, i);
    return kb_lang_from(have, 0);
}
static void kb_open_dict(Kb *k) {
    k->pos = 0; k->fd = f_open(KB_LANGS[k->lang].path, "r");
    if (k->fd < 0) k->ds = DS_NONE; else { k->ds = DS_LOAD; k->pre = 1; k->crc = 0xffffffffu; k->t0 = kb_ms(); }
}
static void kb_lang_next(Kb *k) {
    u8 b[KB_LANG_BYTES]; i32 fd; u32 next = kb_lang_from(k->langs, k->lang + 1u);
    if (next == k->lang) { kb_buzz(); return; }                        /* no other language installed: nothing to switch to */
    k->lang = next;
    b[0] = 'K'; b[1] = 'L'; b[2] = (u8)KB_LANGS[k->lang].tag[0]; b[3] = (u8)KB_LANGS[k->lang].tag[1];
    fd = f_open(KB_LANG_PATH, "w");                                    /* one fixed 4-byte file, rewritten whole */
    if (fd >= 0) { f_write(fd, b, KB_LANG_BYTES); f_close(fd); }
    kb_end_word(k); kb_dict_fail(k, DS_NONE);
    k->size = 0; k->searched = 0; k->ncand = 0; sw_tap_clear(&k->sw);
    kb_open_dict(k);
    kb_changed(k);
}
static void kb_chip_tap(Kb *k, u32 i) {
    Chip *c = &k->chip[i]; u32 at, n = kt_slen(c->txt); int ok = 1;
    if (i >= k->nchips) return;
    if (c->kind == CH_MODE) { kb_end_word(k); k->mt = !k->mt; k->ncand = 0; kb_want_big(k, k->layer && !k->mt); kb_changed(k); return; }
    if (c->kind == CH_LANG) { kb_lang_next(k); return; }
    if (c->kind == CH_SWIPE) { if (k->sw_end != k->t.len) return; at = k->sw_from; }
    else if (c->kind == CH_T9) at = k->t.t9_at;
    else if (c->kind == CH_WORD) at = kt_word(&k->t);
    else at = k->t.len;
    if (at > k->t.len) return;
    { KText save = k->t;
      if (!kt_put(&k->t, at, c->txt, n) || !kt_add(&k->t, " ", 1)) { k->t = save; ok = 0; } }
    if (!ok) { kb_buzz(); return; }
    kt_t9_end(&k->t); k->t.shift = KT_AUTO; sw_tap_clear(&k->sw); k->auto_sp = 1; k->ncand = 0;
    if (c->kind == CH_SWIPE) { k->sw_end = k->t.len; kb_show(k); return; }
    k->sw_end = 0xffffffffu; kb_changed(k);
}
static void kb_chip_cb(lv_event_t *e) {
    Kb *k = (Kb *)lv_event_get_user_data(e); lv_obj_t *o = lv_event_get_target(e); u32 i;
    if (lv_event_get_code(e) != EV_CLICKED || k->gone) return;
    keep_screen_on();
    for (i = 0; i < 3u; i++) if (k->chip[i].o == o) { kb_chip_tap(k, i); return; }
}
static void kb_light(Kb *k, i32 i, int on) { if (i >= 0 && (u32)i < k->nkeys) set_bg_color(k->keys[i].o, on ? C_BTN : k->keys[i].color); if (!on) kb_caps(k); }
static void kb_touch(lv_event_t *e) {
    Kb *k = (Kb *)lv_event_get_user_data(e); u32 code = lv_event_get_code(e); i32 x, y, d;
    if (code == EV_DELETE) { k->gone = 1; return; }
    if (k->gone || (code != EV_PRESSED && code != EV_PRESSING && code != EV_RELEASED && code != EV_PRESS_LOST)) return;
    if (code == EV_PRESS_LOST) { kb_light(k, k->down, 0); k->down = -1; k->sw.n = 0; return; }
    lv_indev_get_point(lv_indev_get_act(), k->pt);
    x = k->pt[0]; y = k->pt[1] - k->top_abs;
    if (code == EV_PRESSED) {
        keep_screen_on();
        k->down = kb_hit(k, x, y); k->x0 = x; k->y0 = y; k->moved = 0;
        if (!k->layer && !k->sym) sw_start(&k->sw, x, y);
        kb_light(k, k->down, 1);
        if (k->down >= 0 && k->keys[k->down].code == K_DEL) { kb_del(k); k->rep_at = kb_ms() + 500u; }
        return;
    }
    if (k->down < 0) return;
    if (code == EV_PRESSING) {
        if (!k->layer && !k->sym) sw_add(&k->sw, x, y);
        d = sw_apart(x - k->x0, y - k->y0);
        if (d > KB_MOVE && !k->moved) { k->moved = 1; kb_light(k, k->down, 0); }
        return;
    }
    kb_light(k, k->down, 0);                                         /* released */
    {
        Key *q = &k->keys[k->down]; char c = q->code;
        k->down = -1;
        if (c == K_DEL) return;
        if (k->moved) { if (!k->layer && !k->sym && c >= 'a' && c <= 'z' && k->sw.len >= 40) kb_swiped(k); else k->sw.n = 0; return; }
        k->sw.n = 0;
        kb_key(k, q, k->x0, k->y0 < 0 ? 0 : k->y0);
    }
}
static void kb_timer(lv_timer_t *tm) {
    Kb *k = (Kb *)timer_user_data(tm); u32 now = kb_ms(), i;
    if (k->gone) return;
    if (k->want_layer != k->layer || k->want_sym != k->sym) kb_set_page(k, k->want_layer, k->want_sym);
    if (k->ds == DS_LOAD || k->ds == DS_OK) for (i = 0; i < KB_CHUNKS_PER_TICK && kb_step(k); i++) {}
    if (k->ds != DS_LOAD && k->pre) k->pre = 0;
    if (k->down >= 0 && (u32)k->down < k->nkeys && k->keys[k->down].code == K_DEL && !k->moved && (i32)(now - k->rep_at) >= 0) { kb_del(k); k->rep_at = now + 90u; }
    if (k->think_due && now - k->think_at >= KB_THINK_MS) { k->think_due = 0; kb_think(k); }
    if (k->note_until && (i32)(now - k->note_until) >= 0) { k->note[0] = 0; k->note_until = 0; }
    kb_status(k);
}

static void kb_free(Kb *k) {
    u32 i;
    if (k->timer) lv_timer_del(k->timer);
    if (k->fd >= 0) f_close(k->fd);
    for (i = 0; i < SP_N; i++) if (k->sp[i].p) app_free(k->sp[i].p);
    if (k->chunk) app_free(k->chunk);
    app_free(k);
}
static void *kb_create(lv_obj_t *root) {
    Kb *k = (Kb *)app_malloc(sizeof(Kb)); lv_obj_t *frame, *v; u32 i, c, b;
    if (!k) return 0;
    fill8(k, 0, sizeof(Kb));
    k->fd = -1; k->down = -1; k->sw_end = 0xffffffffu;
    for (i = 0; i < 256u; i++) { c = i; for (b = 0; b < 8u; b++) c = (c >> 1) ^ (0xedb88320u & (u32)-(i32)(c & 1u)); k->crc_tab[i] = c; }
    appdata_ensure(KBD_DIR);                                           /* before the first write (the language file); and for the dictionaries: the file service cannot create the folder */
    k->ctx = reply_ctx(root);                                          /* before tile_root: the glue's screen carries the ctx */
    k->chunk = (u8 *)app_malloc(KB_CHUNK);
    if (!k->chunk) { app_free(k); return 0; }
    frame = tile_root(root);
    k->root = frame; k->scr_h = frame != root ? SCREEN_H - TILE_TOP_PAD : SCREEN_H;
    k->top = k->scr_h - KB_SURF_H; k->top_abs = (frame != root ? TILE_TOP_PAD : 0) + k->top;
    tile_swipe_back(frame, &k->tsw, 0, k);
    accent_font_attach(&k->acc24, &FONT_ACC24, FT_SMALL);
    kt_init(&k->t);
    kt_letter_centers(k->sw.x, k->sw.y, 0, KB_Q_PITCH, KB_Q_KEY); sw_keys(&k->sw, KB_Q_PITCH); k->sw.tick = kb_ms;
    k->diag = mk_text(frame, 6, 4, 170, FT_20, C_MUTED, ALIGN_LEFT, "");
    k->count = mk_text(frame, 170, 4, 80, FT_20, C_MUTED, ALIGN_RIGHT, "");
    v = mk_box(frame, 4, 28, 248, k->top - KB_CHIP_H - 6 - 28, 8, C_CARD);
    lv_obj_clear_flag(v, FL_CLICKABLE); k->view = v;
    k->txt = mk_text(v, 6, 2, 236, &k->acc24, C_WHITE, ALIGN_LEFT, "");
    for (i = 0; i < 3u; i++) {
        Chip *ch = &k->chip[i];
        ch->o = mk_box(frame, 0, k->top - KB_CHIP_H - 2, 60, KB_CHIP_H, 10, C_CARD);
        ch->l = mk_text(ch->o, 4, 3, 52, &k->acc24, C_WHITE, ALIGN_CENTER, "");
        lv_label_set_long_mode(ch->l, LABEL_CLIP);
        lv_obj_add_event_cb(ch->o, kb_chip_cb, 0, k);
        lv_obj_add_flag(ch->o, FL_HIDDEN);
    }
    k->surf = mk_box(frame, 0, k->top, SCREEN_W, KB_SURF_H, 0, C_BLACK);
    lv_obj_add_flag(k->surf, FL_CLICKABLE);
    lv_obj_clear_flag(k->surf, FL_GESTURE_BUBBLE | FL_SCROLL_CHAIN);  /* a swipe over the keys types, it does not go back */
    lv_obj_add_event_cb(k->surf, kb_touch, 0, k);
    k->mt = 1; k->langs = kb_lang_probe(); k->lang = kb_lang_load(k->langs);                               /* T9 starts as multi-tap; "Predict" turns prediction on */
    kb_open_dict(k);
    kb_build(k); kb_show(k); k->think_due = 1;                         /* the language chip, before any word */
    k->timer = lv_timer_create(kb_timer, KB_TICK_MS, k);
    if (!k->timer) { kb_free(k); return 0; }
    return k;
}
static int kb_back(void *state) {
    Kb *k = (Kb *)state;
    if (!k) return 0;
    if (k->sym) { k->want_sym = 0; return 1; }                         /* symbols -> letters, then T9 -> QWERTY: in the timer, not inside the gesture */
    if (!k->layer) return 0;
    k->want_layer = 0; return 1;
}
static void kb_destroy(void *state) { if (state) kb_free((Kb *)state); }
APP_EXPORT(kbd_app, "Keyboard", 0, kb_create, kb_back, kb_destroy)
