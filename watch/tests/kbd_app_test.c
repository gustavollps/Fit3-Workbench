/* Host test for the Keyboard app's text and search code (kbd_text.h, kbd_swipe.h) against the dictionary built by make_kbd_dict.py.
 *   kbd_app_test ../build/kbd_ptbr.dic
 * The screen, the touch handling and the file loader of kbd_app.c run only in the emulator (capture_kbd.py). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kbd_text.h"
#include "../kbd_swipe.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

typedef struct { const kd_u8 *p; kd_u32 n; } mem;
static int mem_read(void *ctx, kd_u32 off, kd_u8 *buf, kd_u32 n) {
    mem *m = ctx;
    if (off > m->n || n > m->n - off) return 1;
    memcpy(buf, m->p + off, n);
    return 0;
}
static const char *word(const kd_entry *e) {
    static char s[KD_UTF8_MAX];
    if (kd_restore(e, s, sizeof s) < 0) strcpy(s, "<restore failed>");
    return s;
}
static int has(const kd_entry *e, unsigned n, const char *utf8) { unsigned i; for (i = 0; i < n; i++) if (!strcmp(word(&e[i]), utf8)) return 1; return 0; }

#define PITCH 56
#define KEY_H 52

static void test_buffer(void) {
    KText t; unsigned i; char s[KT_MAX + 1];
    kt_init(&t);
    CHECK(kt_add(&t, "n\xc3\xa3o", 4) && t.len == 4);
    kt_del(&t); CHECK(t.len == 3 && !strcmp(t.buf, "n\xc3\xa3"));      /* "o" */
    kt_del(&t); CHECK(t.len == 1 && !strcmp(t.buf, "n"));             /* the whole "ã" */
    kt_del(&t); kt_del(&t); CHECK(t.len == 0 && t.buf[0] == 0);
    for (i = 0; i < KT_MAX; i++) s[i] = 'a';
    CHECK(kt_add(&t, s, KT_MAX) && t.len == KT_MAX);
    CHECK(!kt_add(&t, "b", 1) && t.len == KT_MAX && t.buf[KT_MAX] == 0);   /* refused, nothing changed */
    CHECK(!kt_letter(&t, 'x') && t.len == KT_MAX);
    kt_del(&t); CHECK(!kt_add(&t, "\xc3\xa3", 2) && t.len == KT_MAX - 1);  /* a 2-byte letter does not fit in one byte */
    CHECK(kt_put(&t, 0, "oi", 2) && t.len == 2 && !strcmp(t.buf, "oi"));
    CHECK(!kt_put(&t, 3, "x", 1));                                    /* past the end */
    CHECK(kt_clen(0xc3) == 2 && kt_clen('a') == 1 && kt_clen(0xe2) == 3 && kt_back("a\xc3\xa3", 3) == 1);
    /* words and folding */
    kt_init(&t); kt_add(&t, "Bom dia, Voc\xc3\xaa", 14);
    CHECK(kt_word(&t) == 9);
    { char w[32]; CHECK(kt_fold(t.buf + 9, t.len - 9, w, sizeof w) == 4 && !strcmp(w, "voce")); }
    kt_add(&t, " ", 1);
    { char w[32]; CHECK(kt_prev(&t, w, sizeof w) == 4 && !strcmp(w, "voce")); }
    CHECK(kt_is_cap("\xc3\x89rica") && !kt_is_cap("\xc3\xa9") && kt_is_cap("A") && !kt_is_cap("a"));
    { char w[] = "\xc3\xa1gua"; kt_cap_first(w); CHECK(!strcmp(w, "\xc3\x81gua")); }
}

static void test_shift(void) {
    KText t; kt_init(&t);
    CHECK(kt_upper(&t));                                              /* start of text */
    kt_letter(&t, 'o'); CHECK(!strcmp(t.buf, "O") && !kt_upper(&t));
    kt_letter(&t, 'i'); kt_add(&t, ". ", 2); CHECK(kt_upper(&t));     /* after a sentence */
    kt_shift_tap(&t); CHECK(!kt_upper(&t));                           /* shift turns the automatic capital off */
    kt_letter(&t, 't'); CHECK(t.buf[t.len - 1] == 't' && t.shift == KT_AUTO);
    kt_shift_tap(&t); CHECK(kt_upper(&t)); kt_letter(&t, 'u'); CHECK(t.buf[t.len - 1] == 'U' && !kt_upper(&t));
    kt_add(&t, ", ", 2); CHECK(!kt_upper(&t));                        /* not after a comma */
}

