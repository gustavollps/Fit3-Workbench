/* kbd_text.h: the Keyboard app's text (docs/kbd-app.md): the reply buffer in UTF-8 bytes, shift and
 * automatic capitals, multi-tap and T9 composing, word folding and the letter-key geometry the swipe
 * search shares. Freestanding (no libc, no globals) so tests/kbd_app_test.c runs it on the host. */
#ifndef KBD_TEXT_H
#define KBD_TEXT_H
#include "kbd_dict.h"

#define KT_MAX 100u                 /* bytes; equals reply_app.h REPLY_MAX_LEN (kbd_app.c checks) */
#define KT_MT_MS 900u               /* the same multi-tap key within this cycles its letter */
#define KT_T9_CANDS 8
#define KT_FN static __attribute__((unused))

enum { KT_AUTO = 0, KT_UP, KT_LOW };  /* shift: automatic, the next letter upper case, the next lower case */

typedef struct {
    char buf[KT_MAX + 1]; unsigned len;
    unsigned shift;
    char mt_key; unsigned mt_i, mt_t, mt_at, mt_up;   /* multi-tap: key, letter index, time, byte where its letter starts, upper case */
    char dg[KD_MAX_LEN + 1]; unsigned ndg, t9_at, t9_up; /* T9: digits of the composing word, where it starts, capitalised */
} KText;

KT_FN void kt_init(KText *t) { unsigned char *p = (unsigned char *)t; unsigned n = sizeof *t; while (n--) *p++ = 0; }

/* the bytes of a UTF-8 character starting with b (1 for a stray continuation byte) */
KT_FN unsigned kt_clen(unsigned char b) { return b >= 0xf0 ? 4u : b >= 0xe0 ? 3u : b >= 0xc0 ? 2u : 1u; }
/* where the character before byte `at` starts */
KT_FN unsigned kt_back(const char *s, unsigned at) { if (!at) return 0; at--; while (at && ((unsigned char)s[at] & 0xc0) == 0x80) at--; return at; }

/* replace [at, len) with s[0..n): 0 when it would pass KT_MAX (nothing changes) */
KT_FN int kt_put(KText *t, unsigned at, const char *s, unsigned n) {
    unsigned i;
    if (at > t->len || at + n > KT_MAX) return 0;
    for (i = 0; i < n; i++) t->buf[at + i] = s[i];
    t->len = at + n; t->buf[t->len] = 0; return 1;
}
KT_FN int kt_add(KText *t, const char *s, unsigned n) { return kt_put(t, t->len, s, n); }
KT_FN void kt_del(KText *t) { t->len = kt_back(t->buf, t->len); t->buf[t->len] = 0; t->mt_key = 0; }

KT_FN int kt_autocap(const KText *t) {
    unsigned n = t->len; char c;
    if (!n) return 1;
    if (n < 2u || t->buf[n - 1] != ' ') return 0;
    c = t->buf[n - 2]; return c == '.' || c == '!' || c == '?';
}
KT_FN int kt_upper(const KText *t) { return t->shift == KT_UP || (t->shift == KT_AUTO && kt_autocap(t)); }
KT_FN void kt_shift_tap(KText *t) { t->shift = kt_upper(t) ? KT_LOW : KT_UP; }

/* a lower-case letter a-z typed (in the case shift says): 0 when full */
KT_FN int kt_letter(KText *t, char c) {
    char s = kt_upper(t) && c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    t->mt_key = 0;
    if (!kt_add(t, &s, 1)) return 0;
    t->shift = KT_AUTO; return 1;
}

