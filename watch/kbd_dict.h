/* Reply keyboard dictionary (pt-BR and English files): binary format and reader (docs/kbd-dictionary.md).
 *
 * The file is built on the PC by watch/make_kbd_dict.py, which reads the constants below from this header.
 * It extends ask-ai's d.bin layout (two frequency tiers, each indexed by first x last letter, entries
 * prefix-compressed over the middle letters) with accent and case restoration, a T9 section and a
 * next-word pair table. The keyboard types only a-z, so every lookup key is the accent-folded,
 * lowercase spelling ("nao"); each entry carries the patches that restore the real spelling ("não").
 *
 * All integers are little endian. Every section starts on a 4-byte boundary and the file size is a
 * multiple of 4. The reader decodes byte-wise, so it never needs aligned loads.
 *
 * Header: 16 u32 (KD_HEADER_BYTES), indexed by KD_H_*:
 *   MAGIC "KDIC", VERSION, SIZE (whole file), CRC (CRC-32/zlib of bytes [16, SIZE)), WORDS, COMMON,
 *   INDEX (offset of the word index), T9 (offset of the T9 index), T9N (words in T9), PAIRS (offset),
 *   PAIRS_LEN (bytes), PAIRS_N (records), THRESHOLD (builder frequency that splits the tiers), 3 x 0.
 *
 * Word index at INDEX: 2 tiers x (KD_BUCKETS + 1) u32 absolute offsets. Bucket b = first*26 + last
 * (letters 0..25); bucket b of tier t spans [off[t][b], off[t][b+1]). Tier 0 (common) entries follow the
 * index, then tier 1 (rare); off[0][KD_BUCKETS] == off[1][0]. Inside a bucket, entries are sorted by
 * (middle letters, length, frequency descending), so all spellings of one folded key are adjacent and
 * the most frequent comes first.
 *
 * Main entry:
 *   b0  shared << 4 | (new & 15)   shared: middle letters kept from the previous entry of this bucket
 *                                  (0 at a bucket start; at most 15); new: middle letters that follow
 *   b1  rank << 3 | EXT << 2 | CAPS << 1 | NAME
 *                                  rank 0..31 = frequency >> 3; NAME: first letter uppercase;
 *                                  CAPS: all uppercase (NAME and CAPS together are invalid)
 *   ext (only when EXT)  bit0 SINGLE (one-letter word, bucket c x c, no middle), bit1 OFFENSIVE,
 *                        bits2-4 patch count, bit5 LONG (new += 16), bits 6-7 zero
 *   new letter codes (0..25), one byte each; middle length is at most KD_MAX_LEN - 2
 *   patch bytes: pos << 3 | mark, mark KD_MARK_*; pos indexes the whole word (0 = first letter)
 *
 * T9 index at T9: (KD_T9_BUCKETS + 1) u32 absolute offsets. Keys 2..9 as on a phone (abc def ghi jkl mno
 * pqrs tuv wxyz). Bucket = (d0 - 2) * 9 + (length 1 ? 0 : d1 - 1). Entries sorted by (digits, frequency
 * descending); the most frequent T9N words of the dictionary are included.
 * T9 entry: b0 shared << 4 | (new & 15) over the digit string; b1 as in the main entry; ext as in the
 * main entry (SINGLE unused); new digits two per byte, low nibble first, a zero nibble pads an odd
 * count; one 2-bit selector per letter (index within its key, low bits first), (length + 3) / 4 bytes;
 * patch bytes.
 *
 * Pairs at PAIRS: PAIRS_N records of u8 prev length, prev letters (ASCII a-z, folded), u8 follower count
 * (1..KD_PAIR_FOLLOWERS), then per follower: u8 length, u8 flags (NAME | CAPS << 1 | patch count << 2),
 * ASCII a-z letters, patch bytes. Followers are listed best first.
 *
 * Freestanding and host-tested (tests/kbd_dict_test.c): no libc, no globals, no float, no division.
 * The caller supplies a read callback, so the file can stay in flash or a file and be read in chunks.
 */
#ifndef KBD_DICT_H
#define KBD_DICT_H

