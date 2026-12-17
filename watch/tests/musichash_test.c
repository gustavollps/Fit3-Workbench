/* Batch hash request/result codec, queue and cross-language fixture.
   The fixture (line 1 request, line 2 result, hex) is also decoded by
   android/app/src/test/java/dev/fit3/home/MusicHashVerifyTest.kt.
   Regenerate after an intended format change: musichash_test tests/musichash_interop.hex --write */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../musichash.h"

typedef struct { const uint8_t *data; unsigned n, at, closes, size_fail, grow; } Fake;
static int f_size(void *p, uint32_t *n) { Fake *f = p; if (f->size_fail) return 0; *n = f->n + (f->grow && f->at == f->n); return 1; }
static int f_read(void *p, uint8_t *out, unsigned n) {
    Fake *f = p; if (n > f->n - f->at) n = f->n - f->at;
    memcpy(out, f->data + f->at, n); f->at += n; return (int)n;
}
static int f_close(void *p) { Fake *f = p; ++f->closes; return 0; }
static const uint8_t TOKEN[8] = {0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88};
static const uint8_t SLOTS[5] = {3, 0, 254, 17, 9};
static uint8_t pattern[5000];

static void reseal_req(uint8_t *p, unsigned n) { mh_put32(p + n - 4u, mh_crc(p, n - 4u)); }
static void put_hex(FILE *f, const uint8_t *p, unsigned n) { unsigned i; for (i = 0; i < n; i++) fprintf(f, "%02x", p[i]); fputc('\n', f); }
static unsigned get_hex(FILE *f, uint8_t *p, unsigned cap) {
    unsigned n = 0, x; int c;
    while ((c = fgetc(f)) == '\n' || c == '\r') {}
    if (c == EOF) return 0;
    ungetc(c, f);
    while (n < cap && (c = fgetc(f)) != EOF && c != '\n') { ungetc(c, f); if (fscanf(f, "%2x", &x) != 1) break; p[n++] = (uint8_t)x; }
    return n;
}

static void request_cases(uint8_t *req, unsigned n) {
    MhRequest q; uint8_t b[MH_REQ_MAX_BYTES + 8], slots[MH_MAX_SLOTS + 1]; unsigned i, m;
    assert(mh_req_parse(req, n, &q) && q.count == 5 && !memcmp(q.token, TOKEN, 8) && !memcmp(q.slots, SLOTS, 5));
    memcpy(b, req, n); b[0] = 'X'; reseal_req(b, n); assert(!mh_req_parse(b, n, &q));             /* magic */
    memcpy(b, req, n); b[3] = '1'; reseal_req(b, n); assert(!mh_req_parse(b, n, &q));             /* v1 magic */
    memcpy(b, req, n); b[n - 1] ^= 1; assert(!mh_req_parse(b, n, &q));                            /* CRC */
    memcpy(b, req, n); b[6] ^= 1; assert(!mh_req_parse(b, n, &q));                                /* torn token */
    memcpy(b, req, n); b[13] = 1; reseal_req(b, n); assert(!mh_req_parse(b, n, &q));              /* reserved */
    memcpy(b, req, n); b[16 + 4] = 3; reseal_req(b, n); assert(!mh_req_parse(b, n, &q));          /* duplicate */
    memcpy(b, req, n); b[16 + 1] = 255; reseal_req(b, n); assert(!mh_req_parse(b, n, &q));        /* slot 255 */
    assert(!mh_req_parse(req, n - 1, &q));                                                        /* truncated */
    memcpy(b, req, n); b[n] = 0; assert(!mh_req_parse(b, n + 1, &q));                             /* trailing */
    memcpy(b, req, n); b[12] = 4; reseal_req(b, n); assert(!mh_req_parse(b, n, &q));              /* count/length */
    assert(!mh_req_parse(req, 0, &q) && !mh_req_parse(0, n, &q));
    for (i = 0; i <= MH_MAX_SLOTS; i++) slots[i] = (uint8_t)(i * 7u);
    m = mh_req_build(b, sizeof b, TOKEN, slots, MH_MAX_SLOTS); assert(m == MH_REQ_MAX_BYTES && mh_req_parse(b, m, &q) && q.count == MH_MAX_SLOTS);
    assert(!mh_req_build(b, sizeof b, TOKEN, slots, MH_MAX_SLOTS + 1));                           /* over cap */
    /* count 33 hand-built with matching length and CRC still rejects */
    memcpy(b, MH_REQ_MAGIC, 4); memcpy(b + 4, TOKEN, 8); b[12] = 33; b[13] = b[14] = b[15] = 0;
    memcpy(b + 16, slots, 33); m = 16 + 33 + 4; if (m <= sizeof b) { reseal_req(b, m); assert(!mh_req_parse(b, m, &q)); }
    m = mh_req_build(b, sizeof b, TOKEN, 0, 0); assert(m == 20 && mh_req_parse(b, m, &q) && q.count == 0); /* refresh only */
    slots[0] = 255; assert(!mh_req_build(b, sizeof b, TOKEN, slots, 1));
}

