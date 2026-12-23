/* Host test of photofile.h: the status record and photo file the companion writes (android PhotoFrame.kt, same layouts), what the band refuses,
   and drawing centred into the RGB565 frame. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../photofile.h"

static void put16(pf_u8 *b, pf_u32 v) { b[0] = (pf_u8)v; b[1] = (pf_u8)(v >> 8); }
static void put32(pf_u8 *b, pf_u32 v) { put16(b, v & 0xffffu); put16(b + 2, v >> 16); }
static pf_u32 photo(pf_u8 *b, pf_u32 seq, pf_u32 w, pf_u32 h) {
    pf_u32 i, n = PF_HEADER + w * h;
    memcpy(b, "PHO1", 4); b[4] = (pf_u8)seq; b[5] = 1; put16(b + 6, w); put16(b + 8, h); b[10] = b[11] = 0;
    for (i = 0; i < 256; i++) put16(b + 16 + 2 * i, i * 257u);
    for (i = 0; i < w * h; i++) b[PF_HEADER + i] = (pf_u8)(i * 7u);
    put32(b + 12, pf_crc32(b + 16, n - 16));
    return n;
}

static void test_crc(void) {
    assert(pf_crc32((const pf_u8 *)"123456789", 9) == 0xcbf43926u);   /* the zlib check value */
    assert(pf_crc32((const pf_u8 *)"", 0) == 0);
}
static void test_status(void) {
    pf_u8 b[8] = { 'P', 'S', 'T', '1', 7, PF_E_NO_PHOTO, 0, 0 }; pf_u32 code = 99, seq = 0;
    assert(pf_answer(b, 8, 3, &code, &seq) && seq == 7 && code == PF_E_NO_PHOTO);
    code = 99; assert(!pf_answer(b, 8, 7, &code, &seq) && seq == 7 && code == 99);   /* unchanged: no answer yet, but the sequence is reported */
    assert(!pf_answer(b, 7, 0, &code, &seq));
    b[4] = 0; assert(!pf_answer(b, 8, 3, &code, &seq)); b[4] = 7;
    b[6] = PF_SLOTS; assert(!pf_answer(b, 8, 3, &code, &seq)); b[6] = 0;       /* slot out of range */
    b[7] = PF_SLOTS + 1u; assert(!pf_answer(b, 8, 3, &code, &seq)); b[7] = 0;  /* count out of range */
    b[6] = 4; b[7] = 6; { pf_u32 nw = 99, ct = 99; assert(pf_status_slots(b, 8, &nw, &ct) && nw == 4 && ct == 6); assert(pf_answer(b, 8, 3, &code, &seq)); } b[6] = b[7] = 0;
    b[0] = 'X'; assert(!pf_answer(b, 8, 3, &code, &seq));
}
static void test_slots(void) {
    char p[PF_PATH_LEN];
    pf_path(p, 0); assert(!strcmp(p, "/user/appdata/photo/photo0.bin")); pf_path(p, 9); assert(!strcmp(p, "/user/appdata/photo/photo9.bin")); assert(strlen(p) + 1u == PF_PATH_LEN);
    assert(pf_slot_at(3, 0) == 3 && pf_slot_at(3, 1) == 2 && pf_slot_at(3, 4) == 9 && pf_slot_at(0, 1) == 9 && pf_slot_at(0, 9) == 1);
}
static void test_parse(void) {
    pf_u8 *b = malloc(PF_MAX_BYTES + 1); PfImage im; pf_u32 n;
    n = photo(b, 9, PF_SRC_W, PF_SRC_H); assert(n == PF_MAX_BYTES && n == 412176u && pf_size(b, 16) == n);
    assert(pf_parse(b, n, &im) && pf_scale(&im) == 2);
    n = photo(b, 9, PF_W, PF_H); assert(n == 103440u);
    assert(pf_parse(b, n, &im) && im.seq == 9 && im.flags == 1 && im.w == PF_W && im.h == PF_H && im.pal == b + 16 && im.idx == b + PF_HEADER);
    assert(!pf_parse(b, n - 1, &im));                          /* truncated (a read during a rewrite) */
    b[n - 1] ^= 1; assert(!pf_parse(b, n, &im)); b[n - 1] ^= 1; /* corrupt */
    n = photo(b, 9, 10, 20); assert(pf_parse(b, n, &im) && im.w == 10 && im.h == 20);
    assert(!pf_parse(b, n + 1, &im));                          /* longer than its header says */
    n = photo(b, 9, PF_SRC_W + 1, 4); assert(!pf_parse(b, n, &im));
    n = photo(b, 9, 4, PF_SRC_H + 1); assert(!pf_parse(b, n, &im));
    n = photo(b, 9, PF_W + 1, 4); assert(pf_parse(b, n, &im) && pf_scale(&im) == 2);   /* the large box */
    assert(pf_size(b, 16) == n && pf_size(b, 15) == 0);
    n = photo(b, 9, PF_W, PF_H); assert(pf_parse(b, n, &im) && pf_scale(&im) == 1);
    n = photo(b, 0, 4, 4); assert(!pf_parse(b, n, &im));       /* sequence 0 is never written */
    free(b);
}
static void test_draw(void) {
    pf_u8 *b = malloc(PF_MAX_BYTES); pf_u16 *f = malloc(PF_W * PF_H * 2); PfImage im; pf_u32 n = photo(b, 1, 200, 4), x, y;
    memset(f, 0xab, PF_W * PF_H * 2);
    assert(pf_parse(b, n, &im) && pf_mul(&im) == 1);
    pf_draw(&im, f, PF_W, PF_H);
    for (y = 0; y < PF_H; y++) for (x = 0; x < PF_W; x++) {
        pf_u32 inside = x >= 28 && x < 228 && y >= 199 && y < 203, i = (y - 199) * 200 + (x - 28);
        assert(f[y * PF_W + x] == (inside ? (pf_u16)(((i * 7u) & 255u) * 257u) : 0));
    }
    /* the small box: each file pixel is 2 x 2 screen pixels at 1x, 4 x 4 at 2x, 8 x 8 at 4x */
    n = photo(b, 1, 6, 4); assert(pf_parse(b, n, &im) && pf_mul(&im) == 2 && pf_scale(&im) == 1);
    pf_draw(&im, f, PF_W, PF_H);
    for (y = 0; y < PF_H; y++) for (x = 0; x < PF_W; x++) {
        pf_u32 inside = x >= 122 && x < 134 && y >= 197 && y < 205, i = ((y - 197) / 2) * 6 + (x - 122) / 2;
        assert(f[y * PF_W + x] == (inside ? (pf_u16)(((i * 7u) & 255u) * 257u) : 0));
    }
    n = photo(b, 1, PF_LOW_W, PF_LOW_H); assert(pf_parse(b, n, &im) && pf_mul(&im) == 2 && n == PF_HEADER + 128u * 201u);
    { PfView v; pf_view_fit(&v, &im, PF_W, PF_H); assert(v.ox == 0 && v.oy == 0 && pf_view_zw(&v) == 256 && pf_view_zh(&v) == 402);
      pf_view_zoom(&v, 4); assert(pf_view_zw(&v) == 1024 && pf_view_zh(&v) == 1608); pf_draw_view(&im, &v, f);
      assert(f[0] == (pf_u16)pf_px(&im, (pf_u32)v.ox / 8, (pf_u32)v.oy / 8) && f[9 * PF_W + 17] == (pf_u16)pf_px(&im, ((pf_u32)v.ox + 17) / 8, ((pf_u32)v.oy + 9) / 8)); }
    n = photo(b, 1, PF_LOW_W + 1, 10); assert(pf_parse(b, n, &im) && pf_mul(&im) == 1);
    free(b); free(f);
}
/* a picture whose colour is its coordinates: index = palette entry (x & 15) | (y & 15) << 4, colour = x5 r, y6 g */
static pf_u32 grid(pf_u8 *b, pf_u32 w, pf_u32 h) {
    pf_u32 i, x, y, n = PF_HEADER + w * h;
    memcpy(b, "PHO1", 4); b[4] = 1; b[5] = 0; put16(b + 6, w); put16(b + 8, h); b[10] = b[11] = 0;
    for (i = 0; i < 256; i++) put16(b + 16 + 2 * i, ((i & 15u) << 11) | ((i >> 4) << 5) | (i & 7u));
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) b[PF_HEADER + y * w + x] = (pf_u8)((x & 15u) | ((y & 15u) << 4));
    put32(b + 12, pf_crc32(b + 16, n - 16));
    return n;
}
static void test_view(void) {
    pf_u8 *b = malloc(PF_MAX_BYTES); pf_u16 *f = malloc(PF_W * PF_H * 2), *g = malloc(PF_W * PF_H * 2); PfImage im; PfView v; pf_u32 x, y, n;
    /* small picture: z 1 is pf_draw; zoom keeps the centre, clamps to the edges, pans with the finger */
    n = photo(b, 1, 200, 300); assert(pf_parse(b, n, &im));
    pf_view_fit(&v, &im, PF_W, PF_H); assert(v.z == 1 && v.s == 1 && v.ox == -28 && v.oy == -51);
    pf_draw(&im, f, PF_W, PF_H); pf_draw_view(&im, &v, g); assert(!memcmp(f, g, PF_W * PF_H * 2));
    pf_view_zoom(&v, 2); assert(v.z == 2 && v.ox == 72 && v.oy == 99);                 /* centre (100, 150) of the picture stays in the middle */
    pf_draw_view(&im, &v, f);
    for (y = 0; y < PF_H; y++) for (x = 0; x < PF_W; x++) assert(f[y * PF_W + x] == (pf_u16)pf_px(&im, (x + 72) / 2, (y + 99) / 2));
    pf_view_pan(&v, 1000, -1000); assert(v.ox == 0 && v.oy == 600 - 402);              /* dragged right and up: the left edge, the bottom */
    pf_view_pan(&v, -1000, 1000); assert(v.ox == 400 - 256 && v.oy == 0);
    pf_view_zoom(&v, 4); assert(v.ox == (pf_i32)((144 + 128) * 2 - 128) && v.oy == (201 * 2 - 201));
    pf_draw_view(&im, &v, f); assert(f[0] == (pf_u16)pf_px(&im, (pf_u32)v.ox / 4, (pf_u32)v.oy / 4));
    pf_view_zoom(&v, 3); assert(v.z == 4);                                             /* not a step: ignored */
    pf_view_zoom(&v, 1); assert(v.z == 1 && v.ox == -28 && v.oy == -51);                /* back to the fitted, centred picture */
    pf_view_pan(&v, 50, 50); assert(v.ox == -28 && v.oy == -51);                        /* a picture smaller than the screen does not move */
    /* the large box: 1x is the 2x2 average, 2x native pixels, 4x doubled */
    n = grid(b, PF_SRC_W, 700); assert(pf_parse(b, n, &im) && pf_scale(&im) == 2);
    pf_view_fit(&v, &im, PF_W, PF_H); assert(v.ox == 0 && v.oy == -26 && pf_view_zw(&v) == 256 && pf_view_zh(&v) == 350);
    pf_draw_view(&im, &v, f);
    for (y = 0; y < 26; y++) assert(f[y * PF_W] == 0 && f[(PF_H - 1 - y) * PF_W] == 0);
    for (y = 26; y < 26 + 350; y++) for (x = 0; x < PF_W; x++) {
        pf_u32 sx = 2 * x, sy = 2 * (y - 26);
        assert(f[y * PF_W + x] == (pf_u16)pf_avg4(pf_px(&im, sx, sy), pf_px(&im, sx + 1, sy), pf_px(&im, sx, sy + 1), pf_px(&im, sx + 1, sy + 1)));
    }
    assert(pf_avg4(0xffff, 0xffff, 0, 0) == ((16u << 11) | (32u << 5) | 16u) && pf_avg4(0x1234, 0x1234, 0x1234, 0x1234) == 0x1234);
    pf_view_zoom(&v, 2); assert(v.ox == 128 && v.oy == 350 - 201);
    pf_draw_view(&im, &v, f);
    for (y = 0; y < PF_H; y++) for (x = 0; x < PF_W; x++) assert(f[y * PF_W + x] == (pf_u16)pf_px(&im, x + 128, y + 149));
    pf_view_zoom(&v, 4); pf_draw_view(&im, &v, f);
    for (y = 0; y < PF_H; y++) for (x = 0; x < PF_W; x++) assert(f[y * PF_W + x] == (pf_u16)pf_px(&im, ((pf_u32)v.ox + x) / 2, ((pf_u32)v.oy + y) / 2));
    pf_view_pan(&v, -100000, -100000); assert(v.ox == 1024 - 256 && v.oy == 1400 - 402);
    pf_draw_view(&im, &v, f); assert(f[PF_W * PF_H - 1] == (pf_u16)pf_px(&im, PF_SRC_W - 1, 699));
    free(b); free(f); free(g);
}
static void test_codes(void) {
    assert(!strcmp(pf_title(PF_E_NOT_NEW), "No new photo") && !strcmp(PF_REQUEST_NEW, "PHOTO NEW"));
    assert(!strcmp(PF_OPEN, "PHOTO OPEN") && !strcmp(PF_CLOSE, "PHOTO CLOSE") && PF_BEAT_MS == 60000u);   /* android Notifications.PHOTO_OPEN, PHOTO_CLOSE, PhotoWarm.BEAT_GRACE_MS */
}
int main(void) { test_crc(); test_status(); test_slots(); test_parse(); test_draw(); test_view(); test_codes(); return 0; }
