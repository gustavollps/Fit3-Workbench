/* Host tests of watch/musicsvc.h (resident player ABI, command queue, stock key decoding, B.W decoding, .f3x self-load check)
   and of the PROTO_MUSIC frames of watch/player.h read the way the stock handlers 0x2c114f40 / 0x2c114a6c parse them (static analysis). */
#pragma GCC diagnostic ignored "-Wunused-function"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "../musicsvc.h"
#include "../player.h"
#include "../musicpage.h"
#include "../mqueue.h"
#include "../sbc_file.h"

static void test_queue(void) {
    MsvQueue q; unsigned op, arg, i;
    memset(&q, 0, sizeof q);
    assert(!msvq_pop(&q, &op, &arg));
    for (i = 0; i < MSV_Q; i++) assert(msvq_push(&q, MO_NEXT, i));
    assert(!msvq_push(&q, MO_PREV, 99));                       /* full: dropped, not overwritten */
    for (i = 0; i < MSV_Q; i++) { assert(msvq_pop(&q, &op, &arg)); assert(op == MO_NEXT && arg == i); }
    assert(!msvq_pop(&q, &op, &arg));
    q.wr = q.rd = 0xfffffffeu;                                 /* index wrap */
    assert(msvq_push(&q, MO_SELECT, 7) && msvq_push(&q, MO_MODE, 0) && msvq_push(&q, MO_PLAY_PAUSE, 1));
    assert(msvq_pop(&q, &op, &arg) && op == MO_SELECT && arg == 7);
    assert(msvq_pop(&q, &op, &arg) && op == MO_MODE);
    assert(msvq_pop(&q, &op, &arg) && op == MO_PLAY_PAUSE && arg == 1 && q.rd == 1u);
    q.wr = q.rd + MSV_Q + 5u;                                  /* a corrupt writer index is dropped, never read */
    assert(!msvq_pop(&q, &op, &arg) && q.rd == q.wr);
}

