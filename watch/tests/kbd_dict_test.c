/* Host test for kbd_dict.h against the dictionary built by make_kbd_dict.py.
 *   kbd_dict_test ../build/kbd_ptbr.dic
 *   kbd_dict_test --en ../build/kbd_en.dic      (English word, T9 and pair checks)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kbd_dict.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

typedef struct { const kd_u8 *p; kd_u32 n; } mem;

static int mem_read(void *ctx, kd_u32 off, kd_u8 *buf, kd_u32 n)
{
    mem *m = ctx;
    if (off > m->n || n > m->n - off)
        return 1;
    memcpy(buf, m->p + off, n);
    return 0;
}

static const char *word(const kd_entry *e)
{
    static char s[KD_UTF8_MAX];
    if (kd_restore(e, s, sizeof s) < 0)
        strcpy(s, "<restore failed>");
    return s;
}

/* first restored spelling of a folded key, or "" */
static const char *first(const kd_dict *d, const char *key)
{
    kd_entry e[8];
    int n = kd_lookup(d, key, e, 8);
    return n > 0 ? word(&e[0]) : "";
}

static int has(const kd_entry *e, int n, const char *utf8)
{
    int i;
    for (i = 0; i < n; i++)
        if (!strcmp(word(&e[i]), utf8))
            return 1;
    return 0;
}

static void check_words(const kd_dict *d)
{
    kd_entry e[8];
    int n;
    CHECK(!strcmp(first(d, "nao"), "não"));
    CHECK(!strcmp(first(d, "voce"), "você"));
    CHECK(!strcmp(first(d, "coracao"), "coração"));
    CHECK(!strcmp(first(d, "acucar"), "açúcar"));
    CHECK(!strcmp(first(d, "ideia"), "ideia"));      /* 2009 spelling, no idéia */
    CHECK(!strcmp(first(d, "voo"), "voo"));
    CHECK(!strcmp(first(d, "frequencia"), "frequência"));
    CHECK(!strcmp(first(d, "brasil"), "Brasil"));
    CHECK(!strcmp(first(d, "sao"), "são"));
    CHECK(!strcmp(first(d, "iphone"), "iPhone"));
    CHECK(!strcmp(first(d, "kkk"), "kkk"));
    CHECK(!strcmp(first(d, "ca"), "cá"));             /* all-caps CA ranks below */
    n = kd_lookup(d, "e", e, 8);                      /* e and é, conjunction first */
    CHECK(n >= 2 && !strcmp(word(&e[0]), "e") && has(e, n, "é"));
    n = kd_lookup(d, "esta", e, 8);
    CHECK(n >= 2 && !strcmp(word(&e[0]), "está") && has(e, n, "esta"));
    n = kd_lookup(d, "a", e, 8);
    CHECK(n >= 2 && !strcmp(word(&e[0]), "a") && has(e, n, "à"));
    CHECK(kd_lookup(d, "xqzw", e, 8) == 0);
    CHECK(kd_lookup(d, "Nao", e, 8) == 0);            /* keys are folded lowercase only */
    CHECK(kd_lookup(d, "", e, 8) == 0);
    CHECK(kd_lookup(d, "abcdefghijklmnopqrstuvwxyzabcde", e, 8) == 0);   /* 31 letters */
    n = kd_lookup(d, "nao", e, 1);
    CHECK(n == 1 && !strcmp(word(&e[0]), "não"));
}

static void check_t9(const kd_dict *d)
{
    kd_entry e[16];
    int n = kd_t9_lookup(d, "626", 0, e, 16);
    CHECK(n >= 2 && !strcmp(word(&e[0]), "não") && has(e, n, "mão"));
    n = kd_t9_lookup(d, "8623", 0, e, 16);
    CHECK(n >= 1 && !strcmp(word(&e[0]), "você"));
    n = kd_t9_lookup(d, "2", 0, e, 16);
    CHECK(n >= 2 && has(e, n, "a") && has(e, n, "à"));
    n = kd_t9_lookup(d, "86", 1, e, 16);              /* prefix: você is among the completions */
    CHECK(n == 16 && has(e, n, "você"));
    n = kd_t9_lookup(d, "2", 1, e, 16);
    CHECK(n == 16);
    CHECK(kd_t9_lookup(d, "1", 0, e, 16) == 0);
    CHECK(kd_t9_lookup(d, "62a", 0, e, 16) == 0);
}

static void check_pairs(const kd_dict *d)
{
    kd_entry e[KD_PAIR_FOLLOWERS];
    int n = kd_pairs(d, "bom", e, KD_PAIR_FOLLOWERS);
    CHECK(n >= 1 && !strcmp(word(&e[0]), "dia"));
    n = kd_pairs(d, "muito", e, KD_PAIR_FOLLOWERS);
    CHECK(n >= 2 && !strcmp(word(&e[0]), "obrigado") && !strcmp(word(&e[1]), "obrigada"));
    n = kd_pairs(d, "ate", e, KD_PAIR_FOLLOWERS);     /* folded prev "até" */
    CHECK(n >= 1 && !strcmp(word(&e[0]), "amanhã"));
    n = kd_pairs(d, "boa", e, 2);
    CHECK(n == 2 && !strcmp(word(&e[0]), "noite"));
    CHECK(kd_pairs(d, "xqzw", e, KD_PAIR_FOLLOWERS) == 0);
}