/* one letter of s folded to a-z (accents and case dropped); *used: its bytes. 0: not a letter */
KT_FN char kt_fold1(const char *s, unsigned *used) {
    unsigned char a = (unsigned char)s[0], b;
    *used = 1;
    if (a >= 'a' && a <= 'z') return (char)a;
    if (a >= 'A' && a <= 'Z') return (char)(a + 32);
    if (a != 0xc3) return 0;
    b = (unsigned char)s[1]; if ((b & 0xc0) != 0x80) return 0;
    *used = 2; b = (unsigned char)(b | 0x20);   /* U+00C0..U+00DE -> U+00E0..U+00FE */
    if (b >= 0xa0 && b <= 0xa5) return 'a';
    if (b == 0xa7) return 'c';
    if (b >= 0xa8 && b <= 0xab) return 'e';
    if (b >= 0xac && b <= 0xaf) return 'i';
    if (b == 0xb1) return 'n';
    if (b >= 0xb2 && b <= 0xb6) return 'o';
    if (b >= 0xb9 && b <= 0xbc) return 'u';
    return 0;
}
/* where the word at the end of the text starts (len when it ends with a non-letter) */
KT_FN unsigned kt_word(const KText *t) {
    unsigned at = t->len, p, u;
    while (at) { p = kt_back(t->buf, at); if (!kt_fold1(t->buf + p, &u) || p + u != at) break; at = p; }
    return at;
}
/* s[0..n) folded into out (cap bytes with the NUL): its length, or 0 when it holds a non-letter or is too long */
KT_FN unsigned kt_fold(const char *s, unsigned n, char *out, unsigned cap) {
    unsigned i = 0, k = 0, u; char c;
    while (i < n) { if (!(c = kt_fold1(s + i, &u)) || k + 1u >= cap || k >= KD_MAX_LEN) return 0; out[k++] = c; i += u; }
    out[k] = 0; return k;
}
/* the folded word before the final space ("Bom dia " -> "dia"): its length, 0 when there is none */
KT_FN unsigned kt_prev(const KText *t, char *out, unsigned cap) {
    KText v; unsigned at, i;
    if (!t->len || t->buf[t->len - 1] != ' ') return 0;
    v.len = t->len - 1; for (i = 0; i < v.len; i++) v.buf[i] = t->buf[i];
    at = kt_word(&v); return at == v.len ? 0 : kt_fold(v.buf + at, v.len - at, out, cap);
}
KT_FN int kt_is_cap(const char *s) { unsigned char a = (unsigned char)s[0]; return (a >= 'A' && a <= 'Z') || (a == 0xc3 && (unsigned char)s[1] >= 0x80 && (unsigned char)s[1] <= 0x9e && (unsigned char)s[1] != 0x97); }
/* the first letter of s upper case, in place */
KT_FN void kt_cap_first(char *s) {
    unsigned char a = (unsigned char)s[0], b;
    if (a >= 'a' && a <= 'z') s[0] = (char)(a - 32);
    else if (a == 0xc3) { b = (unsigned char)s[1]; if (b >= 0xa0 && b <= 0xbe && b != 0xb7) s[1] = (char)(b - 0x20); }
}

/* ---- multi-tap: '2'..'9' letters, '1' punctuation, '0' space ---- */
KT_FN const char *kt_mt_set(char key) {
    switch (key) { case '1': return ".,?!"; case '2': return "abc"; case '3': return "def"; case '4': return "ghi"; case '5': return "jkl";
                   case '6': return "mno"; case '7': return "pqrs"; case '8': return "tuv"; case '9': return "wxyz"; default: return 0; }
}
KT_FN unsigned kt_slen(const char *s) { unsigned n = 0; while (s[n]) n++; return n; }
/* a multi-tap key pressed at time now (ms): 1 typed or cycled, 0 refused */
KT_FN int kt_multitap(KText *t, char key, unsigned now) {
    const char *set = kt_mt_set(key); char c; unsigned n;
    if (key == '0') { t->mt_key = 0; return kt_add(t, " ", 1); }
    if (!set) return 0;
    n = kt_slen(set);
    if (key == t->mt_key && now - t->mt_t < KT_MT_MS && t->mt_at + 1u == t->len) {
        t->mt_i = n ? (t->mt_i + 1u) % n : 0; t->mt_t = now;
        c = set[t->mt_i]; if (t->mt_up && c >= 'a') c = (char)(c - 32);
        t->buf[t->mt_at] = c; return 1;
    }
    t->mt_up = (unsigned)kt_upper(t);
    c = set[0]; if (t->mt_up && c >= 'a') c = (char)(c - 32);
    if (!kt_add(t, &c, 1)) { t->mt_key = 0; return 0; }
    t->mt_key = key; t->mt_i = 0; t->mt_t = now; t->mt_at = t->len - 1u; t->shift = KT_AUTO; return 1;
}