/* the stock volume sender 0x2c114e58 (frame {07,01,t,02,v32}) and the ignored queue / app / skip requests (docs/research/stock-music-volume-queue.md) */
static void test_tx_volume(void) {
    uint8_t up[] = { 7, 1, 2, 2, 1, 0, 0, 0 }, dn[] = { 7, 1, 3, 2, 1, 0, 0, 0 }, abs7[] = { 7, 1, 1, 2, 7, 0, 0, 0 }, abs15[] = { 7, 1, 1, 2, 15, 0, 0, 0 }, abs0[] = { 7, 1, 1, 2, 0, 0, 0, 0 };
    uint8_t big[] = { 7, 1, 1, 2, 0, 1, 0, 0 }, huge[] = { 7, 1, 1, 2, 0xff, 0xff, 0xff, 0xff }, zero_up[] = { 7, 1, 2, 2, 0, 0, 0, 0 }, tag4[] = { 7, 1, 4, 2, 1, 0, 0, 0 };
    uint8_t no_count[] = { 7, 2, 2, 2, 1, 0, 0, 0 }, no_two[] = { 7, 1, 2, 3, 1, 0, 0, 0 }, q9[] = { 9, 1, 11, 'f', 'i', 't', '3', '.', 'p', 'l', 'a', 'y', 'e', 'r' };
    uint8_t skip[] = { 0x10, 1, 1, 'a', 2, 1, '3' };
    unsigned arg = 77, i;
    assert(msv_tx_decode_arg(up, 8, &arg) == MO_VOL_UP && arg == 0);
    assert(msv_tx_decode_arg(dn, 8, &arg) == MO_VOL_DOWN && arg == 0);
    assert(msv_tx_decode_arg(abs7, 8, &arg) == MO_VOL_SET && arg == 47);                   /* 7 of 15 = 46.7 % */
    assert(msv_tx_decode_arg(abs15, 8, &arg) == MO_VOL_SET && arg == 100);
    assert(msv_tx_decode_arg(abs0, 8, &arg) == MO_VOL_SET && arg == 0);
    assert(msv_tx_decode_arg(big, 8, &arg) == MO_VOL_SET && arg == 100);                   /* above the published range: the top, never a wrap */
    assert(msv_tx_decode_arg(huge, 8, &arg) == MO_VOL_SET && arg == 100);
    assert(msv_tx_decode_arg(zero_up, 8, &arg) == MO_NONE && arg == 0);                    /* a step of 0 does nothing */
    assert(msv_tx_decode_arg(tag4, 8, &arg) == MO_NONE);
    assert(msv_tx_decode_arg(up, 7, &arg) == MO_NONE && msv_tx_decode_arg(up, 5, &arg) == MO_NONE && msv_tx_decode_arg(up, 1, &arg) == MO_NONE);   /* short frames */
    assert(msv_tx_decode_arg(no_count, 8, &arg) == MO_NONE && msv_tx_decode_arg(no_two, 8, &arg) == MO_NONE);
    assert(msv_tx_decode_arg(q9, sizeof q9, &arg) == MO_QUEUE);                            /* queue request {09}: the engine answers (mqueue.h) */
    assert(msv_tx_decode_arg(skip, sizeof skip, &arg) == MO_SELECT && arg == 3);            /* skip-to-item {10}: the item id is the track number */
    assert(msv_tx_decode_arg(up, 8, 0) == MO_VOL_UP && msv_tx_decode_arg(0, 8, &arg) == MO_NONE && arg == 0);
    for (i = 0; i <= MSV_STOCK_VOL_MAX; i++) assert(msv_vol_pct_to_stock(msv_vol_stock_to_pct(i)) == i);   /* the two scales round-trip on every stock step */
    assert(msv_vol_stock_to_pct(1) == 7 && msv_vol_pct_to_stock(0) == 0 && msv_vol_pct_to_stock(100) == 15 && msv_vol_pct_to_stock(255) == 15 && msv_vol_pct_to_stock(50) == 8);
    {   /* a stock step lands on the neighbouring stock level after the engine's AVRCP path (bt_vol_set: pct * 127 / 100; avr_pct rounds back), from every level */
        unsigned p;
        for (p = 0; p <= 100u; p++) {
            unsigned s0 = msv_vol_pct_to_stock(p), up = msv_vol_stock_step(p, 1), dn = msv_vol_stock_step(p, 0), vu = up * 127u / 100u, vd = dn * 127u / 100u;
            assert(msv_vol_pct_to_stock((vu * 100u + 63u) / 127u) == (s0 < MSV_STOCK_VOL_MAX ? s0 + 1u : s0));
            assert(msv_vol_pct_to_stock((vd * 100u + 63u) / 127u) == (s0 ? s0 - 1u : 0u));
        }
    }
    {   /* the whole hook path: stock frame -> native queue -> engine command */
        MsvQueue q; unsigned op, a2; memset(&q, 0, sizeof q);
        op = msv_tx_decode_arg(abs7, 8, &arg); assert(msvq_push(&q, op, arg));
        assert(msvq_pop(&q, &op, &a2) && op == MO_VOL_SET && a2 == 47);
    }
}
static void test_tx_decode(void) {
    uint8_t pp[] = { 4, 1, 2, 2, 2 }, rel[] = { 4, 1, 2, 2, 1 }, prev[] = { 4, 1, 3, 2, 2 }, next[] = { 0x44, 1, 4, 2, 2 }, bad[] = { 4, 1, 9, 2, 2 };
    uint8_t st[] = { 1, 1, 1 }, q3[] = { 3 }, q5[] = { 5 }, q6[] = { 6 }, vol[] = { 7, 1, 2, 2, 1, 0, 0, 0 }, app[] = { 8, 1, 3, 'a', 'b', 'c' };
    assert(msv_tx_decode(pp, 5) == MO_PLAY_PAUSE);
    assert(msv_tx_decode(rel, 5) == MO_NONE);                  /* the release of the same key does nothing */
    assert(msv_tx_decode(prev, 5) == MO_PREV && msv_tx_decode(next, 5) == MO_NEXT);   /* the type is the low 6 bits */
    assert(msv_tx_decode(bad, 5) == MO_NONE && msv_tx_decode(pp, 4) == MO_NONE && msv_tx_decode(0, 5) == MO_NONE && msv_tx_decode(pp, 0) == MO_NONE);
    assert(msv_tx_decode(st, 3) == MO_REFRESH && msv_tx_decode(q3, 1) == MO_REFRESH && msv_tx_decode(q5, 1) == MO_REFRESH && msv_tx_decode(q6, 1) == MO_REFRESH);
    assert(msv_tx_decode(vol, 8) == MO_VOL_UP && msv_tx_decode(app, 6) == MO_NONE);   /* {07,01,2,02,1,0,0,0}: one step up */
    test_tx_volume();
}