static void build_fixture(uint8_t *req, unsigned *req_n, uint8_t *res) {
    MhRequest q; MusicFileVerify v; MusicSha256 s; uint8_t digest[32], scratch[700]; int i;
    Fake f = {pattern, sizeof pattern, 0, 0, 0, 0}; MusicVerifyIo io = {&f, f_size, f_read, f_close};
    *req_n = mh_req_build(req, MH_REQ_MAX_BYTES, TOKEN, SLOTS, 5); assert(*req_n == 16 + 5 + 4);
    assert(mh_req_parse(req, *req_n, &q));
    mh_res_init(res, &q);
    assert(mh_res_valid(res, MH_RES_BYTES, TOKEN) && res[6] == 0);
    /* entry 0 (slot 3): hashed through the real job with a scratch smaller than the file */
    i = mh_next(res); assert(i == 0 && mh_slot(res, 0) == 3);
    memset(&v, 0, sizeof v); assert(mh_hash_begin(&v, &io));
    while (v.state == MV_READING) mv_step(&v, scratch, sizeof scratch);
    assert(f.closes == 1); mh_hash_record(res, 0, &v);
    assert(mh_res_valid(res, MH_RES_BYTES, TOKEN));                                               /* partial result is readable */
    /* entry 1 (slot 0): "abc", known vector */
    assert(mh_next(res) == 1);
    msh_begin(&s, 3); msh_update(&s, (const uint8_t *)"abc", 3); assert(msh_finish(&s, 1, digest));
    assert(digest[0] == 0xba && digest[1] == 0x78 && digest[31] == 0xad);
    mh_mark_done(res, 1, 3, digest);
    assert(mh_next(res) == 2); mh_mark_failed(res, 2);
    assert(mh_next(res) == 3); mh_mark_busy(res, 3);
    assert(mh_next(res) == 4);                                                                    /* entry 4 left PENDING */
    assert(mh_res_valid(res, MH_RES_BYTES, TOKEN) && res[6] == 0);
}