/* ---- T9 ---- */
KT_FN char kt_t9_digit(char c) {
    static const char map[26] = { '2','2','2','3','3','3','4','4','4','5','5','5','6','6','6','7','7','7','7','8','8','8','9','9','9','9' };
    return c >= 'a' && c <= 'z' ? map[c - 'a'] : 0;
}
/* the composing word from the digits so far: its candidates in out (whole words of that length first), and the text
 * shows the first one (or its first letters, or the keys' first letters). Returns how many, -1 when the text is full
 * (the last digit is dropped), or a kd_* error code below -1 (the keys' letters still show) */
KT_FN int kt_t9_show(KText *t, const kd_dict *d, kd_entry *out, int max) {
    char w[KD_UTF8_MAX]; int n = 0, i, k, ex; unsigned wl = 0;
    kd_entry tmp;
    if (d) n = kd_t9_lookup(d, t->dg, 1, out, max);
    if (n < 0) n = n == -1 ? -2 : n;
    for (i = 0, ex = 0; n > 0 && i < n; i++) if (out[i].len == t->ndg) {   /* stable: whole words first */
        if (i != ex) { tmp = out[i]; for (k = i; k > ex; k--) out[k] = out[k - 1]; out[ex] = tmp; }
        ex++;
    }
    if (n > 0 && out[0].len == t->ndg && kd_restore(&out[0], w, (int)sizeof w) > 0) wl = kt_slen(w);
    else if (n > 0) { for (wl = 0; wl < t->ndg; wl++) w[wl] = out[0].key[wl]; w[wl] = 0; }
    else { for (wl = 0; wl < t->ndg; wl++) { const char *s = kt_mt_set(t->dg[wl]); w[wl] = s ? s[0] : '?'; } w[wl] = 0; }
    if (t->t9_up) kt_cap_first(w);
    if (!kt_put(t, t->t9_at, w, wl)) { if (t->ndg) t->dg[--t->ndg] = 0; return -1; }
    return n;
}
/* a T9 digit '2'..'9' pressed: starts a word or adds to it */
KT_FN int kt_t9_press(KText *t, char key, const kd_dict *d, kd_entry *out, int max) {
    int r;
    if (key < '2' || key > '9' || t->ndg >= KD_MAX_LEN) return -1;
    if (!t->ndg) { t->t9_at = t->len; t->t9_up = (unsigned)kt_upper(t); }
    t->dg[t->ndg++] = key; t->dg[t->ndg] = 0;
    r = kt_t9_show(t, d, out, max);
    if (r == -1 && !t->ndg) t->len = t->t9_at, t->buf[t->len] = 0;
    else t->shift = KT_AUTO;
    return r;
}
KT_FN int kt_t9_back(KText *t, const kd_dict *d, kd_entry *out, int max) {
    if (!t->ndg) { kt_del(t); return 0; }
    t->dg[--t->ndg] = 0;
    if (!t->ndg) { t->len = t->t9_at; t->buf[t->len] = 0; return 0; }
    return kt_t9_show(t, d, out, max);
}
KT_FN void kt_t9_end(KText *t) { t->ndg = 0; t->dg[0] = 0; }

/* ---- the letter keys: middles of q..p, a..l, z..m over rows of `pitch` px starting at `top`, keys key_h tall ---- */
KT_FN void kt_letter_centers(int *x, int *y, int top, int pitch, int key_h) {
    static const char keys[] = "qwertyuiopasdfghjklzxcvbnm";
    static const unsigned char first[4] = { 0, 10, 19, 26 };
    static const short lo[3] = { 0, 13, 38 }, hi[3] = { 256, 243, 218 };
    unsigned r, k, n;
    for (r = 0; r < 3u; r++) {
        n = (unsigned)(first[r + 1] - first[r]);
        for (k = 0; k < n; k++) {
            int i = keys[first[r] + k] - 'a';
            x[i] = lo[r] + (hi[r] - lo[r]) * (int)(2u * k + 1u) / (int)(2u * (n ? n : 1u));
            y[i] = top + (int)r * pitch + key_h / 2;
        }
    }
}
#endif