/* the build-side encoder (toolkit build_package.encode_b), reimplemented for the round trip */
static void enc_bw(uint32_t src, uint32_t dst, uint32_t *h1, uint32_t *h2) {
    int32_t off = (int32_t)(dst - (src + 4u)); uint32_t s = off < 0, imm = (uint32_t)off >> 1, i1 = (imm >> 22) & 1u, i2 = (imm >> 21) & 1u;
    *h1 = 0xf000u | s << 10 | ((imm >> 11) & 0x3ffu);
    *h2 = 0x9000u | (~(i1 ^ s) & 1u) << 13 | (~(i2 ^ s) & 1u) << 11 | (imm & 0x7ffu);
}
static void test_bw(void) {
    uint32_t h1, h2;
    assert(msv_decode_bw(0x2c10ce78u, 0xf7ffu, 0xbea8u) == 0x2c10cbccu);   /* stock tail calls into proto_api_send (main.bin) */
    assert(msv_decode_bw(0x2c10e62cu, 0xf7feu, 0xbaceu) == 0x2c10cbccu);
    assert(msv_decode_bw(0x2c1d90eau, 0xf70du, 0xff03u) == 0);             /* a BL (bl 0x2c0e6ef4) is not a B.W */
    enc_bw(0x2c10cbccu, 0x2c3a1234u, &h1, &h2); assert(msv_decode_bw(0x2c10cbccu, h1, h2) == 0x2c3a1234u);
    enc_bw(0x2c3a1234u, 0x2c10cbd0u, &h1, &h2); assert(msv_decode_bw(0x2c3a1234u, h1, h2) == 0x2c10cbd0u);
    enc_bw(0x2c000000u, 0x2c000000u + 0xfffffeu, &h1, &h2); assert(msv_decode_bw(0x2c000000u, h1, h2) == 0x2c000000u + 0xfffffeu);
}

static void test_ptr(void) {
    assert(msv_ptr_ok(0x3cd3d470u & ~7u));                      /* an app_malloc block measured on the band */
    assert(!msv_ptr_ok(0) && !msv_ptr_ok(0x3cd3d474u) && !msv_ptr_ok(0x200f6be8u) && !msv_ptr_ok(MSV_HEAP_HI) && !msv_ptr_ok(MSV_HEAP_HI - 8u));
    assert(MSV_SLOT_ADDR == 0x200f6be4u + 4u);                  /* the word after the arming flag ... */
    assert(MSV_SLOT_FLASH - MSV_SLOT_ADDR == 0x0c2b8d1cu);      /* ... and the RAM image of its flash word (reset copy) */
    assert(MSV_SLOT_FLASH >= 0x2c3af8b0u && MSV_SLOT_FLASH + 4u <= 0x2c3af920u);   /* inside the reserved tail after the GPS pin block */
}

static void test_layout(void) {
    MsvShared s;
    assert(offsetof(MsvShared, band_source) == 8 && offsetof(MsvShared, native) == 12 && offsetof(MsvShared, pad) == 10 && sizeof(((MsvShared *)0)->pad) == 2);   /* the heap-guard bytes (heapguard.h) sit in the old reserved pad */   /* the part the loader hook reads */
    assert(sizeof(MsvShared) < 0x400u && sizeof(MsvShared) % 4u == 0);
    assert(MF_VOL_STEP <= 0x80 && MSV_VOL_UNKNOWN > 100u && MO_VOL_DOWN < 0x100);   /* flags and vol_pct are bytes, queue ops too */
    memset(&s, 0, sizeof s); assert(!msv_shared_ok(&s));
    s.magic = MSV_MAGIC; s.abi = MSV_ABI; s.size = (uint16_t)sizeof s; assert(msv_shared_ok(&s));
    assert(MSV_ABI == 3 && MSV_SHARED_SIZE == 0x37c && MSV_HOOK_WORD == 0x037c0003u && MSV_SLOT_ADDR == 0x200f6be8u);   /* the layout and slot of the firmware already flashed: Opus playback adds nothing here (docs/music-opus.md) */
    assert(sizeof(MsvShared) == MSV_SHARED_SIZE && MSV_HOOK_WORD == (MSV_ABI | (uint32_t)MSV_SHARED_SIZE << 16));
    s.abi = MSV_ABI + 1; assert(!msv_shared_ok(&s)); s.abi = MSV_ABI; s.size--; assert(!msv_shared_ok(&s));
}

