/* Host test of the reply keyboard contract: /user/kbd.cfg parsing (kbd_config.h) and the text, ctx and submit rules (reply_app.h). */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../kbd_config.h"
#include "../reply_app.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static unsigned crc32(const unsigned char *p, unsigned n) {          /* IEEE, as zlib.crc32 and the Hub's crc32_update(0, ...) */
    unsigned c = 0xffffffffu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1; }
    return ~c;
}
static void put32(unsigned char *b, unsigned v) { b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
static void make(unsigned char *b, unsigned slot, unsigned hcrc) {
    memset(b, 0, 17); put32(b, KBD_CFG_MAGIC); b[4] = (unsigned char)slot; put32(b + 8, hcrc); put32(b + 12, crc32(b, 12));
}
static int parse(const unsigned char *b, unsigned n, unsigned *h) { return kbd_cfg_parse(b, n, crc32(b, 12), h); }

static int calls; static const char *got_text; static unsigned got_len;
static int fake_submit(ReplyCtx *c, const char *t, unsigned n) { (void)c; calls++; got_text = t; got_len = n; return REPLY_OK; }

int main(void) {
    unsigned char b[17]; unsigned h = 0;
    /* kbd.cfg */
    CHECK(crc32((const unsigned char *)"123456789", 9) == 0xcbf43926u);
    make(b, 3, 0xdeadbeefu); CHECK(!memcmp(b, "KBD1", 4));
    CHECK(parse(b, 16, &h) == 3 && h == 0xdeadbeefu);
    make(b, 15, 1); CHECK(parse(b, 16, &h) == 15 && h == 1);
    make(b, 0, 0); CHECK(parse(b, 16, &h) == 0 && h == 0);
    make(b, 3, 7); CHECK(parse(b, 15, &h) == -1); CHECK(parse(b, 17, &h) == -1); CHECK(parse(b, 0, &h) == -1);
    make(b, 3, 7); b[0] = 'X'; put32(b + 12, crc32(b, 12)); CHECK(parse(b, 16, &h) == -1);              /* bad magic, good sum */
    make(b, 16, 7); CHECK(parse(b, 16, &h) == -1);                                                     /* slot out of range */
    make(b, 3, 7); b[6] = 1; put32(b + 12, crc32(b, 12)); CHECK(parse(b, 16, &h) == -1);               /* nonzero pad */
    make(b, 3, 7); b[12] ^= 1; CHECK(parse(b, 16, &h) == -1);                                          /* bad CRC */
    make(b, 3, 7); b[9] ^= 1; CHECK(parse(b, 16, &h) == -1);                                           /* header CRC altered after the sum */
    h = 0x55; make(b, 3, 7); b[12] ^= 1; parse(b, 16, &h); CHECK(h == 0x55);                           /* *hcrc untouched on failure */

    /* text */
    {
        char s[128]; memset(s, 'a', sizeof s);
        CHECK(!reply_text_ok(s, 0, REPLY_MAX_LEN)); CHECK(!reply_text_ok(0, 1, REPLY_MAX_LEN));
        CHECK(reply_text_ok(s, 1, REPLY_MAX_LEN)); CHECK(reply_text_ok(s, 100, REPLY_MAX_LEN)); CHECK(!reply_text_ok(s, 101, REPLY_MAX_LEN));
        CHECK(reply_text_ok("ok", 2, REPLY_MAX_LEN));
        CHECK(reply_text_ok("\xc3\xa9", 2, 100));                       /* e acute */
        CHECK(reply_text_ok("\xe2\x82\xac", 3, 100));                   /* euro sign */
        CHECK(reply_text_ok("\xf0\x9f\x98\x80", 4, 100));               /* U+1F600 */
        CHECK(reply_text_ok("\xf4\x8f\xbf\xbf", 4, 100));               /* U+10FFFF */
        CHECK(reply_text_ok("\xed\x9f\xbf", 3, 100));                   /* U+D7FF */
        CHECK(!reply_text_ok("\xf4\x90\x80\x80", 4, 100));              /* above U+10FFFF */
        CHECK(!reply_text_ok("\xc0\xaf", 2, 100)); CHECK(!reply_text_ok("\xc1\xbf", 2, 100));   /* overlong 2 */
        CHECK(!reply_text_ok("\xe0\x80\xaf", 3, 100));                  /* overlong 3 */
        CHECK(!reply_text_ok("\xf0\x80\x80\xaf", 4, 100));              /* overlong 4 */
        CHECK(!reply_text_ok("\xed\xa0\x80", 3, 100)); CHECK(!reply_text_ok("\xed\xbf\xbf", 3, 100));   /* surrogates */
        CHECK(!reply_text_ok("\xc3", 1, 100)); CHECK(!reply_text_ok("a\xe2\x82", 3, 100));     /* truncated */
        CHECK(!reply_text_ok("\x80", 1, 100)); CHECK(!reply_text_ok("\xc3\x28", 2, 100));      /* stray continuation, bad continuation */
        CHECK(!reply_text_ok("\xf5\x80\x80\x80", 4, 100)); CHECK(!reply_text_ok("\xff", 1, 100));
        CHECK(!reply_text_ok("a\0b", 3, 100));                          /* NUL */
        memset(s, 0, sizeof s); for (int i = 0; i < 25; i++) memcpy(s + i * 4, "\xf0\x9f\x98\x80", 4);
        CHECK(reply_text_ok(s, 100, 100)); CHECK(!reply_text_ok(s, 99, 100));                  /* 100 bytes of 4-byte chars; a cut one fails */
    }

    /* ctx and submit */
    {
        ReplyCtx c = {REPLY_CTX_MAGIC, REPLY_ABI, REPLY_MAX_LEN, fake_submit};
        struct { unsigned char pad[0x10]; uintptr_t ud; } scr;
        CHECK(reply_ctx_ok(&c)); CHECK(!reply_ctx_ok(0));
        CHECK(reply_submit(0, "ok", 2) == REPLY_E_NOCTX && calls == 0);
        CHECK(reply_submit(&c, "ok", 2) == REPLY_OK && calls == 1 && got_len == 2 && !memcmp(got_text, "ok", 2));
        c.magic ^= 1; CHECK(!reply_ctx_ok(&c) && reply_submit(&c, "ok", 2) == REPLY_E_NOCTX && calls == 1); c.magic ^= 1;
        c.abi = 2; CHECK(!reply_ctx_ok(&c)); c.abi = REPLY_ABI;
        c.submit = 0; CHECK(!reply_ctx_ok(&c) && reply_submit(&c, "ok", 2) == REPLY_E_NOCTX); c.submit = fake_submit;
        /* reply_ctx only follows aligned addresses in 0x20000000..0x3fffffff: on the host the test object is elsewhere, so only the refusals are checked */
        scr.ud = 0; CHECK(reply_ctx(&scr) == 0);
        scr.ud = 0x454c4954u; CHECK(reply_ctx(&scr) == 0);               /* TILE_HOST_MARK */
        scr.ud = 0x40000000u; CHECK(reply_ctx(&scr) == 0);
        scr.ud = 0x1fffffffu; CHECK(reply_ctx(&scr) == 0);
    }
    if (fails) { printf("reply_test: %d failures\n", fails); return 1; }
    printf("reply_test: ok\n");
    return 0;
}