static void test_multitap(void) {
    KText t; kt_init(&t);
    CHECK(kt_multitap(&t, '2', 1000) && !strcmp(t.buf, "A"));        /* capital at the start */
    CHECK(kt_multitap(&t, '2', 1500) && !strcmp(t.buf, "B"));
    CHECK(kt_multitap(&t, '2', 2300) && !strcmp(t.buf, "C"));
    CHECK(kt_multitap(&t, '2', 3000) && !strcmp(t.buf, "A"));        /* cycles */
    CHECK(kt_multitap(&t, '2', 3000 + KT_MT_MS) && !strcmp(t.buf, "Aa"));  /* too late: a new letter */
    CHECK(kt_multitap(&t, '3', 5000) && !strcmp(t.buf, "Aad"));       /* another key: a new letter */
    CHECK(kt_multitap(&t, '0', 5100) && !strcmp(t.buf, "Aad "));
    CHECK(kt_multitap(&t, '1', 5200) && kt_multitap(&t, '1', 5300) && !strcmp(t.buf, "Aad ,"));
    CHECK(!kt_multitap(&t, '*', 5400));
    CHECK(kt_multitap(&t, '7', 0xfffffff0u) && kt_multitap(&t, '7', 0x10u) && t.buf[t.len - 1] == 'q');  /* the tick wraps */
    while (t.len < KT_MAX) kt_add(&t, "x", 1);
    CHECK(!kt_multitap(&t, '4', 9000) && t.len == KT_MAX);
}

static void test_t9(const kd_dict *d) {
    KText t; kd_entry c[KT_T9_CANDS]; int n;
    kt_init(&t); kt_add(&t, "oi ", 3);
    kt_t9_press(&t, '6', d, c, KT_T9_CANDS); kt_t9_press(&t, '2', d, c, KT_T9_CANDS); n = kt_t9_press(&t, '6', d, c, KT_T9_CANDS);
    CHECK(n > 0 && has(c, (unsigned)n, "n\xc3\xa3o"));
    CHECK(n > 0 && c[0].len == 3);                                    /* whole words first */
    printf("t9 626: %s (%d candidates), text \"%s\"\n", n > 0 ? word(&c[0]) : "-", n, t.buf);
    CHECK(t.ndg == 3 && t.t9_at == 3 && t.len > 3);
    n = kt_t9_back(&t, d, c, KT_T9_CANDS); CHECK(t.ndg == 2 && n >= 0);
    kt_t9_back(&t, d, c, KT_T9_CANDS); kt_t9_back(&t, d, c, KT_T9_CANDS); CHECK(t.len == 3 && !strcmp(t.buf, "oi "));
    kt_t9_back(&t, d, c, KT_T9_CANDS); CHECK(!strcmp(t.buf, "oi"));   /* no word: deletes */
    /* no dictionary: the keys' first letters, capital at the start */
    kt_init(&t); n = kt_t9_press(&t, '4', 0, c, KT_T9_CANDS); kt_t9_press(&t, '4', 0, c, KT_T9_CANDS);
    CHECK(n == 0 && !strcmp(t.buf, "Gg"));
    /* "obrigado": 62744236 */
    kt_init(&t);
    { const char *k = "62744236"; while (*k) n = kt_t9_press(&t, *k++, d, c, KT_T9_CANDS); }
    CHECK(n > 0 && !strcmp(t.buf, "Obrigado"));
    kt_t9_end(&t); CHECK(t.ndg == 0);
    CHECK(kt_t9_press(&t, '1', d, c, KT_T9_CANDS) == -1);
}

/* a finger line through the middles of the letters of w, every 6 px, with an offset */
static void trace(Swipe *s, const char *w, const int *cx, const int *cy, int ox, int oy) {
    int i, k, x0, y0, x1, y1;
    sw_start(s, cx[w[0] - 'a'] + ox, cy[w[0] - 'a'] + oy);
    for (i = 1; w[i]; i++) {
        x0 = cx[w[i - 1] - 'a'] + ox; y0 = cy[w[i - 1] - 'a'] + oy; x1 = cx[w[i] - 'a'] + ox; y1 = cy[w[i] - 'a'] + oy;
        for (k = 1; k <= 8; k++) sw_add(s, x0 + (x1 - x0) * k / 8, y0 + (y1 - y0) * k / 8);
    }
}
static void swipe_case(Swipe *s, const char *w, const char *want, const int *cx, const int *cy) {
    unsigned n, i;
    trace(s, w, cx, cy, 3, -4);
    n = sw_guess(s);
    printf("swipe %-9s:", w); for (i = 0; i < n; i++) printf(" %s", word(&s->best[i])); printf("  (%u ms, err %d)\n", s->last, s->err);
    CHECK(n > 0 && s->err == 0);
    CHECK(n > 0 && has(s->best, n, want));
}
static void taps_case(Swipe *s, const char *w, const char *want, const int *cx, const int *cy) {
    unsigned i;
    sw_tap_clear(s);
    for (i = 0; w[i]; i++) sw_tap_add(s, w[i], cx[w[i] - 'a'] - 2, cy[w[i] - 'a'] + 3);
    sw_taps(s);
    printf("taps  %-9s: exact", w); for (i = 0; i < s->n_exact; i++) printf(" %s", word(&s->exact[i]));
    printf(" | best"); for (i = 0; i < s->found; i++) printf(" %s", word(&s->best[i])); printf("\n");
    CHECK(s->n_exact > 0 && !strcmp(word(&s->exact[0]), want));
}