/* ---- paged track list (musicpage.h) ---- */
static void test_paging(void) {
    char path[32]; unsigned miss, calls, page, n;
    assert(!strcmp(mp_slot_path(path, 0), "/user/appdata/music/t000.f3sb") && !strcmp(mp_slot_path(path, 11), "/user/appdata/music/t011.f3sb") && !strcmp(mp_slot_path(path, 254), "/user/appdata/music/t254.f3sb"));
    assert(strlen(mp_slot_path(path, 254)) + 1 <= MP_PATH_BYTES && MP_PATH_BYTES <= sizeof path);   /* the engine's path buffer */
    assert(strlen(mp_slot_path(path, 254)) <= 59u);                    /* browsable: the Storage manager's STM_PATH_MAX */
    assert(MP_SLOTS == 255 && MP_MAX_TRACKS <= 255 && MP_ROWS == MSV_TRACKS - 1u && MP_ROWS + 1u == MSV_TRACKS);
    /* an empty list is "no songs" only after the scan ended and two quiet looks; a new scan starts over; a list with songs is never "looking" */
    { unsigned q = 0u;
      assert(mp_looking(&q, 0u, 1) && mp_looking(&q, 0u, 1)); assert(!mp_looking(&q, 9u, 1));
      assert(mp_looking(&q, 0u, 0) && !mp_looking(&q, 0u, 0) && !mp_looking(&q, 0u, 0));
      assert(mp_looking(&q, 0u, 1) && mp_looking(&q, 0u, 0) && !mp_looking(&q, 0u, 0)); }
    /* scan: ends after MP_MISS_STOP missing in a row; a present file resets the count */
    miss = 0; assert(mp_scan_step(&miss, 0) && mp_scan_step(&miss, 0) && mp_scan_step(&miss, 0) && miss == 3u);
    assert(mp_scan_step(&miss, 1) && miss == 0u);
    for (calls = 0, miss = 0; mp_scan_step(&miss, 0); calls++) { }
    assert(calls == MP_MISS_STOP - 1u);
    /* pages: 0 tracks, 1, one page, one over, the cap */
    assert(mp_pages(0) == 0 && mp_pages(1) == 1 && mp_pages(11) == 1 && mp_pages(12) == 2 && mp_pages(255) == 24);
    assert(mp_page_of(0) == 0 && mp_page_of(10) == 0 && mp_page_of(11) == 1 && mp_page_of(254) == 23);
    assert(mp_page_clamp(0, 5) == 0 && mp_page_clamp(12, 5) == 1 && mp_page_clamp(12, 0) == 0 && mp_page_clamp(255, 99) == 23);
    assert(mp_rows_in(0, 0) == 0 && mp_rows_in(5, 0) == 5 && mp_rows_in(12, 0) == 11 && mp_rows_in(12, 1) == 1 && mp_rows_in(12, 2) == 0 && mp_rows_in(255, 23) == 2);
    for (n = 0; n <= MP_MAX_TRACKS; n++) {                              /* every track lands in exactly one page row */
        unsigned seen = 0;
        for (page = 0; page < mp_pages(n); page++) seen += mp_rows_in(n, page);
        assert(seen == n);
    }
    /* the page rides above the play mode in MsvShared.mode and fits the byte */
    assert(mp_mode_of(mp_mode_enc(2, 23)) == 2 && mp_page_in(mp_mode_enc(2, 23)) == 23 && mp_mode_enc(2, 23) < 256u && mp_mode_of(mp_mode_enc(7, 1)) == 3);
    assert(mp_mode_enc(1, 0) == 1 && mp_page_in(1) == 0);
    /* the flags bit that marks an engine with this list, and the new command, fit the bytes of the queue and the status */
    assert(MF_PAGED == 0x80 && (MF_PAGED & (MF_FW_OK | MF_NO_TRACKS | MF_NO_ADDR | MF_RESIDENT | MF_CLOSING | MF_WANT_PLAY | MF_VOL_STEP)) == 0 && MO_PAGE < 0x100);
}