#define KD_PATH "/user/appdata/kbd/ptbr.dic"   /* inside KBD_DIR (watch/kbddir.h); scripts/tests/test_band_push.py keeps the two in step */
#define KD_PATH_EN "/user/appdata/kbd/en.dic"      /* English dictionary, same format (make_kbd_dict.py --lang en) */
#define KD_MAGIC 0x4349444Bu              /* "KDIC" */
#define KD_VERSION 1u
#define KD_MAX_BYTES (1536u * 1024u)      /* the builder refuses a larger file; kd_open rejects one */
#define KD_HEADER_BYTES 64u
#define KD_BUCKETS 676u                   /* 26 x 26 */
#define KD_T9_BUCKETS 72u
#define KD_MAX_LEN 30u                    /* letters per word; patch pos and LONG counts fit 5 bits */
#define KD_MAX_PATCHES 7u
#define KD_PAIR_FOLLOWERS 4u
#define KD_PAIRS_MAX 8192u
#define KD_UTF8_MAX (2u * KD_MAX_LEN + 1u) /* kd_restore output incl. NUL */

enum { KD_H_MAGIC, KD_H_VERSION, KD_H_SIZE, KD_H_CRC, KD_H_WORDS, KD_H_COMMON, KD_H_INDEX, KD_H_T9,
       KD_H_T9N, KD_H_PAIRS, KD_H_PAIRS_LEN, KD_H_PAIRS_N, KD_H_THRESHOLD };

enum { KD_MARK_ACUTE = 1, KD_MARK_GRAVE = 2, KD_MARK_CIRCUMFLEX = 3, KD_MARK_TILDE = 4,
       KD_MARK_CEDILLA = 5, KD_MARK_UPPER = 7 };

/* kd_entry.flags */
#define KD_F_NAME 1u
#define KD_F_CAPS 2u
#define KD_F_OFFENSIVE 4u

/* Return codes */
#define KD_OK 0
#define KD_E_IO (-1)       /* read callback failed */
#define KD_E_FORMAT (-2)   /* bad magic, version, offsets or entry */
#define KD_E_SIZE (-3)     /* header size differs from the file, or above KD_MAX_BYTES */
#define KD_E_CRC (-4)

typedef unsigned char kd_u8;
typedef unsigned int kd_u32;
#define KD_FN static __attribute__((unused))

/* Read n bytes at file offset off into buf; return 0 on success. */
typedef int (*kd_read_fn)(void *ctx, kd_u32 off, kd_u8 *buf, kd_u32 n);

typedef struct {
    kd_read_fn read;
    void *ctx;
    kd_u32 h[16];
} kd_dict;

typedef struct {
    char key[KD_MAX_LEN + 1];     /* folded lowercase a-z, NUL terminated */
    kd_u8 len, rank, flags, np;
    kd_u8 patch[KD_MAX_PATCHES];
} kd_entry;

KD_FN kd_u32 kd_u32le(const kd_u8 *p)
{
    return (kd_u32)p[0] | ((kd_u32)p[1] << 8) | ((kd_u32)p[2] << 16) | ((kd_u32)p[3] << 24);
}

