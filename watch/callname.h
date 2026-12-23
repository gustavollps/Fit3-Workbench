#ifndef FIT3_CALLNAME_H
#define FIT3_CALLNAME_H
/* Caller name on the ringing page (watch/call_name.c, docs/band-data-paths.md). Pure logic, host-tested by watch/tests/callname_test.c.
   The phone reads "/user/cn/<base64url of the UTF-8 name, no padding>" for an app call and "/user/cp/<...>" for a phone call (either
   prefix alone clears); nothing is opened or created. The kind keeps a name of one sort of call off a page of the other sort.
   The mailbox is reset-zeroed RAM: the flash words CN_FLASH.. are the zero tail of the .data initialiser (docs/firmware-map.md);
   watch/build_tile_package.py asserts they are zero. */
#include <stdint.h>

#define CN_PREFIX "/user/cn/"
#define CN_PREFIX_LEN 9
#define CN_NAME_MAX 59                                   /* bytes of UTF-8 */
#define CN_B64_MAX 79                                    /* base64url characters of CN_NAME_MAX bytes */
#define CN_MAGIC 0x314d4e43u                             /* "CNM1": the name of an app call */
#define CN_MAGIC_PHONE 0x31504e43u                       /* "CNP1": the name of a phone call */
#define CN_FLASH 0x2c3af8b0u
#define CN_ADDR 0x200f6b94u
#define CN_LEAD_MS 15000u                                /* a name this much older than the page is still used */
#define CN_TTL_MS 60000u                                 /* and no name older than this */

typedef struct { volatile uint32_t magic, tick; volatile char name[CN_NAME_MAX + 1]; } CnBox;
typedef char cn_box_size_check[sizeof(CnBox) == 68 ? 1 : -1];
typedef char cn_box_addr_check[CN_FLASH - 0x0c2b8d1cu == CN_ADDR ? 1 : -1];

#ifndef CN_BARRIER
#define CN_BARRIER() __asm__ volatile("" ::: "memory")   /* one core: ordering against the other RTOS thread */
#endif

/* byte by byte, stopping at the first difference: a short path is not read past its NUL */
static __attribute__((unused)) uint32_t cn_path(const char *path) {      /* the magic of the kind, 0 = another path */
    const char *p = CN_PREFIX; int i, phone = 0;
    for (i = 0; i < CN_PREFIX_LEN; i++) {
        if (i == 7 && path[i] == 'p') { phone = 1; continue; }
        if (path[i] != p[i]) return 0;
    }
    return phone ? CN_MAGIC_PHONE : CN_MAGIC;
}
static int cn_b64(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '-' ? 62 : c == '_' ? 63 : -1;
}
/* well formed UTF-8 (no overlong form, surrogate or value past U+10FFFF) without C0, DEL or C1 control characters */
static int cn_text_ok(const unsigned char *s, int n) {
    int i = 0;
    while (i < n) {
        uint32_t c = s[i], min; int more;
        if (c < 0x80) { if (c < 0x20 || c == 0x7f) return 0; i++; continue; }
        if ((c & 0xe0) == 0xc0) { more = 1; min = 0x80; c &= 0x1f; }
        else if ((c & 0xf0) == 0xe0) { more = 2; min = 0x800; c &= 0x0f; }
        else if ((c & 0xf8) == 0xf0) { more = 3; min = 0x10000; c &= 0x07; }
        else return 0;
        if (i + more >= n) return 0;
        for (i++; more; more--, i++) { if ((s[i] & 0xc0) != 0x80) return 0; c = c << 6 | (s[i] & 0x3f); }
        if (c < min || c < 0xa0 || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) return 0;
    }
    return 1;
}
/* the text after the prefix: 1 = a name in out (NUL terminated), 0 = clear (empty), -1 = malformed (out undefined) */
static __attribute__((unused)) int cn_decode(const char *b64, char out[CN_NAME_MAX + 1]) {
    uint32_t acc = 0; int bits = 0, n = 0, i;
    for (i = 0; b64[i]; i++) {
        int v;
        if (i >= CN_B64_MAX || (v = cn_b64(b64[i])) < 0) return -1;
        acc = (acc << 6 | (uint32_t)v) & 0xfff; bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= CN_NAME_MAX) return -1;
            out[n++] = (char)(acc >> bits);
        }
    }
    if (!i) return 0;
    if ((i & 3) == 1 || (acc & ((1u << bits) - 1u)) || !cn_text_ok((const unsigned char *)out, n)) return -1;
    out[n] = 0;
    return 1;
}
/* a field of the call record that holds no caller: empty, or the literal "Unknown" */
static __attribute__((unused)) int cn_unknown(const char *s, unsigned cap) {
    const char *u = "Unknown"; unsigned i;
    if (!s[0]) return 1;
    for (i = 0; i < cap; i++) { if (s[i] != u[i]) return 0; if (!u[i]) return 1; }
    return 0;
}
/* a name field that only repeats a phone number: digits with the usual separators */
static __attribute__((unused)) int cn_numeric(const char *s, unsigned cap) {
    unsigned i; int digits = 0;
    for (i = 0; i < cap && s[i]; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') digits++;
        else if (c != '+' && c != '-' && c != ' ' && c != '(' && c != ')' && c != '.' && c != '*' && c != '#') return 0;
    }
    return digits && i < cap;
}
/* the kind of sent name a call record may show, 0 = keep the stock label (the record has a real name) */
static __attribute__((unused)) uint32_t cn_wanted(const char *name, unsigned name_cap, const char *number, unsigned number_cap) {
    if (cn_numeric(name, name_cap)) return CN_MAGIC_PHONE;
    if (!cn_unknown(name, name_cap)) return 0;
    return cn_unknown(number, number_cap) ? CN_MAGIC : CN_MAGIC_PHONE;
}
/* writer (the file thread): magic cleared first and set last */
static __attribute__((unused)) void cn_clear(CnBox *m) { m->magic = 0; CN_BARRIER(); }
static __attribute__((unused)) void cn_store(CnBox *m, uint32_t kind, const char *name, uint32_t now) {
    int i, end = 0;
    cn_clear(m);
    for (i = 0; i <= CN_NAME_MAX; i++) { char c = 0; if (!end && i < CN_NAME_MAX) { c = name[i]; end = !c; } m->name[i] = c; }
    m->tick = now;
    CN_BARRIER(); m->magic = kind;
}
static __attribute__((unused)) int cn_fresh(uint32_t tick, uint32_t page_start, uint32_t now) {
    return (int32_t)(tick - (page_start - CN_LEAD_MS)) >= 0 && now - tick < CN_TTL_MS;
}
/* reader (the GUI thread), for one kind: copy, then check that the writer did not move; 0 = nothing usable (try again later) */
static __attribute__((unused)) int cn_read(const CnBox *m, uint32_t kind, uint32_t page_start, uint32_t now, char out[CN_NAME_MAX + 1]) {
    uint32_t magic = m->magic, tick = m->tick; int i;
    if (magic != kind || !cn_fresh(tick, page_start, now)) return 0;
    CN_BARRIER();
    for (i = 0; i < CN_NAME_MAX; i++) if (!(out[i] = m->name[i])) break;
    out[i] = 0;
    CN_BARRIER();
    if (m->magic != kind || m->tick != tick) return 0;
    return out[0] != 0;
}
#endif