/* ---- self-load check ---- */
static size_t put_varint(uint8_t *o, uint32_t v) { size_t n = 0; do { o[n] = (uint8_t)(v & 0x7f); v >>= 7; if (v) o[n] |= 0x80; n++; } while (v); return n; }
#define IMG 64u
static void mk_image(uint8_t *img) { uint32_t i; for (i = 0; i < IMG; i += 4) f3x_wr32(img + i, 0x11110000u + i); f3x_wr32(img + 8, 0x40000020u); f3x_wr32(img + 40, 0x40000004u); }
static void test_self_load(void) {
    uint8_t file[IMG], a[IMG], b[IMG], rel[16]; size_t rl = 0;
    mk_image(file);
    rl += put_varint(rel + rl, 2);                              /* word 2 (offset 8) */
    rl += put_varint(rel + rl, 8);                              /* word 10 (offset 40) */
    memcpy(a, file, IMG); memcpy(b, file, IMG);
    assert(f3x_relocate(a, IMG, rel, (uint32_t)rl, 0x3c001000u - 0x40000000u) == 0);
    assert(f3x_relocate(b, IMG, rel, (uint32_t)rl, 0x3c205000u - 0x40000000u) == 0);
    assert(f3x_rd32(a + 8) == 0x3c001020u && f3x_rd32(b + 40) == 0x3c205004u && f3x_rd32(a + 12) == f3x_rd32(file + 12));
    assert(f3x_same_build(a, b, IMG, rel, (uint32_t)rl, 0x3c205000u - 0x3c001000u));
    assert(!f3x_same_build(a, b, IMG, rel, (uint32_t)rl, 0x3c205004u - 0x3c001000u));   /* wrong difference */
    b[20] ^= 1; assert(!f3x_same_build(a, b, IMG, rel, (uint32_t)rl, 0x3c204000u)); b[20] ^= 1;   /* a changed instruction */
    assert(!f3x_same_build(a, b, IMG, rel, (uint32_t)rl - 1u, 0x3c204000u));              /* truncated list */
    assert(!f3x_same_build(a, b, IMG - 2u, rel, (uint32_t)rl, 0x3c204000u));              /* size not a multiple of 4 */
    { uint8_t far[4]; size_t n = put_varint(far, IMG / 4u); uint8_t c[IMG]; memcpy(c, file, IMG);   /* a relocation past the image */
      assert(f3x_relocate(c, IMG, far, (uint32_t)n, 4) == -1); assert(!f3x_same_build(a, a, IMG, far, (uint32_t)n, 0)); }
    { uint8_t dup[4] = { 3, 0 }, c[IMG], d[IMG]; memcpy(c, file, IMG); memcpy(d, file, IMG);   /* the same word named twice is relocated twice */
      assert(f3x_relocate(c, IMG, dup, 2, 0x100) == 0 && f3x_relocate(d, IMG, dup, 2, 0x300) == 0);
      assert(f3x_rd32(c + 12) == f3x_rd32(file + 12) + 0x200u && f3x_same_build(c, d, IMG, dup, 2, 0x200)); }
    { uint8_t over[6] = { 0x80, 0x80, 0x80, 0x80, 0x80, 0x01 }, c[IMG]; memcpy(c, file, IMG); assert(f3x_relocate(c, IMG, over, 6, 1) == -1); }
    { uint8_t c[IMG]; memcpy(c, a, IMG); assert(f3x_same_build(a, c, IMG, rel, 0, 0));      /* no list: every word must be equal */
      c[0]++; assert(!f3x_same_build(a, c, IMG, rel, 0, 0)); }
}