static void check_en(const kd_dict *d)
{
    kd_entry e[16];
    int n;
    CHECK(!strcmp(first(d, "hello"), "hello"));
    CHECK(!strcmp(first(d, "the"), "the"));
    CHECK(!strcmp(first(d, "i"), "I"));              /* NAME flag restores the capital */
    CHECK(!strcmp(first(d, "lol"), "lol"));          /* chat list */
    CHECK(!strcmp(first(d, "dont"), "dont"));        /* apostrophe-free chat form */
    CHECK(!strcmp(first(d, "iphone"), "iPhone"));
    CHECK(kd_lookup(d, "xqzw", e, 8) == 0);
    n = kd_t9_lookup(d, "43556", 0, e, 16);
    CHECK(n >= 1 && !strcmp(word(&e[0]), "hello"));
    n = kd_t9_lookup(d, "4", 0, e, 16);
    CHECK(n >= 1 && has(e, n, "I"));
    n = kd_pairs(d, "good", e, KD_PAIR_FOLLOWERS);
    CHECK(n >= 2 && !strcmp(word(&e[0]), "morning") && !strcmp(word(&e[1]), "night"));
    n = kd_pairs(d, "thank", e, KD_PAIR_FOLLOWERS);
    CHECK(n >= 1 && !strcmp(word(&e[0]), "you"));
    n = kd_pairs(d, "i", e, KD_PAIR_FOLLOWERS);
    CHECK(n >= 1 && !strcmp(word(&e[0]), "am"));
}

/* Every entry decodes and restores; counts match the header. */
static void check_walk(const kd_dict *d)
{
    kd_u32 words = 0, common = 0;
    int tier, r = 0;
    char f, l;
    kd_iter it;
    kd_entry e;
    for (tier = 0; tier < 2; tier++)
        for (f = 'a'; f <= 'z'; f++)
            for (l = 'a'; l <= 'z'; l++) {
                CHECK(kd_iter_init(&it, d, tier, f, l) == KD_OK);
                while ((r = kd_iter_next(&it, &e)) == 1) {
                    char s[KD_UTF8_MAX];
                    words++;
                    common += tier == 0;
                    if (kd_restore(&e, s, sizeof s) < 0) {
                        printf("FAIL restore %s\n", e.key);
                        fails++;
                    }
                }
                CHECK(r == 0);
            }
    CHECK(words == d->h[KD_H_WORDS]);
    CHECK(common == d->h[KD_H_COMMON]);
    printf("kbd_dict: %u words (%u common), %u bytes\n", words, common, d->h[KD_H_SIZE]);
}

static void check_corrupt(const kd_u8 *orig, kd_u32 size)
{
    kd_u8 *b = malloc(size);
    mem m = { b, size };
    kd_dict d;
    char s[4];
    kd_entry e = { "ab", 2, 0, 0, 1, { (1 << 3) | KD_MARK_TILDE } };   /* b~ is not Portuguese */

    memcpy(b, orig, size);
    b[size / 2] ^= 0x10;                                   /* payload bit flip: CRC catches it */
    CHECK(kd_open(&d, mem_read, &m, size) == KD_OK);
    CHECK(kd_check_crc(&d) == KD_E_CRC);

    memcpy(b, orig, size);
    CHECK(kd_open(&d, mem_read, &m, size - 4u) == KD_E_SIZE);   /* truncated file */
    CHECK(kd_open(&d, mem_read, &m, 10u) == KD_E_SIZE);
    b[8] ^= 4;                                              /* header size field */
    CHECK(kd_open(&d, mem_read, &m, size) == KD_E_SIZE);

    memcpy(b, orig, size);
    b[0] ^= 1;                                              /* magic */
    CHECK(kd_open(&d, mem_read, &m, size) == KD_E_FORMAT);

    memcpy(b, orig, size);
    b[KD_HEADER_BYTES + 4u * 5u + 3u] = 0x7f;                /* index offset beyond the T9 section */
    CHECK(kd_open(&d, mem_read, &m, size) == KD_E_FORMAT);

    memcpy(b, orig, size);
    b[4u * KD_H_PAIRS_LEN + 1u] = 0xff;                      /* pairs length beyond the file */
    CHECK(kd_open(&d, mem_read, &m, size) == KD_E_FORMAT);

    CHECK(kd_restore(&e, s, sizeof s) == -1);
    e.np = 0;
    CHECK(kd_restore(&e, s, 2) == -1);                       /* no room */
    CHECK(kd_restore(&e, s, 3) == 2 && !strcmp(s, "ab"));
    free(b);
}

int main(int argc, char **argv)
{
    FILE *fp;
    kd_u8 *buf;
    long size;
    mem m;
    kd_dict d;
    int en = argc == 3 && !strcmp(argv[1], "--en");
    if (argc != 2 && !en) {
        printf("usage: %s [--en] FILE.dic\n", argv[0]);
        return 2;
    }
    argv += en;
    fp = fopen(argv[1], "rb");
    if (!fp || fseek(fp, 0, SEEK_END) || (size = ftell(fp)) <= 0 || fseek(fp, 0, SEEK_SET)) {
        printf("FAIL cannot read %s\n", argv[1]);
        return 1;
    }
    buf = malloc((size_t)size);
    if (!buf || fread(buf, 1, (size_t)size, fp) != (size_t)size) {
        printf("FAIL short read %s\n", argv[1]);
        return 1;
    }
    fclose(fp);
    m.p = buf;
    m.n = (kd_u32)size;
    CHECK(kd_open(&d, mem_read, &m, m.n) == KD_OK);
    CHECK(kd_check_crc(&d) == KD_OK);
    CHECK(kd_crc32_update(0, (const kd_u8 *)"123456789", 9) == 0xcbf43926u);
    if (!fails) {
        if (en) {
            check_en(&d);
        } else {
            check_words(&d);
            check_t9(&d);
            check_pairs(&d);
        }
        check_walk(&d);
        check_corrupt(buf, m.n);
    }
    free(buf);
    if (fails) {
        printf("kbd_dict_test: %d failures\n", fails);
        return 1;
    }
    printf("kbd_dict_test: ok\n");
    return 0;
}