static Swipe sw;   /* large: not on the stack */
static void test_swipe(const kd_dict *d) {
    int cx[26], cy[26];
    memset(&sw, 0, sizeof sw);
    kt_letter_centers(cx, cy, 0, PITCH, KEY_H);
    CHECK(cx['q' - 'a'] == 12 && cy['q' - 'a'] == 26 && cy['z' - 'a'] == 2 * PITCH + 26 && cx['p' - 'a'] == 243);
    kt_letter_centers(sw.x, sw.y, 0, PITCH, KEY_H); sw_keys(&sw, PITCH);
    sw.d = d;
    swipe_case(&sw, "obrigado", "obrigado", cx, cy);
    swipe_case(&sw, "voce", "voc\xc3\xaa", cx, cy);
    swipe_case(&sw, "nao", "n\xc3\xa3o", cx, cy);
    taps_case(&sw, "nao", "n\xc3\xa3o", cx, cy);
    taps_case(&sw, "voce", "voc\xc3\xaa", cx, cy);
    /* the rare tier off for every letter (the app before its window is loaded): common words still come */
    sw.rare_off = 0x3ffffffu;
    swipe_case(&sw, "obrigado", "obrigado", cx, cy);
    sw.rare_off = 0;
    /* no dictionary */
    sw.d = 0; trace(&sw, "voce", cx, cy, 0, 0); CHECK(sw_guess(&sw) == 0);
    sw.d = d;
}

static void test_guards(const kd_dict *d) {
    Swipe *s = calloc(1, sizeof *s); KText t; int x[26], y[26];
    if (!s) { fails++; return; }
    kt_letter_centers(s->x, s->y, 0, PITCH, KEY_H);
    sw_keys(s, 0); CHECK(s->pitch == SW_ROW);                         /* pitch 0 falls back */
    s->d = d;
    sw_start(s, 40, 40); CHECK(sw_guess(s) == 0);                     /* one point */
    sw_start(s, 40, 40); sw_add(s, 41, 41); sw_add(s, 40, 40); CHECK(sw_guess(s) == 0);   /* no length */
    s->pitch = 0; CHECK(sw_tap_add(s, 'a', 10, 10)); s->pitch = SW_ROW;
    CHECK(!sw_tap_add(s, 'A', 1, 1) && !sw_tap_add(s, '1', 1, 1));
    sw_tap_clear(s); CHECK(sw_taps(s) == 0);
    kt_letter_centers(x, y, 0, 0, 0); CHECK(x[0] > 0 && y['q' - 'a'] == 0);
    kt_init(&t); CHECK(!kt_prev(&t, (char[8]){0}, 8) && kt_word(&t) == 0);
    { char o[4]; CHECK(kt_fold("abcdef", 6, o, sizeof o) == 0 && kt_fold("a1", 2, o, sizeof o) == 0); }
    CHECK(sw_apart(0, 0) == 0 && sw_apart(-30, 40) >= 48 && sw_apart(-30, 40) <= 52);
    free(s);
}

int main(int argc, char **argv) {
    FILE *f; long n; kd_u8 *p; mem m; kd_dict d;
    if (argc != 2) { fprintf(stderr, "usage: %s kbd_ptbr.dic\n", argv[0]); return 2; }
    f = fopen(argv[1], "rb");
    if (!f || fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
    p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
    fclose(f);
    m.p = p; m.n = (kd_u32)n;
    if (kd_open(&d, mem_read, &m, (kd_u32)n)) { printf("FAIL: kd_open\n"); return 1; }
    test_buffer(); test_shift(); test_multitap(); test_t9(&d); test_swipe(&d); test_guards(&d);
    free(p);
    if (fails) { printf("kbd_app_test: %d failure(s)\n", fails); return 1; }
    printf("kbd_app_test: ok\n");
    return 0;
}