/* ---- PROTO_MUSIC frames, walked like the stock handlers (type byte, count, then TLVs; strings are u8 length + bytes, at most 63 kept) ---- */
typedef struct { uint32_t dur, pos; char title[64], artist[64], app[64]; int state; } Stock;
static const uint8_t *str_tlv(const uint8_t *p, char *dst) { unsigned n = p[1]; memset(dst, 0, 64); memcpy(dst, p + 2, n < 0x40 ? n : 63); return p + 2 + n; }
static void stock_meta(const uint8_t *f, Stock *s) {
    unsigned c = f[1]; const uint8_t *p = f + 2;
    assert((f[0] & 0x3f) == 0x11);
    while (c--) {
        if (p[0] == 1) { s->dur = p[1] | p[2] << 8 | p[3] << 16 | (uint32_t)p[4] << 24; assert(!p[5] && !p[6] && !p[7] && !p[8]); p += 9; }
        else if (p[0] == 2) p = str_tlv(p, s->title);
        else if (p[0] == 3) p = str_tlv(p, s->artist);
        else if (p[0] == 5) p = str_tlv(p, s->app);
        else assert(0);
    }
}
static void stock_state(const uint8_t *f, Stock *s) {
    unsigned c = f[1]; const uint8_t *p = f + 2;
    assert((f[0] & 0x3f) == 0x12);
    while (c--) {
        if (p[0] == 1) { s->state = p[1]; p += 2; }
        else if (p[0] == 2) { s->pos = p[1] | p[2] << 8 | p[3] << 16 | (uint32_t)p[4] << 24; p += 9; }
        else if (p[0] == 3) p = str_tlv(p, s->app);
        else assert(0);
    }
}
static void test_frames(void) {
    uint8_t f[200]; Stock s; Player p; size_t n; char long_title[80];
    memset(&s, 0, sizeof s);
    n = pm_meta(f, "Song", "Band", 215000); assert(n < sizeof f); stock_meta(f, &s);
    assert(s.dur == 215000 && !strcmp(s.title, "Song") && !strcmp(s.artist, "Band") && !strcmp(s.app, PM_APPID));
    memset(long_title, 'x', 79); long_title[79] = 0;
    n = pm_meta(f, long_title, "", 1); assert(n <= 2 + 9 + 2 + 63 + 2 + 2 + 31); stock_meta(f, &s); assert(strlen(s.title) == 63);
    player_init(&p, 3); p.state = PL_STREAMING; p.pos_ms = 61234;
    n = pm_state(f, &p); stock_state(f, &s); assert(s.state == 3 && s.pos == 61234);
    p.state = PL_PAUSED; pm_state(f, &p); stock_state(f, &s); assert(s.state == 2);
    p.state = PL_IDLE; pm_state(f, &p); stock_state(f, &s); assert(s.state == 1);
    /* volume frames as the stock handlers 0x2c114850 (0x14: count, then tag 1 = MAX_VOLUME u32) and 0x2c114770 (0x15: tag 1 = volume u32) read them */
    n = pm_vol_cap(f, MSV_STOCK_VOL_MAX); assert(n == 7 && f[0] == 0x14 && f[1] == 1 && f[2] == 1 && f[3] == 15 && !f[4] && !f[5] && !f[6]);
    n = pm_vol_state(f, 9); assert(n == 7 && f[0] == 0x15 && f[1] == 1 && f[2] == 1 && f[3] == 9 && !f[4] && !f[5] && !f[6]);
    n = pm_vol_state(f, 0x01020304u); assert(f[3] == 4 && f[4] == 3 && f[5] == 2 && f[6] == 1);
    (void)n;
}

