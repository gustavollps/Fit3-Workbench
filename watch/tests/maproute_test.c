/* Host test of maproute.h and the inverse view in mapfile.h: screen pixel -> map metres (also rotated), the "GO" text, the overlay record
   the companion writes (android map/RouteOverlay.kt, same layout) and what the band must refuse. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../maproute.h"

enum { W = 256, H = 402 };

static void put32(md_u8 *b, md_u32 v) { b[0] = (md_u8)v; b[1] = (md_u8)(v >> 8); b[2] = (md_u8)(v >> 16); b[3] = (md_u8)(v >> 24); }
static void put16(md_u8 *b, int v) { b[0] = (md_u8)v; b[1] = (md_u8)(v >> 8); }
static md_u32 rec(md_u8 *b, md_u32 seq, md_u32 crc, md_u32 state, const short *pts, md_u32 n, md_u32 len) {
    md_u32 i; memcpy(b, "RTE1", 4); put32(b + 4, seq); put32(b + 8, crc); b[12] = (md_u8)state; b[13] = 0; put16(b + 14, (int)n); put32(b + 16, len);
    for (i = 0; i < n; i++) { put16(b + 20 + 4 * i, pts[2 * i]); put16(b + 22 + 4 * i, pts[2 * i + 1]); }
    return 20 + 4 * n;
}

static void test_inverse(void) {
    static const md_u32 angles[] = { 0, 15, 30, 45, 90, 137, 180, 225, 270, 345, 359 };
    static const int zooms[] = { 8, 16, 64, 256, 724, 1024 };
    static const int centres[][2] = { { 0, 0 }, { 1234567, -7654321 / 7 }, { -3, 5 }, { 16 * 20000, -16 * 15000 }, { 17, -19 } };
    unsigned ia, iz, ic; int sx, sy, tried = 0;
    for (ia = 0; ia < sizeof angles / sizeof *angles; ia++) for (iz = 0; iz < sizeof zooms / sizeof *zooms; iz++) for (ic = 0; ic < 5; ic++) {
        MdView v; v.cx = centres[ic][0]; v.cy = centres[ic][1]; v.angle = angles[ia]; v.zoom = zooms[iz]; v.sh = 0; md_view_update(&v);
        for (sy = 0; sy < H; sy += 17) for (sx = 0; sx < W; sx += 13) {
            int x16, y16, bx, by, tol = 4096 / v.zoom + 3;
            assert(mf_unscreen16(&v, W, H, sx, sy, &x16, &y16));
            /* the inverse lands back on the same pixel, give or take the one rounding the forward projection does with a rotated view */
            if (mf_screen16(&v, x16, y16, W, H, &bx, &by)) {
                assert(bx - sx <= 1 && sx - bx <= 1 && by - sy <= 1 && sy - by <= 1);
                if (v.angle == 0) assert(bx == sx && by == sy);
                tried++;
            }
            (void)tol;
        }
    }
    assert(tried > 20000);
}
static void test_known_pin(void) {
    /* a point of the map whose pixel is known: the inverse gives it back to within a pixel's size */
    static const md_u32 angles[] = { 0, 20, 90, 180, 300 };
    static const int zooms[] = { 16, 64, 256, 1024 };
    unsigned ia, iz; int pins[][2] = { { 0, 0 }, { 120, -80 }, { -300, 450 }, { 33, 7 } }, k;
    for (ia = 0; ia < 5; ia++) for (iz = 0; iz < 4; iz++) for (k = 0; k < 4; k++) {
        MdView v; int sx, sy, x16, y16, px = pins[k][0] * 16, py = pins[k][1] * 16, tol, ex, ey;
        md_view_init(&v, pins[k][0] + 5, pins[k][1] - 3, angles[ia], zooms[iz]);
        if (!mf_screen16(&v, px, py, W, H, &sx, &sy)) continue;
        assert(mf_unscreen16(&v, W, H, sx, sy, &x16, &y16));
        tol = 4096 / zooms[iz] + 4;                        /* one pixel in sixteenths of a metre, and the rounding */
        ex = x16 - px; ey = y16 - py;
        assert(ex <= tol && ex >= -tol && ey <= tol && ey >= -tol);
    }
    { /* a plain north-up view at 1 px per metre: a pixel is one metre, its centre half a metre further, so the answer is within one metre */
        MdView v; int x, y; md_view_init(&v, 100, 200, 0, 256);
        assert(mf_unscreen_m(&v, W, H, W / 2 + 40, H / 2, &x, &y) && x >= 140 && x <= 141 && y >= 200 && y <= 201);   /* east of the centre is east */
        assert(mf_unscreen_m(&v, W, H, W / 2, H / 2 - 25, &x, &y) && x >= 100 && x <= 101 && y >= 225 && y <= 226);  /* the top of the screen is north */
        md_view_init(&v, 100, 200, 90, 256);                                            /* turned 90 degrees counter-clockwise: east is now at the top */
        assert(mf_unscreen_m(&v, W, H, W / 2, H / 2 - 25, &x, &y) && x >= 125 && x <= 126 && y >= 199 && y <= 201);
        assert(mf_unscreen_m(&v, W, H, W / 2 + 40, H / 2, &x, &y) && x >= 99 && x <= 101 && y >= 160 && y <= 161);
    }
}
static void test_bounds(void) {
    MdView v; int x, y, u;
    md_view_init(&v, 0, 0, 0, 256);
    assert(!mf_unscreen16(&v, W, H, -1, 0, &x, &y) && !mf_unscreen16(&v, W, H, W, 0, &x, &y) && !mf_unscreen16(&v, W, H, 0, H, &x, &y));
    v.zoom = 0; assert(!mf_unscreen16(&v, W, H, 5, 5, &x, &y));
    md_view_init(&v, 32760, 0, 0, 8);                       /* the far east edge at the lowest zoom lies beyond a scale 1 file's 16-bit coordinates, not beyond a scale 2 file's */
    assert(mf_unscreen_m(&v, W, H, W - 1, H / 2, &x, &y) && x > 32767 && !mr_to_units(1, x, &u) && mr_to_units(2, x, &u) && u == (x + 1) / 2);
    assert(mf_unscreen_m(&v, W, H, 0, H / 2, &x, &y) && x < 32760);
    md_view_init(&v, -32768 + 100, 0, 0, 8);
    assert(mf_unscreen_m(&v, W, H, 0, H / 2, &x, &y) && !mr_to_units(1, x, &u) && mr_to_units(2, x, &u));
    assert(mf_mul15(0, 32767) == 0 && mf_mul15(1 << 20, 32767) == (1 << 20) - 32 && mf_mul15(-(1 << 20), 32767) == -(1 << 20) + 32);
}
static void test_units(void) {
    int u = 0;
    assert(mr_to_units(1, 5, &u) && u == 5 && mr_to_units(1, -32768, &u) && u == -32768 && mr_to_units(1, 32767, &u) && u == 32767);
    assert(!mr_to_units(1, 32768, &u) && !mr_to_units(1, -32769, &u) && mr_from_units(1, -7) == -7 && mr_to_units(4, 10, &u) && u == 3 && mr_to_units(4, -10, &u) && u == -3 && !mr_to_units(4, 131072, &u) && mr_to_units(4, 131068, &u) && u == 32767 && mr_from_units(4, -7) == -28);
}
static void test_text(void) {
    char t[MR_TEXT_MAX]; md_u32 n;
    n = mr_text(t, MR_CAR, 12, -34, 0xabcdef01u); assert(n == strlen(t) && !strcmp(t, "GO c 12 -34 abcdef01"));
    n = mr_text(t, MR_BIKE, 0, 0, 0u); assert(!strcmp(t, "GO b 0 0 00000000") && n == 17);
    n = mr_text(t, MR_WALK, -32768, 32767, 0xffffffffu); assert(!strcmp(t, "GO w -32768 32767 ffffffff") && n == 26 && n < MR_TEXT_MAX);
    mr_text(t, 9, -1, 1, 0x1u); assert(!strcmp(t, "GO w -1 1 00000001"));
    mr_text(t, MR_WALK, -32768, -32768, 0xffffffffu); assert(strlen(t) == 27);
}
static void test_parse(void) {
    md_u8 b[MR_MAX_BYTES + 8]; MrRec r; md_u32 n, i; short pts[2 * 400];
    for (i = 0; i < 400; i++) { pts[2 * i] = (short)(i * 60); pts[2 * i + 1] = (short)(-(int)i * 50); }
    n = rec(b, 7, 0x11223344u, 1, pts, 3, 321);
    assert(n == 32 && mr_parse(1, b, n, &r) && r.seq == 7 && r.crc == 0x11223344u && r.n == 3 && r.length_m == 321 && mf_i16(r.pts + 4) == 60 && mf_i16(r.pts + 6) == -50);
    for (i = 0; i < n; i++) assert(!mr_parse(1, b, i, &r));                                  /* every short read */
    assert(!mr_parse(1, b, n + 1, &r)); assert(!mr_parse(1, b, n - 4, &r));
    n = rec(b, 1, 5, 1, pts, 400, 9999); assert(n == MR_MAX_BYTES && n == 1620 && mr_parse(1, b, n, &r) && r.n == 400);
    put16(b + 14, 401); assert(!mr_parse(1, b, 20 + 4 * 401, &r));                           /* over the cap */
    n = rec(b, 1, 5, 1, pts, 1, 1); assert(!mr_parse(1, b, n, &r));                          /* a route needs two points */
    n = rec(b, 1, 5, 1, pts, 0, 0); assert(!mr_parse(1, b, n, &r));
    n = rec(b, 1, 5, 2, pts, 2, 5); assert(!mr_parse(1, b, n, &r));                          /* no other kind of record exists: a failure is a status code, never this file */
    n = rec(b, 1, 5, 1, pts, 2, 5); b[13] = 1; assert(!mr_parse(1, b, n, &r));
    n = rec(b, 1, 5, 1, pts, 2, 5); b[0] = 'X'; assert(!mr_parse(1, b, n, &r));
    n = rec(b, 1, 5, 1, pts, 2, 5); memcpy(b, "RTE2", 4); assert(!mr_parse(1, b, n, &r));
    { short far[4] = { 0, 0, 129, 0 }; n = rec(b, 1, 5, 1, far, 2, 1); assert(!mr_parse(1, b, n, &r)); far[2] = 128; n = rec(b, 1, 5, 1, far, 2, 1); assert(mr_parse(1, b, n, &r));
      far[2] = 0; far[3] = -129; n = rec(b, 1, 5, 1, far, 2, 1); assert(!mr_parse(1, b, n, &r));
      far[0] = -32768; far[1] = 32767; far[2] = 32767; far[3] = -32768; n = rec(b, 1, 5, 1, far, 2, 1); assert(!mr_parse(1, b, n, &r)); }   /* extreme jumps never reach the renderer */
}
static void test_overlay_progress(void) {
    md_u8 b[MR_MAX_BYTES]; MrRec r; md_u32 pct, rem, n;
    short pts[] = {0,0,100,0,200,0,300,0,400,0};
    n = rec(b, 7, 0x11223344u, 1, pts, 5, 800);
    assert(mr_confirmed(1,b,n,7,0x11223344u,&r));
    assert(!mr_confirmed(1,b,n,8,0x11223344u,&r));
    assert(!mr_confirmed(1,b,n,7,0x11223345u,&r));
    assert(!mr_confirmed(1,b,n-1,7,0x11223344u,&r));
    assert(mr_confirmed(1,b,n,7,0x11223344u,&r));
    assert(mr_project(r.pts,r.n,1,r.length_m,0,0,5,0,0,&pct,&rem) && pct==0 && rem==800);
    assert(mr_project(r.pts,r.n,1,r.length_m,100*16,0,5,1,0,&pct,&rem) && pct==25 && rem==600);
    assert(mr_project(r.pts,r.n,1,r.length_m,200*16,0,5,1,25,&pct,&rem) && pct==50 && rem==400);
    assert(mr_project(r.pts,r.n,1,r.length_m,400*16,0,5,1,75,&pct,&rem) && pct==100 && rem==0);
    assert(!mr_project(r.pts,r.n,1,r.length_m,200*16,101*16,5,1,25,&pct,&rem));
    assert(!mr_project(r.pts,r.n,1,r.length_m,200*16,0,51,1,25,&pct,&rem));
    /* An out-and-back crossing prefers the leg consistent with previous progress. */
    { short loop[] = {0,0,100,0,200,0,100,0,0,0};
      n=rec(b,8,1,1,loop,5,400); assert(mr_parse(1,b,n,&r));
      assert(mr_project(r.pts,r.n,1,r.length_m,100*16,0,5,1,10,&pct,&rem) && pct==25);
      assert(mr_project(r.pts,r.n,1,r.length_m,100*16,0,5,1,60,&pct,&rem) && pct==75);
    }
}
static md_u32 ans(md_u8 *raw, md_u32 n, md_u32 seq0, md_u32 *code, md_u32 *seq) { return (md_u32)mr_answer(raw, n, seq0, code, seq); }
static void test_answer(void) {
    md_u8 raw[8]; md_u32 code = 0, seq = 0, c, n;
    memcpy(raw, "RRS1", 4); raw[4] = 0; raw[5] = 0; raw[6] = raw[7] = 0;
    assert(!ans(raw, 8, 0, &code, &seq));                                                 /* never written */
    raw[4] = 5; raw[5] = MR_OK; assert(ans(raw, 8, 0, &code, &seq) && code == MR_OK && seq == 5);
    assert(!ans(raw, 8, 5, &code, &seq));                                                 /* the sequence the band already saw: not an answer */
    raw[4] = 6; assert(ans(raw, 8, 5, &code, &seq) && seq == 6);                          /* any other different sequence is, also a wrap to a lower one */
    raw[4] = 1; assert(ans(raw, 8, 255, &code, &seq) && seq == 1);
    for (c = MR_OK; c <= MR_LAST; c++) { raw[5] = (md_u8)c; assert(ans(raw, 8, 0, &code, &seq) && code == c); assert(mr_title(c)[0] && mr_detail(c)); }
    raw[5] = 22; assert(ans(raw, 8, 0, &code, &seq) && code == MR_BAD_ANSWER);            /* a code from a newer phone app */
    raw[5] = 3; assert(ans(raw, 8, 0, &code, &seq) && code == MR_BAD_ANSWER);
    raw[5] = 0; assert(!ans(raw, 8, 0, &code, &seq));
    raw[5] = MR_OK; raw[4] = 0; assert(!ans(raw, 8, 0, &code, &seq));
    raw[4] = 9; raw[6] = 1; assert(!ans(raw, 8, 0, &code, &seq)); raw[6] = 0;
    for (n = 0; n < 8; n++) assert(!ans(raw, n, 0, &code, &seq));                         /* every short read, the empty file included */
    assert(!ans(raw, 9, 0, &code, &seq));
    raw[0] = 'X'; assert(!ans(raw, 8, 0, &code, &seq)); memcpy(raw, "RRS2", 4); assert(!ans(raw, 8, 0, &code, &seq));
    for (c = 0; c <= MR_LAST + 1; c++) assert(mr_detail(c) && mr_title(c));
    assert(mr_title(MR_E_TIMEOUT)[0] && mr_title(MR_E_FILE)[0] && !mr_detail(MR_OK)[0]);
}
static unsigned px565(const MdCanvas *c, int x, int y) { const md_u8 *p = c->pix + (unsigned)y * c->stride + (unsigned)x * 2u; return (unsigned)(p[0] | (p[1] << 8)); }
static void test_draw(void) {
    static md_u8 pix[W * H * 2] __attribute__((aligned(8))); MdCanvas c; MdView v; md_u8 pts[16]; int sx, sy, i, dots = 0, x, y;
    md_canvas(&c, pix, W, H, 16);
    md_view_init(&v, 0, 0, 0, 256);
    put16(pts, -60); put16(pts + 2, 0); put16(pts + 4, 0); put16(pts + 6, 0); put16(pts + 8, 0); put16(pts + 10, 60); put16(pts + 12, 0); put16(pts + 14, 0);
    memset(pix, 0, sizeof pix);
    assert(mr_draw(&c, &v, 1, pts, 3) >= 2 && mr_draw(&c, &v, 1, pts, 1) == 0 && mr_draw(&c, &v, 1, pts, 0) == 0);
    for (i = -50; i <= 50; i += 10) {                                                      /* the line passes through the projected points */
        assert(mf_screen16(&v, i * 16 > 0 ? 0 : i * 16, i > 0 ? i * 16 : 0, W, H, &sx, &sy));
        assert(px565(&c, sx, sy) == MR_COL);
    }
    for (y = 0; y < H; y++) for (x = 0; x < W; x++) dots += px565(&c, x, y) == MR_COL;
    assert(dots > 200 && dots < 3000);
    /* tap the drawn pixel on a rotated view: the inverse names a point on the line (the tap-to-route chain, band side) */
    md_view_init(&v, 10, 5, 70, 256); memset(pix, 0, sizeof pix); mr_draw(&c, &v, 1, pts, 3);
    assert(mf_screen16(&v, 0, 30 * 16, W, H, &sx, &sy));
    { int xm, ym; assert(mf_unscreen_m(&v, W, H, sx, sy, &xm, &ym) && xm >= -1 && xm <= 1 && ym >= 29 && ym <= 31); }
}
int main(void) {
    test_overlay_progress();
    test_inverse(); test_known_pin(); test_bounds(); test_units(); test_text(); test_parse(); test_answer(); test_draw();
    puts("maproute_test ok");
    return 0;
}