static void queue_cases(const uint8_t *fixture) {
    uint8_t r[MH_RES_BYTES], other[8] = {0}, digest[32] = {1}; MusicFileVerify v; uint8_t scratch[64];
    Fake f = {pattern, 100, 0, 0, 0, 0}; MusicVerifyIo io = {&f, f_size, f_read, f_close};
    memcpy(r, fixture, MH_RES_BYTES);
    assert(!mh_res_valid(r, MH_RES_BYTES, other));                                                /* foreign token */
    assert(mh_res_valid(r, MH_RES_BYTES, 0));
    assert(!mh_res_valid(r, MH_RES_BYTES - 1, TOKEN));                                            /* truncated */
    r[100] ^= 1; assert(!mh_res_valid(r, MH_RES_BYTES, TOKEN)); r[100] ^= 1;                      /* torn */
    r[MH_RES_HEADER + 4 * MH_ENTRY + 1] = 9; mh_seal(r); assert(!mh_res_valid(r, MH_RES_BYTES, TOKEN)); /* bad status */
    memcpy(r, fixture, MH_RES_BYTES); r[MH_RES_HEADER + 1 * MH_ENTRY] = 3; mh_seal(r); assert(!mh_res_valid(r, MH_RES_BYTES, TOKEN)); /* dup */
    memcpy(r, fixture, MH_RES_BYTES); r[MH_RES_HEADER + 6 * MH_ENTRY] = 1; mh_seal(r); assert(!mh_res_valid(r, MH_RES_BYTES, TOKEN)); /* unused nonzero */
    memcpy(r, fixture, MH_RES_BYTES);
    mh_retry_busy(r); assert(mh_next(r) == 3 && mh_res_valid(r, MH_RES_BYTES, TOKEN));
    mh_mark_done(r, 3, 7, digest); assert(mh_next(r) == 4 && r[6] == 0);
    mh_mark_done(r, 4, 9, digest); assert(mh_next(r) == -1 && r[6] == MH_FLAG_COMPLETE && mh_res_valid(r, MH_RES_BYTES, TOKEN));
    mh_mark_failed(r, 40); assert(mh_res_valid(r, MH_RES_BYTES, TOKEN));                           /* out of range ignored */
    /* size failure closes exactly once */
    memset(&v, 0, sizeof v); f.size_fail = 1; assert(!mh_hash_begin(&v, &io) && f.closes == 1);
    /* file grows during the read: FAILED, closed once, recorded as FAILED */
    memset(&v, 0, sizeof v); f.size_fail = 0; f.closes = 0; f.grow = 1;
    assert(mh_hash_begin(&v, &io)); while (v.state == MV_READING) mv_step(&v, scratch, sizeof scratch);
    assert(v.state == MV_FAILED && f.closes == 1);
    mh_retry_busy(r); mh_set(r, 0, MH_PENDING, 0, 0); mh_hash_record(r, 0, &v); assert(mh_entry(r, 0)[1] == MH_FAILED);
    /* cancelled job is BUSY, not FAILED */
    memset(&v, 0, sizeof v); f.at = 0; f.closes = 0; f.grow = 0;
    assert(mh_hash_begin(&v, &io)); mv_step(&v, scratch, sizeof scratch); mv_cancel(&v);
    assert(f.closes == 1); mh_hash_record(r, 0, &v); assert(mh_entry(r, 0)[1] == MH_BUSY && r[6] == 0);
    /* an already-running job refuses a new handle and closes it */
    memset(&v, 0, sizeof v); f.at = 0; f.closes = 0; assert(mh_hash_begin(&v, &io));
    { Fake g = {pattern, 10, 0, 0, 0, 0}; MusicVerifyIo gio = {&g, f_size, f_read, f_close}; assert(!mh_hash_begin(&v, &gio) && g.closes == 1); }
    mv_cancel(&v);
}