/* CRC-32 (zlib): pass 0 first, then the previous result to continue over the next chunk. */
KD_FN kd_u32 kd_crc32_update(kd_u32 crc, const kd_u8 *p, kd_u32 n)
{
    kd_u32 c = ~crc;
    while (n--) {
        int k;
        c ^= *p++;
        for (k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* Lowercase code point for letter + accent mark, or 0 when the pair is not Portuguese. */
KD_FN kd_u32 kd_accent_cp(char c, int mark)
{
    switch (mark) {
    case KD_MARK_ACUTE:
        return c == 'a' ? 0xe1u : c == 'e' ? 0xe9u : c == 'i' ? 0xedu : c == 'o' ? 0xf3u : c == 'u' ? 0xfau : 0u;
    case KD_MARK_GRAVE: return c == 'a' ? 0xe0u : 0u;
    case KD_MARK_CIRCUMFLEX: return c == 'a' ? 0xe2u : c == 'e' ? 0xeau : c == 'o' ? 0xf4u : 0u;
    case KD_MARK_TILDE: return c == 'a' ? 0xe3u : c == 'o' ? 0xf5u : 0u;
    case KD_MARK_CEDILLA: return c == 'c' ? 0xe7u : 0u;
    default: return 0u;
    }
}

KD_FN int kd_read_u32s(const kd_dict *d, kd_u32 off, kd_u32 *out, kd_u32 n)
{
    kd_u8 b[4];
    kd_u32 i;
    for (i = 0; i < n; i++) {
        if (d->read(d->ctx, off + 4u * i, b, 4u))
            return KD_E_IO;
        out[i] = kd_u32le(b);
    }
    return KD_OK;
}

/* Check one offset table: first == start, nondecreasing, last <= limit. */
KD_FN int kd_check_table(const kd_dict *d, kd_u32 off, kd_u32 n, kd_u32 start, kd_u32 limit, kd_u32 *last)
{
    kd_u32 i, prev = start, v;
    for (i = 0; i < n; i++) {
        if (kd_read_u32s(d, off + 4u * i, &v, 1u))
            return KD_E_IO;
        if ((i == 0 && v != start) || v < prev || v > limit)
            return KD_E_FORMAT;
        prev = v;
    }
    *last = prev;
    return KD_OK;
}

/* Validate the header and every offset table against the real file size. Does not check the CRC. */
KD_FN int kd_open(kd_dict *d, kd_read_fn read, void *ctx, kd_u32 file_size)
{
    kd_u8 b[KD_HEADER_BYTES];
    kd_u32 i, *h = d->h, end0, end1, endt, idx_bytes = 2u * (KD_BUCKETS + 1u) * 4u;
    int r;
    d->read = read;
    d->ctx = ctx;
    if (file_size < KD_HEADER_BYTES)
        return KD_E_SIZE;
    if (read(ctx, 0u, b, KD_HEADER_BYTES))
        return KD_E_IO;
    for (i = 0; i < 16u; i++)
        h[i] = kd_u32le(b + 4u * i);
    if (h[KD_H_MAGIC] != KD_MAGIC || h[KD_H_VERSION] != KD_VERSION)
        return KD_E_FORMAT;
    if (h[KD_H_SIZE] != file_size || file_size > KD_MAX_BYTES || (file_size & 3u))
        return KD_E_SIZE;
    if (h[KD_H_INDEX] != KD_HEADER_BYTES || h[KD_H_COMMON] > h[KD_H_WORDS] || h[KD_H_WORDS] == 0u
        || h[KD_H_T9] < h[KD_H_INDEX] + idx_bytes || (h[KD_H_T9] & 3u)
        || h[KD_H_PAIRS] < h[KD_H_T9] + (KD_T9_BUCKETS + 1u) * 4u || (h[KD_H_PAIRS] & 3u)
        || h[KD_H_PAIRS] > file_size || h[KD_H_PAIRS_LEN] > KD_PAIRS_MAX
        || h[KD_H_PAIRS_LEN] > file_size - h[KD_H_PAIRS] || h[KD_H_T9N] > h[KD_H_WORDS])
        return KD_E_FORMAT;
    r = kd_check_table(d, h[KD_H_INDEX], KD_BUCKETS + 1u, h[KD_H_INDEX] + idx_bytes, h[KD_H_T9], &end0);
    if (r)
        return r;
    r = kd_check_table(d, h[KD_H_INDEX] + (KD_BUCKETS + 1u) * 4u, KD_BUCKETS + 1u, end0, h[KD_H_T9], &end1);
    if (r)
        return r;
    r = kd_check_table(d, h[KD_H_T9], KD_T9_BUCKETS + 1u, h[KD_H_T9] + (KD_T9_BUCKETS + 1u) * 4u,
                       h[KD_H_PAIRS], &endt);
    return r;
}

/* Compare the stored CRC with bytes [16, size). Reads the whole file in 256-byte chunks. */
KD_FN int kd_check_crc(const kd_dict *d)
{
    kd_u8 b[256];
    kd_u32 off = 16u, crc = 0u, n;
    while (off < d->h[KD_H_SIZE]) {
        n = d->h[KD_H_SIZE] - off;
        if (n > sizeof b)
            n = sizeof b;
        if (d->read(d->ctx, off, b, n))
            return KD_E_IO;
        crc = kd_crc32_update(crc, b, n);
        off += n;
    }
    return crc == d->h[KD_H_CRC] ? KD_OK : KD_E_CRC;
}

/* Buffered byte stream over [pos, end). */
typedef struct {
    const kd_dict *d;
    kd_u32 pos, end, bpos, blen;
    kd_u8 buf[64];
} kd_stream;

KD_FN void kd_stream_init(kd_stream *s, const kd_dict *d, kd_u32 start, kd_u32 end)
{
    s->d = d;
    s->pos = start;
    s->end = end;
    s->bpos = s->blen = 0u;
}

KD_FN int kd_stream_done(const kd_stream *s) { return s->bpos == s->blen && s->pos >= s->end; }

/* 0 ok, KD_E_IO, or KD_E_FORMAT when the section ends mid-entry. */
KD_FN int kd_sget(kd_stream *s, kd_u8 *out)
{
    if (s->bpos == s->blen) {
        kd_u32 n = s->end - s->pos;
        if (s->pos >= s->end)
            return KD_E_FORMAT;
        if (n > sizeof s->buf)
            n = sizeof s->buf;
        if (s->d->read(s->d->ctx, s->pos, s->buf, n))
            return KD_E_IO;
        s->pos += n;
        s->blen = n;
        s->bpos = 0u;
    }
    *out = s->buf[s->bpos++];
    return KD_OK;
}

/* Read np patch bytes into e and validate them against e->key. */
KD_FN int kd_read_patches(kd_stream *s, kd_entry *e)
{
    kd_u8 i, p;
    int r;
    for (i = 0; i < e->np; i++) {
        if ((r = kd_sget(s, &p)))
            return r;
        if ((p >> 3) >= e->len)
            return KD_E_FORMAT;
        if ((p & 7u) != KD_MARK_UPPER && !kd_accent_cp(e->key[p >> 3], p & 7u))
            return KD_E_FORMAT;
        e->patch[i] = p;
    }
    return KD_OK;
}

/* Shared b1/ext decoding. Returns the ext byte (0 when absent) or a negative code. */
KD_FN int kd_read_flags(kd_stream *s, kd_u8 b1, kd_entry *e)
{
    kd_u8 ext = 0;
    int r;
    if ((b1 & 3u) == 3u)
        return KD_E_FORMAT;
    if ((b1 & 4u) && (r = kd_sget(s, &ext)))
        return r;
    if (ext & 0xc0u)
        return KD_E_FORMAT;
    e->rank = (kd_u8)(b1 >> 3);
    e->flags = (kd_u8)((b1 & 3u) | ((ext & 2u) ? KD_F_OFFENSIVE : 0u));
    e->np = (kd_u8)((ext >> 2) & 7u);
    return ext;
}

/* Iterator over one bucket of one tier of the main word list. */
typedef struct {
    kd_stream s;
    char first, last;
    kd_u8 midlen;
    char mid[KD_MAX_LEN];
} kd_iter;

/* first and last are lowercase letters 'a'..'z'; tier 0 = common, 1 = rare. */
KD_FN int kd_iter_init(kd_iter *it, const kd_dict *d, int tier, char first, char last)
{
    kd_u32 o[2];
    int r;
    if (tier < 0 || tier > 1 || first < 'a' || first > 'z' || last < 'a' || last > 'z')
        return KD_E_FORMAT;
    r = kd_read_u32s(d, d->h[KD_H_INDEX]
                     + 4u * ((kd_u32)tier * (KD_BUCKETS + 1u) + (kd_u32)(first - 'a') * 26u + (kd_u32)(last - 'a')),
                     o, 2u);
    if (r)
        return r;
    kd_stream_init(&it->s, d, o[0], o[1]);
    it->first = first;
    it->last = last;
    it->midlen = 0;
    return KD_OK;
}

/* 1 = entry decoded, 0 = end of bucket, negative = corrupt or I/O error. */
KD_FN int kd_iter_next(kd_iter *it, kd_entry *e)
{
    kd_u8 b0, b1, c, shared, n, i;
    int r, ext;
    if (kd_stream_done(&it->s))
        return 0;
    if ((r = kd_sget(&it->s, &b0)) || (r = kd_sget(&it->s, &b1)))
        return r;
    if ((ext = kd_read_flags(&it->s, b1, e)) < 0)
        return ext;
    shared = b0 >> 4;
    n = (kd_u8)((b0 & 15u) + ((ext & 0x20) ? 16u : 0u));
    if (shared > it->midlen || shared + n > KD_MAX_LEN - 2u)
        return KD_E_FORMAT;
    for (i = 0; i < n; i++) {
        if ((r = kd_sget(&it->s, &c)))
            return r;
        if (c >= 26u)
            return KD_E_FORMAT;
        it->mid[shared + i] = (char)('a' + c);
    }
    it->midlen = (kd_u8)(shared + n);
    if (ext & 1) {
        if (it->midlen || it->first != it->last)
            return KD_E_FORMAT;
        e->key[0] = it->first;
        e->len = 1;
    } else {
        e->key[0] = it->first;
        for (i = 0; i < it->midlen; i++)
            e->key[1 + i] = it->mid[i];
        e->key[1 + it->midlen] = it->last;
        e->len = (kd_u8)(it->midlen + 2u);
    }
    e->key[e->len] = 0;
    if ((r = kd_read_patches(&it->s, e)))
        return r;
    return 1;
}

/* Insert e into out[0..*n) keeping rank descending; equal ranks keep arrival order. */
KD_FN void kd_collect(kd_entry *out, int max, int *n, const kd_entry *e)
{
    int i = *n < max ? *n : max - 1;
    if (max <= 0 || (*n >= max && out[max - 1].rank >= e->rank))
        return;
    while (i > 0 && out[i - 1].rank < e->rank) {
        out[i] = out[i - 1];
        i--;
    }
    out[i] = *e;
    if (*n < max)
        (*n)++;
}

KD_FN int kd_key_len(const char *key, int lo, int hi)
{
    int n = 0;
    while (key[n]) {
        if (key[n] < lo || key[n] > hi || n >= (int)KD_MAX_LEN)
            return 0;
        n++;
    }
    return n;
}

/* All spellings of a folded key ("nao" -> "não", "nao"...), best rank first. Returns how many were
 * stored in out (at most max), 0 for an unknown or invalid key, or a negative code on corruption. */
KD_FN int kd_lookup(const kd_dict *d, const char *key, kd_entry *out, int max)
{
    int len = kd_key_len(key, 'a', 'z'), tier, n = 0, r, i;
    kd_iter it;
    kd_entry e;
    if (!len)
        return 0;
    for (tier = 0; tier < 2; tier++) {
        if ((r = kd_iter_init(&it, d, tier, key[0], key[len - 1])))
            return r;
        while ((r = kd_iter_next(&it, &e)) == 1) {
            int cmp = 0;
            /* entries are sorted by (middle, length): stop once past the key */
            for (i = 1; !cmp && i < e.len - 1 && i < len - 1; i++)
                cmp = e.key[i] - key[i];
            if (!cmp)
                cmp = e.len - len;
            if (cmp > 0)
                break;
            if (!cmp)
                kd_collect(out, max, &n, &e);
        }
        if (r < 0)
            return r;
    }
    return n;
}

/* Write the real spelling of e as NUL-terminated UTF-8. Returns its byte length, or -1. */
KD_FN int kd_restore(const kd_entry *e, char *out, int cap)
{
    int i, j, o = 0;
    for (i = 0; i < e->len; i++) {
        kd_u32 cp = (kd_u32)(kd_u8)e->key[i];
        int up = (e->flags & KD_F_CAPS) || ((e->flags & KD_F_NAME) && i == 0);
        for (j = 0; j < e->np; j++) {
            if ((e->patch[j] >> 3) != i)
                continue;
            if ((e->patch[j] & 7u) == KD_MARK_UPPER)
                up = 1;
            else if (!(cp = kd_accent_cp(e->key[i], e->patch[j] & 7u)))
                return -1;
        }
        if (up)
            cp -= 0x20u;   /* a-z -> A-Z, U+00E0..U+00FA -> U+00C0..U+00DA */
        if (cp < 0x80u) {
            if (o + 2 > cap)
                return -1;
            out[o++] = (char)cp;
        } else {
            if (o + 3 > cap)
                return -1;
            out[o++] = (char)(0xc0u | (cp >> 6));
            out[o++] = (char)(0x80u | (cp & 0x3fu));
        }
    }
    if (o + 1 > cap)
        return -1;
    out[o] = 0;
    return o;
}

static const char kd_t9_first[10] = { 0, 0, 'a', 'd', 'g', 'j', 'm', 'p', 't', 'w' };
static const kd_u8 kd_t9_count[10] = { 0, 0, 3, 3, 3, 3, 3, 4, 3, 4 };

/* Words typed with the digit string digits ("626" -> "não", "mão"...), best rank first. With prefix
 * set, also words whose digits only start with it. Returns the count stored, or a negative code. */
KD_FN int kd_t9_lookup(const kd_dict *d, const char *digits, int prefix, kd_entry *out, int max)
{
    int len = kd_key_len(digits, '2', '9'), n = 0, r;
    kd_u32 b, blo, bhi, o[2];
    kd_entry e;
    if (!len)
        return 0;
    blo = (kd_u32)(digits[0] - '2') * 9u;
    if (len > 1)
        blo += (kd_u32)(digits[1] - '1');
    bhi = (len == 1 && prefix) ? blo + 8u : blo;
    for (b = blo; b <= bhi; b++) {
        kd_stream s;
        kd_u8 dg[KD_MAX_LEN], dl = 0;
        if ((r = kd_read_u32s(d, d->h[KD_H_T9] + 4u * b, o, 2u)))
            return r;
        kd_stream_init(&s, d, o[0], o[1]);
        while (!kd_stream_done(&s)) {
            kd_u8 b0, b1, c = 0, shared, nn, i, L;
            int ext, match = 1;
            if ((r = kd_sget(&s, &b0)) || (r = kd_sget(&s, &b1)))
                return r;
            if ((ext = kd_read_flags(&s, b1, &e)) < 0)
                return ext;
            shared = b0 >> 4;
            nn = (kd_u8)((b0 & 15u) + ((ext & 0x20) ? 16u : 0u));
            L = (kd_u8)(shared + nn);
            if ((ext & 1) || shared > dl || L == 0 || L > KD_MAX_LEN)
                return KD_E_FORMAT;
            for (i = 0; i < nn; i++) {
                kd_u8 v;
                if (!(i & 1u) && (r = kd_sget(&s, &c)))
                    return r;
                v = (i & 1u) ? (kd_u8)(c >> 4) : (kd_u8)(c & 15u);
                if (v < 2u || v > 9u || ((i & 1u) == 0 && i + 1u == nn && (c >> 4)))
                    return KD_E_FORMAT;
                dg[shared + i] = v;
            }
            dl = L;
            for (i = 0; i < L; i++) {
                kd_u8 sel;
                if (!(i & 3u) && (r = kd_sget(&s, &c)))
                    return r;
                sel = (kd_u8)((c >> (2u * (i & 3u))) & 3u);
                if (sel >= kd_t9_count[dg[i]])
                    return KD_E_FORMAT;
                e.key[i] = (char)(kd_t9_first[dg[i]] + sel);
            }
            e.key[L] = 0;
            e.len = L;
            if ((r = kd_read_patches(&s, &e)))
                return r;
            if (L < len || (!prefix && L != len))
                match = 0;
            for (i = 0; match && i < len; i++)
                match = dg[i] == (kd_u8)(digits[i] - '0');
            if (match)
                kd_collect(out, max, &n, &e);
        }
    }
    return n;
}

/* Next-word suggestions after the folded word prev ("bom" -> "dia"...), best first. Returns the count
 * stored (rank holds KD_PAIR_FOLLOWERS - position), 0 when prev has no record, or a negative code. */
KD_FN int kd_pairs(const kd_dict *d, const char *prev, kd_entry *out, int max)
{
    int plen = kd_key_len(prev, 'a', 'z'), r, n = 0;
    kd_u32 rec;
    kd_stream s;
    if (!plen)
        return 0;
    kd_stream_init(&s, d, d->h[KD_H_PAIRS], d->h[KD_H_PAIRS] + d->h[KD_H_PAIRS_LEN]);
    for (rec = 0; rec < d->h[KD_H_PAIRS_N]; rec++) {
        kd_u8 l, cnt, c, i, k, f;
        int same;
        if ((r = kd_sget(&s, &l)))
            return r;
        if (l == 0 || l > KD_MAX_LEN)
            return KD_E_FORMAT;
        same = l == plen;
        for (i = 0; i < l; i++) {
            if ((r = kd_sget(&s, &c)))
                return r;
            if (c < 'a' || c > 'z')
                return KD_E_FORMAT;
            if (same && c != (kd_u8)prev[i])
                same = 0;
        }
        if ((r = kd_sget(&s, &cnt)))
            return r;
        if (cnt == 0 || cnt > KD_PAIR_FOLLOWERS)
            return KD_E_FORMAT;
        for (k = 0; k < cnt; k++) {
            kd_entry e;
            if ((r = kd_sget(&s, &l)) || (r = kd_sget(&s, &f)))
                return r;
            if (l == 0 || l > KD_MAX_LEN || (f & 0xe0u) || (f & 3u) == 3u)
                return KD_E_FORMAT;
            e.len = l;
            e.flags = (kd_u8)(f & 3u);
            e.np = (kd_u8)((f >> 2) & 7u);
            e.rank = (kd_u8)(KD_PAIR_FOLLOWERS - k);
            for (i = 0; i < l; i++) {
                if ((r = kd_sget(&s, &c)))
                    return r;
                if (c < 'a' || c > 'z')
                    return KD_E_FORMAT;
                e.key[i] = (char)c;
            }
            e.key[l] = 0;
            if ((r = kd_read_patches(&s, &e)))
                return r;
            if (same && n < max)
                out[n++] = e;
        }
        if (same)
            return n;
    }
    return 0;
}

#endif
