#include <assert.h>
#include <stdint.h>
#include <string.h>
static void race(void);
#define CN_BARRIER() race()                              /* lets a test write while a read is in progress */
#include "../callname.h"

static CnBox box;
static int race_at, barriers, race_kind;
static void race(void) {
    if (!race_at || ++barriers != race_at) return;
    race_at = 0;
    if (race_kind == 0) cn_store(&box, CN_MAGIC, "Other", box.tick + 1);       /* a whole write during the copy */
    else box.magic = 0;                                             /* a write that has only started */
}

/* base64url without padding, as the phone sends it */
static const char *b64(const void *data, int n) {
    static char out[200];
    const char *a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const unsigned char *p = data; int i, k = 0; uint32_t acc = 0; int bits = 0;
    for (i = 0; i < n; i++) { acc = acc << 8 | p[i]; bits += 8; while (bits >= 6) { bits -= 6; out[k++] = a[acc >> bits & 63]; } }
    if (bits) out[k++] = a[acc << (6 - bits) & 63];
    out[k] = 0; return out;
}
static int dec(const void *data, int n) { char out[60]; return cn_decode(b64(data, n), out); }

int main(void) {
    char out[60], name[100]; int n, i;
    assert(cn_path("/user/cn/") == CN_MAGIC && cn_path("/user/cn/QW5h") == CN_MAGIC);
    assert(cn_path("/user/cp/") == CN_MAGIC_PHONE && cn_path("/user/cp/QW5h") == CN_MAGIC_PHONE);
    assert(!cn_path("/user/cp") && !cn_path("/user/cpx/a") && !cn_path("/user/cq/a"));
    assert(!cn_path("/user/cn") && !cn_path("/user/c") && !cn_path("") && !cn_path("/user/cnx/a") && !cn_path("/user/tilecap/"));

    assert(cn_decode("", out) == 0);
    assert(cn_decode(b64("Ana Souza", 9), out) == 1 && !strcmp(out, "Ana Souza"));
    for (n = 1; n <= CN_NAME_MAX; n++) {                  /* every length, so every remainder */
        for (i = 0; i < n; i++) name[i] = 'a' + i % 26;
        assert(cn_decode(b64(name, n), out) == 1 && (int)strlen(out) == n && !memcmp(out, name, n));
    }
    memset(name, 'x', sizeof name);
    assert(strlen(b64(name, 59)) == CN_B64_MAX);
    assert(dec(name, 60) == -1 && dec(name, 80) == -1);
    assert(dec("Jo\xc3\xa3o \xe4\xb8\xad \xf0\x9f\x98\x80", 14) == 1);
    assert(dec("Ana\xc3", 4) == -1 && dec("\xf0\x9f\x98", 3) == -1);      /* split character */
    assert(dec("\x80", 1) == -1 && dec("\xc0\xaf", 2) == -1 && dec("\xe0\x80\xaf", 3) == -1);
    assert(dec("\xed\xa0\x80", 3) == -1 && dec("\xf4\x90\x80\x80", 4) == -1 && dec("\xff", 1) == -1);
    assert(dec("a\nb", 3) == -1 && dec("a\0b", 3) == -1 && dec("\x7f", 1) == -1 && dec("\x1b", 1) == -1 && dec("\xc2\x85", 2) == -1);
    assert(cn_decode("QW5h=", out) == -1 && cn_decode("QW 5", out) == -1 && cn_decode("QW+/", out) == -1);
    assert(cn_decode("A", out) == -1 && cn_decode("QUFBQ", out) == -1);   /* length 1 mod 4 */
    assert(cn_decode("QR", out) == -1);                                    /* unused bits set */

    assert(cn_unknown("", 32) && cn_unknown("Unknown", 32) && cn_unknown("Unknown", 128));
    assert(!cn_unknown("Unknown caller", 32) && !cn_unknown("unknown", 32) && !cn_unknown("Ana", 32) && !cn_unknown("+55", 32));
    assert(!cn_unknown("Unknown", 7));                    /* not terminated inside the field */

    assert(cn_numeric("+55 (11) 99999-0000", 128) && cn_numeric("190", 128) && !cn_numeric("", 128) && !cn_numeric("+", 128) && !cn_numeric("Ana 2", 128));
    assert(!cn_numeric("123", 3));                        /* not terminated inside the field */
    assert(cn_wanted("", 128, "", 32) == CN_MAGIC && cn_wanted("Unknown", 128, "Unknown", 32) == CN_MAGIC);
    assert(cn_wanted("", 128, "+55", 32) == CN_MAGIC_PHONE && cn_wanted("Unknown", 128, "+5511", 32) == CN_MAGIC_PHONE && cn_wanted("+5511", 128, "", 32) == CN_MAGIC_PHONE);
    assert(!cn_wanted("Ana", 128, "", 32) && !cn_wanted("Ana", 128, "+5511", 32));

    assert(!cn_read(&box, CN_MAGIC, 100000, 100000, out));          /* reset-zeroed */
    cn_store(&box, CN_MAGIC_PHONE, "Ana", 100000);        /* a name of one kind is not read as the other */
    assert(cn_read(&box, CN_MAGIC_PHONE, 100000, 100000, out) && !cn_read(&box, CN_MAGIC, 100000, 100000, out));
    cn_store(&box, CN_MAGIC, "Ana", 100000); assert(!cn_read(&box, CN_MAGIC_PHONE, 100000, 100000, out));
    cn_store(&box, CN_MAGIC, "Ana", 100000);
    assert(box.magic == CN_MAGIC && box.tick == 100000);
    assert(cn_read(&box, CN_MAGIC, 100000, 100000, out) && !strcmp(out, "Ana"));
    assert(cn_read(&box, CN_MAGIC, 115000, 115001, out));           /* 15 s before the page: still used */
    assert(!cn_read(&box, CN_MAGIC, 115001, 115002, out));          /* older: not */
    assert(cn_read(&box, CN_MAGIC, 90000, 159999, out));            /* sent after the page opened */
    assert(!cn_read(&box, CN_MAGIC, 90000, 160000, out));           /* 60 s old */
    assert(!cn_read(&box, CN_MAGIC, 90000, 99999, out));            /* stamped after `now` */
    cn_clear(&box); assert(!cn_read(&box, CN_MAGIC, 100000, 100000, out));
    cn_store(&box, CN_MAGIC, "Ana", UINT32_MAX - 10);               /* tick wrap */
    assert(cn_read(&box, CN_MAGIC, 5, 6, out) && !strcmp(out, "Ana"));
    memset(name, 'y', sizeof name); name[99] = 0;
    cn_store(&box, CN_MAGIC, name, 1); assert(box.name[59] == 0 && cn_read(&box, CN_MAGIC, 1, 2, out) && strlen(out) == 59);
    cn_store(&box, CN_MAGIC, "Bo", 2); for (i = 2; i < 60; i++) assert(!box.name[i]);
    for (i = 0; i < 60; i++) box.name[i] = 'z';           /* garbage without a NUL stays bounded */
    assert(cn_read(&box, CN_MAGIC, 2, 3, out) && strlen(out) == 59);

    for (race_kind = 0; race_kind < 2; race_kind++) {     /* a write between the two checks discards the copy */
        cn_store(&box, CN_MAGIC, "Ana", 1000); barriers = 0; race_at = 2;
        assert(!cn_read(&box, CN_MAGIC, 1000, 1001, out));
    }
    cn_store(&box, CN_MAGIC, "Ana", 1000); race_kind = 0; barriers = 0; race_at = 1;
    assert(!cn_read(&box, CN_MAGIC, 1000, 1001, out));
    assert(cn_read(&box, CN_MAGIC, 1000, 1002, out) && !strcmp(out, "Other"));      /* the retry gets the new name */
    return 0;
}