/* ---- the queue file for the stock list page (mqueue.h): a port of service_music_queue_parser 0x2c1419b4 reads what the engine writes ---- */
typedef struct { char appid[0x40]; uint32_t count; char title[0x40], name[0x40]; char rec[MQ_MAX][232]; unsigned nrec; int ok; } StockQ;
static void stock_copy(char *dst, unsigned cap, const uint8_t *src, unsigned n) { unsigned k = n >= cap ? cap - 1u : n; memcpy(dst, src, k); dst[k] = 0; }   /* FUN_2c140e50 */
/* b[0] 0xd9, b[1] N TLVs; tags 1, 2, 3, 4 header, tag 5 + i record with fields 0..2 into +0x00 (cap 0x20), +0x20 (cap 100), +0x84 (cap 100). Every read is checked against `len` (the stock one checks the read result). */
static StockQ *stock_parse(StockQ *q, const uint8_t *b, size_t len) {
    size_t p = 2; unsigned i, expect = 5; memset(q, 0, sizeof *q);
    if (len < 2 || b[0] != 0xd9 || !b[1]) return q;
    for (i = 0; i < b[1]; i++) {
        unsigned tag, f, nf, l;
        if (p >= len) return q;
        tag = b[p++];
        if (tag == (expect & 0xffu)) {
            char *r; if (p >= len) return q;
            nf = b[p++]; r = q->rec[q->nrec];
            for (f = 0; f < nf; f++) {
                if (p >= len) return q;
                l = b[p++]; if (p + l > len) return q;
                if (l && f == 0) stock_copy(r, 0x20, b + p, l);
                else if (l && f == 1) stock_copy(r + 0x20, 100, b + p, l);
                else if (l && f == 2) stock_copy(r + 0x84, 100, b + p, l);
                else if (l && f > 2) return q;                                    /* the stock loop does not skip the payload of a field beyond the third */
                p += l;
            }
            if (q->nrec < MQ_MAX) q->nrec++;
            expect++;
        } else if (tag == 3) { if (p + 4 > len) return q; q->count = f3x_rd32(b + p); p += 4; }
        else if (tag >= 1 && tag <= 4) {
            if (p >= len) return q;
            l = b[p++]; if (p + l > len) return q;
            if (l) stock_copy(tag == 1 ? q->appid : tag == 2 ? q->title : q->name, 0x40, b + p, l);
            p += l;
        } else return q;
    }
    q->ok = 1; return q;
}
static void test_queue_file(void) {
    static uint8_t f[MQ_FILE_MAX]; static StockQ q;
    uint8_t h[MQ_HDR_MAX], r[MQ_REC_MAX], f19[100], f20[100]; size_t n, k; unsigned i; char name[10], title[80], art[80];
    mq_name(name, 0x0123abcdu); assert(!strcmp(name, "q0123abcd"));
    /* golden bytes: header of a 2-record queue, then the records */
    n = mq_hdr(h, 2, "q0123abcd");
    { static const uint8_t want[] = { 0xd9, 6, 1, 11, 'f','i','t','3','.','p','l','a','y','e','r', 2, 10, 'B','a','n','d',' ','m','u','s','i','c', 3, 2,0,0,0, 4, 9, 'q','0','1','2','3','a','b','c','d' };
      assert(n == sizeof want && !memcmp(h, want, n)); }
    n = mq_rec(r, 0, "Song", "Me");
    { static const uint8_t want[] = { 5, 3, 1, '0', 4, 'S','o','n','g', 2, 'M','e' }; assert(n == sizeof want && !memcmp(r, want, n)); }
    n = mq_rec(r, 123, "", "A"); { static const uint8_t want[] = { 128, 3, 3, '1','2','3', 0, 1, 'A' }; assert(n == sizeof want && !memcmp(r, want, n)); }
    n = mq_resp(f19, 7, "q0123abcd");
    { static const uint8_t want[] = { 0x19, 4, 1, 11, 'f','i','t','3','.','p','l','a','y','e','r', 2, 10, 'B','a','n','d',' ','m','u','s','i','c', 3, 7,0,0,0, 4, 9, 'q','0','1','2','3','a','b','c','d' };
      assert(n == sizeof want && !memcmp(f19, want, n)); }
    n = mq_info(f20, 7);
    { static const uint8_t want[] = { 0x20, 3, 1, 11, 'f','i','t','3','.','p','l','a','y','e','r', 2, 10, 'B','a','n','d',' ','m','u','s','i','c', 3, 7,0,0,0 }; assert(n == sizeof want && !memcmp(f20, want, n)); }
    /* the worst file (the cap, longest fields) is within MQ_FILE_MAX, parses completely and gives back what was written */
    memset(title, 'T', 79); title[79] = 0; memset(art, 'A', 79); art[79] = 0;
    for (i = 0; i <= MQ_MAX; i++) {                                           /* 0, 1, ... MQ_MAX records: one more than allowed is capped by mq_hdr */
        unsigned cnt = i > MQ_MAX ? MQ_MAX : i, j;
        k = mq_hdr(f, cnt, name);
        assert(k <= MQ_HDR_MAX);
        for (j = 0; j < cnt; j++) { size_t m = mq_rec(f + k, j, title, art); assert(m <= MQ_REC_MAX); k += m; }
        assert(k <= MQ_FILE_MAX);
        if (i % 50 && i != MQ_MAX) continue;
        stock_parse(&q, f, k);
        assert(q.ok && !strcmp(q.appid, PM_APPID) && !strcmp(q.name, name) && !strcmp(q.title, MQ_TITLE) && q.count == cnt && q.nrec == cnt);
        for (j = 0; j < cnt; j++) {
            char id[8]; sprintf(id, "%u", j);
            assert(!strcmp(q.rec[j], id) && strlen(q.rec[j] + 0x20) == MQ_FIELD_MAX && strlen(q.rec[j] + 0x84) == MQ_FIELD_MAX);
            assert(msv_skip_index((const uint8_t[]){ 0x10, 1, 1, 'x', 2, (uint8_t)strlen(id), id[0], id[1], id[2] }, 6u + (unsigned)strlen(id), MSV_QUEUE_MAX) == (int)j);   /* the id comes back as the same index */
        }
    }
    /* a truncated or damaged file never reads past its end (the port checks like the stock read results) and is not accepted as whole */
    k = mq_hdr(f, 3, name); for (i = 0; i < 3; i++) k += mq_rec(f + k, i, "a", "b");
    for (n = 0; n < k; n++) { stock_parse(&q, f, n); assert(!q.ok); }
    stock_parse(&q, f, k); assert(q.ok && q.nrec == 3);
    /* skip-to-item ids: only decimal numbers below the queue cap, with every length inside the frame */
    { uint8_t s1[] = { 0x10, 1, 1, 'a', 2, 3, '2', '4', '9' }, s2[] = { 0x10, 1, 1, 'a', 2, 3, '2', '5', '0' }, s3[] = { 0x10, 1, 1, 'a', 2, 2, '1', 'x' }, s4[] = { 0x10, 1, 1, 'a', 2, 3, '1', '2' }, s5[] = { 0x10, 1, 200, 'a', 2, 1, '1' }, s6[] = { 0x10, 1, 1, 'a', 3, 1, '1' }, s7[] = { 0x10, 1, 1, 'a', 2, 4, '0', '0', '0', '1' };
      unsigned arg = 9;
      assert(msv_tx_decode_arg(s1, sizeof s1, &arg) == MO_SELECT && arg == 249);
      assert(msv_tx_decode_arg(s2, sizeof s2, &arg) == MO_NONE && msv_tx_decode_arg(s3, sizeof s3, &arg) == MO_NONE && msv_tx_decode_arg(s4, sizeof s4, &arg) == MO_NONE);
      assert(msv_tx_decode_arg(s5, sizeof s5, &arg) == MO_NONE && msv_tx_decode_arg(s6, sizeof s6, &arg) == MO_NONE && msv_tx_decode_arg(s7, sizeof s7, &arg) == MO_NONE);
      for (n = 0; n < sizeof s1; n++) assert(msv_tx_decode_arg(s1, n, &arg) == MO_NONE);   /* every shorter prefix of a valid frame */
      assert(msv_tx_decode_arg((const uint8_t[]){ 9, 2, 0 }, 3, &arg) == MO_NONE && msv_tx_decode_arg((const uint8_t[]){ 9, 1 }, 2, &arg) == MO_NONE); }
}

int main(void) {
    test_queue(); test_tx_decode(); test_queue_file(); test_bw(); test_ptr(); test_layout(); test_paging(); test_self_load(); test_frames();
    printf("musicsvc_test: ok\n");
    return 0;
}