/* engine cadence: slow unless a new token opened the window; the window ends on its own */
static void policy_cases(void) {
    uint32_t t0 = 0xfffff000u; /* across the tick wrap */
    assert(mh_poll_ms(t0, 0, 0) == MRF_POLL_MS && !mh_poll_due(t0 + MRF_POLL_MS - 1u, t0, 0, 0) && mh_poll_due(t0 + MRF_POLL_MS, t0, 0, 0));
    assert(mh_fast_active(t0 + 5u, 1, t0) && mh_poll_ms(t0 + 5u, 1, t0) == MH_FAST_POLL_MS);
    assert(!mh_poll_due(t0 + MH_FAST_POLL_MS - 1u, t0, 1, t0) && mh_poll_due(t0 + MH_FAST_POLL_MS, t0, 1, t0));
    assert(mh_fast_active(t0 + MH_FAST_WINDOW_MS - 1u, 1, t0) && !mh_fast_active(t0 + MH_FAST_WINDOW_MS, 1, t0));
    assert(mh_poll_ms(t0 + MH_FAST_WINDOW_MS, 1, t0) == MRF_POLL_MS);
    /* polls in a whole window: bounded, and none extra without a token */
    { uint32_t now, polled = t0, n = 0; for (now = t0; now - t0 < MH_FAST_WINDOW_MS; now += 100u) if (mh_poll_due(now, polled, 1, t0)) { polled = now; n++; }
      assert(n == MH_FAST_WINDOW_MS / MH_FAST_POLL_MS - 1u); polled = t0; n = 0;
      for (now = t0; now - t0 < MH_FAST_WINDOW_MS; now += 100u) if (mh_poll_due(now, polled, 0, 0)) { polled = now; n++; }
      assert(n == MH_FAST_WINDOW_MS / MRF_POLL_MS - 1u); }
}
static void classify_cases(const uint8_t *req, unsigned n) {
    uint8_t seen1[MRF_BYTES] = {0}, seen2[8] = {0}, m1[MRF_BYTES + 1] = {'M','R','F','1',1,2,3,4,5,6,7,8}; MhRequest q;
    assert(mh_classify(m1, MRF_BYTES, seen1, seen2, &q) == MH_REQ_MRF1);
    memcpy(seen1, m1, MRF_BYTES); assert(mh_classify(m1, MRF_BYTES, seen1, seen2, &q) == MH_REQ_NONE);   /* seen */
    assert(mh_classify(m1, MRF_BYTES + 1, seen1 + 1, seen2, &q) == MH_REQ_NONE);                           /* MRF1 must be exactly 12 B */
    assert(mh_classify(req, n, seen1, seen2, &q) == MH_REQ_MRF2 && q.count == 5);
    memcpy(seen2, q.token, 8); assert(mh_classify(req, n, seen1, seen2, &q) == MH_REQ_NONE);             /* same token: once */
    assert(mh_classify(req, n - 1, seen1, (const uint8_t *)"\0\0\0\0\0\0\0\0", &q) == MH_REQ_NONE);      /* torn */
}
static void carry_cases(void) {
    uint8_t a[MH_RES_BYTES], b[MH_RES_BYTES], tok[8] = {9,9,9,9,0,0,0,1}, d[32]; MhRequest q; unsigned i;
    for (i = 0; i < 32; i++) d[i] = (uint8_t)(i + 1);
    memcpy(q.token, tok, 8); q.count = 2; q.slots[0] = 5; q.slots[1] = 6;
    mh_res_init(a, &q); mh_mark_done(a, 0, 1234, d); mh_mark_failed(a, 1);
    tok[7] = 2; memcpy(q.token, tok, 8); q.count = 3; q.slots[0] = 7; q.slots[1] = 6; q.slots[2] = 5;   /* same batch, cumulative, new order */
    mh_res_init(b, &q); assert(mh_res_carry(b, a) == 1);                                                  /* DONE only: FAILED is retried */
    assert(mh_entry(b, 2)[1] == MH_DONE && mh_u32(mh_entry(b, 2) + 4) == 1234 && !memcmp(mh_entry(b, 2) + 8, d, 32));
    assert(mh_entry(b, 1)[1] == MH_PENDING && mh_next(b) == 0 && mh_res_valid(b, MH_RES_BYTES, tok));
    assert(mh_find(b, 6) == 1 && mh_find(b, 8) == -1);
    tok[0] = 1; memcpy(q.token, tok, 8); mh_res_init(b, &q); assert(mh_res_carry(b, a) == 0 && mh_next(b) == 0); /* other batch */
    mh_busy_all(b); assert(mh_next(b) == -1 && b[6] == 0 && mh_entry(b, 0)[1] == MH_BUSY && mh_res_valid(b, MH_RES_BYTES, tok));
}

int main(int argc, char **argv) {
    uint8_t req[MH_REQ_MAX_BYTES], res[MH_RES_BYTES], want[MH_RES_BYTES + 1]; unsigned req_n, i, n; FILE *f;
    for (i = 0; i < sizeof pattern; i++) pattern[i] = (uint8_t)(i * 37u + 11u);
    assert(MH_RES_BYTES == 1300u && MH_REQ_MAX_BYTES == 52u);
    build_fixture(req, &req_n, res);
    request_cases(req, req_n);
    queue_cases(res);
    policy_cases(); classify_cases(req, req_n); carry_cases();
    if (argc == 3 && !strcmp(argv[2], "--write")) {
        assert((f = fopen(argv[1], "w")) != NULL); put_hex(f, req, req_n); put_hex(f, res, MH_RES_BYTES); fclose(f);
        printf("wrote %s\n", argv[1]);
    }
    assert(argc >= 2 && (f = fopen(argv[1], "r")) != NULL);
    n = get_hex(f, want, sizeof want); assert(n == req_n && !memcmp(want, req, n));
    n = get_hex(f, want, sizeof want); assert(n == MH_RES_BYTES && !memcmp(want, res, n));
    fclose(f);
    puts("Music hash request/result codec, queue and interop fixture OK");
    return 0;
}
