/* Host tests of mapfile.h: the map file parser (fixtures from watch/mapbin.py, which writes them as MapFile.kt does)
   and the RGB565 renderer (nothing written outside the bitmap, for any view and any mutated file that passes). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "../mapfile.h"
#include "../mapui.h"

static const char *dir;
static unsigned char *load(const char *name, unsigned *size) {
    char path[512]; FILE *f; long n; unsigned char *b;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "rb"); assert(f);
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc((size_t)n + 1); assert(b);
    assert(fread(b, 1, (size_t)n, f) == (size_t)n); fclose(f);
    *size = (unsigned)n; return b;
}
static int parse_file(const char *name, MfMap *m) {
    unsigned n; unsigned char *b = load(name, &n); int r = mf_parse(m, b, n);
    if (r != MF_OK) free(b);
    return r;
}

enum { GUARD = 64, W = 256, H = 402 };
typedef struct { md_u8 mem[GUARD + W * H * 2 + GUARD] __attribute__((aligned(8))); MdCanvas c; } Guarded;
static void gopen(Guarded *g) { memset(g->mem, 0xa5, sizeof g->mem); md_canvas(&g->c, g->mem + GUARD, W, H, 16); }
static void gcheck(const Guarded *g) {
    unsigned i;
    for (i = 0; i < GUARD; i++) assert(g->mem[i] == 0xa5 && g->mem[GUARD + W * H * 2 + i] == 0xa5);
}
static unsigned count(const Guarded *g, md_u16 col) {
    unsigned i, n = 0;
    for (i = 0; i < W * H; i++) n += (md_u16)(g->c.pix[2 * i] | (g->c.pix[2 * i + 1] << 8)) == col;
    return n;
}
static void point(md_u8 *p, int x, int y) {
    p[0] = (md_u8)x; p[1] = (md_u8)((unsigned)x >> 8);
    p[2] = (md_u8)y; p[3] = (md_u8)((unsigned)y >> 8);
}
/* the per-row scanline fill the banded mf_areas replaced, kept as the reference it must match pixel for pixel */
static int ref_fraction12(int numerator, int denominator) {
    int result = 0, i;
    for (i = 0; i < 12; i++) { numerator *= 2; result *= 2; if (numerator >= denominator) { numerator -= denominator; result++; } }
    return result;
}
static void ref_areas(MdCanvas *c, const MdView *v, const MfMap *m) {
    md_u8 row[256];
    md_u32 y, off, k, x;
    if (c->w > sizeof(row)) return;
    for (y = 0; y < c->h; y++) {
        for (x = 0; x < c->w; x++) row[x] = 0;
        off = m->rings_off;
        for (k = 0; k < m->nrings; k++) {
            md_u32 role = m->buf[off], n = mf_u16(m->buf + off + 1u), j;
            const md_u8 *p = m->buf + off + 3u;
            int x0, y0;
            if (role == 0u && k) {
                for (x = 0; x < c->w; x++) { if (row[x]) mf_plot(c, (int)x, (int)y, MF_WATER_COL); row[x] = 0; }
            }
            mf_area_project(v, mf_i16(p + 4u * (n - 1u)), mf_i16(p + 4u * (n - 1u) + 2u), (int)c->w, (int)c->h, &x0, &y0);
            for (j = 0; j < n; j++) {
                int x1, y1;
                mf_area_project(v, mf_i16(p + 4u * j), mf_i16(p + 4u * j + 2u), (int)c->w, (int)c->h, &x1, &y1);
                if ((y0 <= (int)y && y1 > (int)y) || (y1 <= (int)y && y0 > (int)y)) {
                    int dy = y1 - y0, d = (int)y - y0, dx = x1 - x0;
                    int t = ref_fraction12(d < 0 ? -d : d, dy < 0 ? -dy : dy);
                    int cross = x0 + (dx / 4096) * t + ((dx % 4096) * t) / 4096;
                    if (cross < 0) cross = 0;
                    for (x = (md_u32)cross; x < c->w; x++) row[x] ^= 1u;
                }
                x0 = x1; y0 = y1;
            }
            off += 3u + n * 4u;
        }
        for (x = 0; x < c->w; x++) if (row[x]) mf_plot(c, (int)x, (int)y, MF_WATER_COL);
    }
}

static unsigned rng = 99;
static unsigned rnd(unsigned n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }

/* the per-pixel stroke and disc the span versions replaced, kept as the reference */
static void ref_aa_line(MdCanvas *c, int x0, int y0, int x1, int y1, md_u16 col, md_u32 width) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int horiz = dx >= dy, major = horiz ? dx : dy, step = horiz ? (x1 >= x0 ? 1 : -1) : (y1 >= y0 ? 1 : -1);
    int pos = (horiz ? y0 : x0) * 256, delta = major ? ((horiz ? y1 - y0 : x1 - x0) * 256) / major : 0;
    int at = horiz ? x0 : y0, i, k;
    if (width < 1u) width = 1u;
    if (width > 80u) width = 80u;
    for (i = 0; i <= major; i++, at += step, pos += delta) {
        int start = pos - ((int)width - 1) * 128, base = start >> 8;
        md_u32 frac = (md_u32)(start - base * 256);
        if (horiz) mf_edge(c, at, base, col, 256u - frac); else mf_edge(c, base, at, col, 256u - frac);
        for (k = 1; k < (int)width; k++) { if (horiz) mf_plot(c, at, base + k, col); else mf_plot(c, base + k, at, col); }
        if (horiz) mf_edge(c, at, base + (int)width, col, frac); else mf_edge(c, base + (int)width, at, col, frac);
    }
}
static void ref_disc(MdCanvas *c, int cx, int cy, int r, md_u16 col) {
    int y, x;
    for (y = -r; y <= r; y++) for (x = -r; x <= r; x++) if (x * x + y * y <= r * r) mf_plot(c, cx + x, cy + y, col);
}

int main(int argc, char **argv) {
    static Guarded g;
    MfMap m; MdView v; unsigned n, i, k; unsigned char *b; short *bb; const md_u8 *rcls;
    assert(argc == 2); dir = argv[1];

    /* the valid file: counts, length, boxes as mapbin.sample() made them */
    b = load("valid.bin", &n);
    assert(mf_parse(&m, b, n) == MF_OK);
    assert(m.nroads == 22 && m.nroute == 13 && m.length_m == 1200 && m.size == n && m.route_off == n - 13 * 4);
    assert(m.rminx == -400 && m.rmaxx == 300 && m.rminy == -300 && m.rmaxy == 200);
    assert(m.minx == -600 && m.maxx == 600 && m.miny == -480 && m.maxy == 480);
    /* every proper prefix is rejected, as truncated (or bad magic / short below 4 bytes) */
    for (i = 0; i < n; i++) { MfMap t; assert(mf_parse(&t, b, i) == MF_SHORT); }

    /* the corrupt fixtures */
    assert(parse_file("truncated.bin", &m) == MF_SHORT);
    assert(parse_file("header_only.bin", &m) == MF_SHORT);
    assert(parse_file("bad_magic.bin", &m) == MF_MAGIC);
    assert(parse_file("roads_overrun.bin", &m) != MF_OK);      /* the extra counted roads run into the route bytes: rejected, whichever check sees it first */
    assert(parse_file("route_overrun.bin", &m) == MF_SHORT);
    assert(parse_file("bad_class.bin", &m) == MF_BAD_CLASS);
    assert(parse_file("one_point.bin", &m) == MF_BAD_COUNT);
    assert(parse_file("long_segment.bin", &m) == MF_BAD_SEGMENT);
    assert(parse_file("no_route.bin", &m) == MF_NO_ROUTE);
    /* MAP4: coordinates are units of 4 m; the segment rule is in metres (33 units = 132 m) */
    assert(parse_file("scaled_long_segment.bin", &m) == MF_BAD_SEGMENT);
    assert(parse_file("scaled_bad_scale.bin", &m) == MF_BAD_COUNT);
    { MfMap sm; unsigned sn; unsigned char *sb = load("scaled.bin", &sn); short boxes[8]; md_u8 cls[1024]; Guarded sg; MdView sv; md_u32 deg;
      assert(mf_parse(&sm, sb, sn) == MF_OK && sm.scale == 4 && sm.nroute == 835 && sm.nroads == 2);
      assert(sm.rminx == -50000 && sm.rmaxx == 50000 && sm.rminy == 0 && sm.rmaxy == 0);
      assert(sm.maxx == 50000 && sm.minx == -50000);                                       /* the roads lie inside the route's box */
      mf_boxes(&sm, boxes); assert(boxes[0] == -10 && boxes[2] == 10);                      /* boxes stay in file units */
      mf_route_classes(&sm, boxes, cls); assert(cls[0] == 3);
      md_view_init(&sv, 40000, 0, 0, 256);                                                  /* 40 km east of the origin: the far end of the scale */
      gopen(&sg); assert(mf_render(&sg.c, &sv, &sm, boxes, cls) > 0); gcheck(&sg);
      assert(count(&sg, MF_ROUTE_COL) > 0);
      assert(mf_route_heading(&sm, 40000 * 16, 0, 0, 0, &deg));
      free(sb); }
    assert(parse_file("trailing.bin", &m) == MF_TRAILING);
    assert(parse_file("too_big.bin", &m) == MF_TOO_BIG);
    { unsigned sz; unsigned char *synthetic = load("synthetic.bin", &sz);
      assert(sz == MF_MAX_BYTES && mf_parse(&m, synthetic, sz) == MF_OK && m.nroads == 514 && m.nroute == 0);
      free(synthetic); }
    assert(strcmp(mf_error_text(MF_MISSING), "No map: send one from the phone") == 0);

    /* Route-free maps fit all geometry and can render without route data. */
    { MfMap area; unsigned char *ab = malloc(n); unsigned an = n - 13u * 4u;
      assert(ab); memcpy(ab, b, n); ab[6] = ab[7] = 0; memset(ab + 8, 0, 4);
      assert(mf_parse(&area, ab, an) == MF_OK && area.nroute == 0);
      assert(area.rminx == -600 && area.rmaxx == 600 && area.rminy == -480 && area.rmaxy == 480);
      mf_fit(&area, &v, 232); assert(v.cx == 0 && v.cy == 0);
      gopen(&g); assert(mf_render(&g.c, &v, &area, 0, 0) > 0); gcheck(&g);
      assert(count(&g, MF_ROUTE_COL) == 0);
      ab[8] = 1; assert(mf_parse(&area, ab, an) == MF_NO_ROUTE); free(ab);
      { md_u8 empty[20] = {'M','A','P','1'};
        assert(mf_parse(&area, empty, sizeof empty) == MF_OK);
        mf_fit(&area, &v, 232); assert(v.cx == 0 && v.cy == 0);
        assert(area.minx == 0 && area.maxx == 0 && area.miny == 0 && area.maxy == 0); }
    }

    /* MAP2 retains all MAP1 data and draws actual water records underneath roads and route. */
    { MfMap wm; unsigned wn, j; unsigned char *wb = load("water.bin", &wn);
      static Guarded reference; unsigned saved_rng = rng;
      assert(mf_parse(&wm, wb, wn) == MF_OK && wm.nroads == 22 && wm.nwater == 2 && wm.roads_off == 22);
      for (j = 0; j < wn; j++) { MfMap t; assert(mf_parse(&t, wb, j) != MF_OK); }
      mf_fit(&wm, &v, 232); gopen(&g);
      assert(mf_render(&g.c, &v, &wm, 0, 0) > 50 && count(&g, MF_WATER_COL) > 20);
      gcheck(&g);
      /* Compare the culled renderer to the original unconditional water drawing. */
      for (j = 0; j < 500; j++) {
          MfMap water = wm; md_u32 off, q;
          water.nroads = water.nroute = 0;
          md_view_init(&v, ((int)rnd(3000) - 1500) * 16, ((int)rnd(3000) - 1500) * 16,
                       rnd(360), 256); mf_level(&v, MF_FAR_LEVELS + rnd(MF_NZOOM - MF_FAR_LEVELS)); md_view_update(&v);   /* the far levels leave out streams */
          gopen(&g); gopen(&reference);
          mf_render(&g.c, &v, &water, 0, 0);
          memset(reference.c.pix, 0, W * H * 2);
          off = water.water_off;
          for (q = 0; q < water.nwater; q++) {
              md_u32 cls = water.buf[off], pts = water.buf[off + 1u];
              md_u32 width = (cls == 0u ? 12u : 5u) * (md_u32)v.zoom / 256u;
              if (width < (cls == 0u ? 4u : 2u)) width = cls == 0u ? 4u : 2u;
              mf_poly(&reference.c, &v, 1, water.buf + off + 2u, pts, MF_WATER_COL, width);
              off += 2u + pts * 4u;
          }
          gcheck(&g); gcheck(&reference);
          assert(memcmp(g.mem, reference.mem, sizeof g.mem) == 0);
      }
      rng = saved_rng; free(wb);
      assert(parse_file("water_bad_class.bin", &wm) == MF_BAD_CLASS);
      assert(parse_file("water_short.bin", &wm) == MF_SHORT);
      assert(parse_file("water_overrun.bin", &wm) != MF_OK);
      assert(parse_file("water_long_segment.bin", &wm) == MF_BAD_SEGMENT); }

    /* Filled shorelines, an island, and an overlapping water body inside the island. */
    { MfMap am; unsigned an, j; unsigned char *ab = load("areas.bin", &an);
      assert(mf_parse(&am, ab, an) == MF_OK && am.nrings == 3);
      for (j = 0; j < an; j++) { MfMap t; assert(mf_parse(&t, ab, j) != MF_OK); }
      md_view_init(&v, 0, 0, 0, 256); gopen(&g); mf_render(&g.c, &v, &am, 0, 0); gcheck(&g);
      assert((g.c.pix[(201 * W + 128) * 2] | (g.c.pix[(201 * W + 128) * 2 + 1] << 8)) == MF_BG_COL);
      assert((g.c.pix[(201 * W + 143) * 2] | (g.c.pix[(201 * W + 143) * 2 + 1] << 8)) == MF_WATER_COL);
      assert((g.c.pix[(201 * W + 178) * 2] | (g.c.pix[(201 * W + 178) * 2 + 1] << 8)) == MF_WATER_COL);
      md_view_init(&v, 0, 0, 45, 1024); gopen(&g); mf_render(&g.c, &v, &am, 0, 0); gcheck(&g);
      free(ab); }

    /* random rings (holes, overlaps, off-screen, partly off-screen) at random views: the banded fill equals the per-row one */
    { static Guarded ga, gb; static unsigned char rb[40000]; unsigned trial;
      for (trial = 0; trial < 150; trial++) {
          MfMap rm; unsigned off = 24, nr = 1 + rnd(8), q, e, role0 = 0; int cxm = (int)rnd(400) - 200, cym = (int)rnd(400) - 200;
          memcpy(rb, "MAP3", 4); memset(rb + 4, 0, 20); rb[6] = 2; rb[22] = (unsigned char)nr;   /* no roads, no water lines, nr rings, a 2-point route */
          for (q = 0; q < nr; q++) {
              unsigned nv = 3 + rnd(40), j; int rx = 20 + (int)rnd(500), ox = cxm + (int)rnd(300) - 150, oy = cym + (int)rnd(300) - 150;
              rb[off] = q == 0 ? 0 : (unsigned char)(rnd(3) == 0 ? 0 : 1); role0 += rb[off] == 0; rb[off + 1] = (unsigned char)(nv & 255); rb[off + 2] = (unsigned char)(nv >> 8); off += 3;
              for (j = 0; j < nv; j++) {
                  int rr = rx / 2 + (int)rnd((unsigned)rx); int px = ox + rr * (int)(md_cos(j * 360 / nv)) / 32767, py = oy + rr * (int)(md_sin(j * 360 / nv)) / 32767;
                  rb[off] = (unsigned char)(px & 255); rb[off + 1] = (unsigned char)((px >> 8) & 255); rb[off + 2] = (unsigned char)(py & 255); rb[off + 3] = (unsigned char)((py >> 8) & 255); off += 4;
              }
          }
          for (e = 0; e < 2; e++) { rb[off++] = 0; rb[off++] = 0; rb[off++] = 0; rb[off++] = 0; }   /* the route: two points at the origin */
          rm.buf = rb; rm.nrings = nr; rm.rings_off = 24;
          v.cx = ((int)rnd(600) - 300) * 16; v.cy = ((int)rnd(600) - 300) * 16; v.angle = rnd(360); mf_level(&v, rnd(MF_NZOOM)); md_view_update(&v);
          gopen(&ga); gopen(&gb); memset(ga.c.pix, 0, W * H * 2); memset(gb.c.pix, 0, W * H * 2);
          mf_areas(&ga.c, &v, &rm); ref_areas(&gb.c, &v, &rm); gcheck(&ga); gcheck(&gb);
          assert(memcmp(ga.mem, gb.mem, sizeof ga.mem) == 0);
      } }

    /* fit: the whole route in 232 px, north up, centred on the route's middle */
    assert(mf_parse(&m, b, n) == MF_OK);
    k = mf_fit(&m, &v, 232);
    assert(v.angle == 0 && v.cx == -50 * 16 && v.cy == -50 * 16);
    assert(700u * mf_zooms[k] <= (232u * 256u) << mf_zsh[k] && (k == MF_NZOOM - 1u || 700u * mf_zooms[k + 1u] > (232u * 256u) << mf_zsh[k + 1u]));
    assert(mf_fit_level(0, 0, 232) == MF_NZOOM - 1u && mf_fit_level(60000, 10, 232) == 3u && mf_fit_level(500000, 10, 232) == 0);   /* 60 km needs index 3 (1/512 px per metre); 500 km the farthest */

    /* Map, route, position; skip steps that are unavailable. */
    assert(mf_recentre_next(0, 1, 1) == 1u && mf_recentre_next(1, 1, 1) == 2u && mf_recentre_next(2, 1, 1) == 3u && mf_recentre_next(3, 1, 1) == 1u);
    assert(mf_recentre_next(1, 0, 1) == 3u && mf_recentre_next(1, 1, 0) == 2u && mf_recentre_next(2, 1, 0) == 1u && mf_recentre_next(1, 0, 0) == 1u);
    { int cx, cy; md_u32 l0 = mf_fit_box(-350, -350, 350, 350, 0, 232, &cx, &cy), l45;
      assert(cx == 0 && cy == 0 && l0 == mf_fit_level(701, 701, 232));
      l45 = mf_fit_box(-350, -350, 350, 350, 45, 232, &cx, &cy); assert(l45 <= l0);                          /* turned 45 degrees the square needs more room */
      l0 = mf_fit_box(100, 200, 1100, 400, 90, 232, &cx, &cy); assert(cx == 600 * 16 && cy == 300 * 16 && l0 == mf_fit_level(201, 1001, 232)); }

    /* the zoom-out limit: the fit level of the whole map's box, one level farther, never the far levels for a town-sized map */
    { md_u32 zm = mf_zmin(&m, 232), kf = mf_fit_level((md_u32)(m.maxx - m.minx), (md_u32)(m.maxy - m.miny), 232);
      assert(zm + 1u == kf && zm >= MF_FAR_LEVELS);
      m.minx = -250; m.maxx = 250; m.miny = -250; m.maxy = 250;     /* a tiny map is treated as 500 m across */
      assert(mf_zmin(&m, 232) == mf_fit_level(500, 500, 232) - 1u);
      m.minx = -250000; m.maxx = 250000;                                /* 500 km: the farthest far level */
      assert(mf_zmin(&m, 232) == 0u); }
    assert(mf_parse(&m, b, n) == MF_OK);

    /* the route is drawn on top, in its colour; roads of every class appear */
    bb = malloc(m.nroads * 8u); mf_boxes(&m, bb);
    { md_u8 *rc = malloc(m.nroute), *rc0 = malloc(m.nroute); md_u32 q, wide = 0;       /* the class under each route segment: same with and without boxes */
      mf_route_classes(&m, bb, rc); mf_route_classes(&m, 0, rc0);
      assert(memcmp(rc, rc0, m.nroute) == 0);
      for (q = 0; q + 1u < m.nroute; q++) { assert(rc[q] <= 3u); if (rc[q] < 3u) wide++; }
      assert(wide > 0u);                                                              /* the sample route runs along streets */
      rcls = rc; free(rc0); }
    gopen(&g);
    assert(mf_render(&g.c, &v, &m, bb, rcls) > 50);
    gcheck(&g);
    assert(count(&g, MF_BG_COL) > W * H / 2);  /* the map background is true black */
    assert(count(&g, MF_ROUTE_COL) > 300 && count(&g, mf_col[0]) > 50 && count(&g, mf_col[1]) > 20 && count(&g, mf_col[2]) > 300 && count(&g, mf_col[3]) > 10);
    { int sx, sy; assert(mf_screen(&v, 0, 0, W, H, &sx, &sy));                       /* (0,0) is on the route: orange */
      assert((md_u16)(g.c.pix[(sy * W + sx) * 2] | (g.c.pix[(sy * W + sx) * 2 + 1] << 8)) == MF_ROUTE_COL);
      assert(!mf_screen(&v, 5000, 0, W, H, &sx, &sy)); }
    /* A diagonal has blended edge pixels, while its solid centre keeps the road colour. */
    { md_u16 a; gopen(&g); memset(g.c.pix, 0, W * H * 2);
      mf_aa_line(&g.c, 20, 20, 80, 43, 0xffffu, 2);
      a = (md_u16)(g.c.pix[(21 * W + 21) * 2] | (g.c.pix[(21 * W + 21) * 2 + 1] << 8));
      assert(a != 0 && a != 0xffffu && count(&g, 0xffffu) > 40); gcheck(&g); }
    /* Fixed-size red pin with a pointed geographic anchor and a white centre. */
    { int x, y; unsigned red = 0; MuRefLabel used[2], next;
      gopen(&g); memset(g.c.pix, 0, W * H * 2); mu_ref_pin(&g.c, 100, 200);
      for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
          md_u16 c = (md_u16)(g.c.pix[(y * W + x) * 2] | (g.c.pix[(y * W + x) * 2 + 1] << 8));
          if (c) { assert(x >= 86 && x <= 114 && y >= 200 - MU_PIN_H && y <= 202); if (c == MU_PIN_RED) red++; }
      }
      assert(red > 100 && count(&g, MU_GREEN) == 0); gcheck(&g);
      assert(!mu_ref_labels_visible(mf_zooms[MF_NZOOM - 5]));
      assert(mu_ref_labels_visible(mf_zooms[MF_NZOOM - 4]));
      assert(mu_ref_labels_visible(mf_zooms[MF_NZOOM - 1]));
      assert(mu_ref_label(H, 100, 180, used, 0, &used[0]));
      assert(mu_ref_label(H, 105, 185, used, 1, &used[1])); /* below when above collides */
      assert(!mu_ref_label(H, 100, 180, used, 2, &next));
      assert(!mu_ref_label(H, 100, 25, used, 0, &next)); /* reserved for header */
    }
    /* Off-screen centrelines must retain the same visible stroke as an unclipped
       line, including all four diagonal directions and strokes beside an edge. */
    { static Guarded ref; static const int ends[][4] = {
        {-140, -50, 20, 30}, {-140, 50, 20, -30},
        {140, -50, -20, 30}, {140, 50, -20, -30},
        {-132, -60, -132, 60}, {132, -60, 132, 60}
      }; md_u8 p[12]; unsigned j; MdView view;
      md_view_init(&view, 0, 0, 0, 256);
      for (j = 0; j < sizeof ends / sizeof ends[0]; j++) {
          int x0, y0, x1, y1;
          point(p, ends[j][0], ends[j][1]); point(p + 4, ends[j][2], ends[j][3]);
          assert(md_project(&view, ends[j][0], ends[j][1], W, H, &x0, &y0));
          assert(md_project(&view, ends[j][2], ends[j][3], W, H, &x1, &y1));
          gopen(&g); gopen(&ref); memset(g.c.pix, 0, W * H * 2); memset(ref.c.pix, 0, W * H * 2);
          mf_poly(&g.c, &view, 1, p, 2, 0xffffu, 12);
          mf_aa_line(&ref.c, x0, y0, x1, y1, 0xffffu, 12);
          assert(memcmp(g.c.pix, ref.c.pix, W * H * 2) == 0); gcheck(&g);
      }
      /* A terminal end stops at its centreline endpoint, while a bend is joined. */
      point(p, -30, 0); point(p + 4, 0, 0);
      gopen(&g); memset(g.c.pix, 0, W * H * 2);
      mf_poly(&g.c, &view, 1, p, 2, 0xffffu, 12);
      assert(g.c.pix[(H / 2 * W + W / 2 + 1) * 2] == 0); gcheck(&g);
      point(p + 8, 0, -30);
      mf_poly(&g.c, &view, 1, p, 3, 0xffffu, 12);
      assert(g.c.pix[((H / 2 - 3) * W + W / 2 + 3) * 2] != 0); gcheck(&g);
      /* A join must not make the road's antialiased boundary fully solid. */
      point(p, -100, 0); point(p + 8, 100, 0);
      { unsigned width;
        for (width = 5; width <= 80; width++) {
            int y = H / 2 + (int)width / 2 + (width & 1u ? 1 : 0);
            const md_u8 *edge;
            gopen(&g); memset(g.c.pix, 0, W * H * 2);
            mf_poly(&g.c, &view, 1, p, 3, 0xffffu, width);
            edge = g.c.pix + (y * W + W / 2) * 2;
            if (width & 1u) assert(edge[0] == 0 && edge[1] == 0);
            else assert(edge[0] != 255 || edge[1] != 255);
            gcheck(&g);
        }
      }
    }
    /* strokes and discs: the span versions equal the per-pixel ones, for any width, direction and position (also partly or wholly off the canvas) */
    { static Guarded ga, gb; unsigned n, saved = rng;                                                  /* the later tests keep their random samples */
      for (n = 0; n < 4000; n++) {
          int x0 = (int)rnd(W + 200) - 100, y0 = (int)rnd(H + 200) - 100, x1 = (int)rnd(W + 200) - 100, y1 = (int)rnd(H + 200) - 100;
          md_u32 w = 1u + rnd(80); md_u16 col = (md_u16)(0x1234u + n);
          if (n % 3 == 0) { x1 = x0 + (int)rnd(9) - 4; }                                                    /* near vertical */
          if (n % 3 == 1) { y1 = y0 + (int)rnd(9) - 4; }                                                    /* near horizontal */
          gopen(&ga); gopen(&gb); memset(ga.c.pix, 0x31, W * H * 2); memset(gb.c.pix, 0x31, W * H * 2);
          mf_aa_line(&ga.c, x0, y0, x1, y1, col, w); ref_aa_line(&gb.c, x0, y0, x1, y1, col, w);
          assert(memcmp(ga.c.pix, gb.c.pix, W * H * 2) == 0); gcheck(&ga);
          { int r = 1 + (int)rnd(40);
            mf_disc(&ga.c, x0, y0, r, col); ref_disc(&gb.c, x0, y0, r, col);
            assert(memcmp(ga.c.pix, gb.c.pix, W * H * 2) == 0); gcheck(&ga); }
      }
      rng = saved; }
    /* culling by boxes gives the same picture as drawing everything */
    { static Guarded g2; unsigned views;
      for (views = 0; views < 300; views++) {
          v.cx = ((int)rnd(3000) - 1500) * 16 + (int)rnd(16); v.cy = ((int)rnd(3000) - 1500) * 16; v.angle = rnd(360);
          mf_level(&v, rnd(MF_NZOOM)); md_view_update(&v);
          gopen(&g); gopen(&g2);
          mf_render(&g.c, &v, &m, bb, rcls); mf_render(&g2.c, &v, &m, 0, rcls);
          gcheck(&g); gcheck(&g2);
          assert(memcmp(g.mem, g2.mem, sizeof g.mem) == 0);
      } }
    /* clamp keeps the centre within the box plus the margin */
    v.cx = 40000 * 16; v.cy = -40000 * 16; mf_clamp(&m, &v, 500);
    assert(v.cx == 1100 * 16 && v.cy == -980 * 16);
    /* scale bar */
    { md_u32 px, len = mf_scale(256, 0, 100, &px); assert(len == 100 && px == 100);
      len = mf_scale(8, 0, 100, &px); assert(len == 2000 && px == 62);
      len = mf_scale(1024, 0, 100, &px); assert(len == 20 && px == 80); }
    /* the pan follows the finger and the clamp keeps it */
    mf_fit(&m, &v, 232); { int x0 = v.cx; md_pan(&v, 10, 0); assert(v.cx < x0); }

    /* mutation fuzz: random bytes changed in the valid file; whatever passes is drawn without a write outside the bitmap */
    { unsigned char *t = malloc(n); unsigned round, ok = 0;
      for (round = 0; round < 20000; round++) {
          MfMap tm; unsigned j, flips = 1 + rnd(6);
          memcpy(t, b, n);
          for (j = 0; j < flips; j++) { unsigned at = rnd(n); if (rnd(2)) t[at] = (unsigned char)rnd(256); else t[at] ^= (unsigned char)(1u << rnd(4)); }   /* any byte, or a small change that keeps most segments short */
          if (mf_parse(&tm, t, n - (rnd(4) == 0 ? rnd(n) : 0)) == MF_OK) {
              short *tb = malloc(tm.nroads * 8u + 8u); mf_boxes(&tm, tb);
              v.cx = ((int)rnd(2000) - 1000) * 16; v.cy = ((int)rnd(2000) - 1000) * 16; v.angle = rnd(360); mf_level(&v, rnd(MF_NZOOM)); md_view_update(&v);
              gopen(&g); mf_render(&g.c, &v, &tm, tb, 0); gcheck(&g); free(tb); ok++;
          }
      }
      printf("mapfile_test: %u of 20000 mutated files passed and were drawn\n", ok); assert(ok > 1000); free(t); }

    /* the largest file the builder may send: parses, and draws at every zoom */
    { MfMap fm; unsigned fn; unsigned char *f = load("full.bin", &fn); short *fb;
      assert(fn <= MF_MAX_BYTES && fn > MF_MAX_BYTES - 1000u);
      assert(mf_parse(&fm, f, fn) == MF_OK);
      fb = malloc(fm.nroads * 8u); mf_boxes(&fm, fb);
      for (k = 0; k < MF_NZOOM; k++) { md_view_init(&v, 0, 0, 30, 256); mf_level(&v, k); md_view_update(&v); gopen(&g); mf_render(&g.c, &v, &fm, fb, 0); gcheck(&g); }
      free(fb); free(f); }
    /* the drawn controls (mapui.h): hit zones, and every icon/ring state drawn inside the bitmap */
    { md_u8 b[MU_VIEW_BYTES]; md_u32 zl = 99, an = 99; int x = 0, y = 0; MfMap mm; mm.nroads = 5; mm.length_m = 1200; mm.nroute = 13;
      mu_view_pack(b, 9, 345, -1234, 5678, mu_map_key(&mm, 876));
      assert(mu_view_unpack(b, mu_map_key(&mm, 876), &zl, &an, &x, &y) && zl == 9 && an == 345 && x == -1234 && y == 5678);
      assert(!mu_view_unpack(b, mu_map_key(&mm, 877), &zl, &an, &x, &y));
      b[2] = (md_u8)MF_NZOOM; assert(!mu_view_unpack(b, mu_map_key(&mm, 876), &zl, &an, &x, &y));
      b[2] = 9; b[4] = 0x68; b[5] = 1; assert(!mu_view_unpack(b, mu_map_key(&mm, 876), &zl, &an, &x, &y));
      b[4] = 0; b[5] = 0; mu_put32(b + 12, 1000000u); assert(mu_view_unpack(b, mu_map_key(&mm, 876), &zl, &an, &x, &y) && x == 1000000);   /* 62 km: a scaled map */
      mu_put32(b + 12, 17000000u); assert(!mu_view_unpack(b, mu_map_key(&mm, 876), &zl, &an, &x, &y)); }
    /* a ring vertex 200 km from a highest-zoom view must project far off screen on the right side, not wrap */
    { MdView ov; int sx = 0, sy = 0; md_view_init(&ov, 0, 0, 0, MD_ZOOM_MAX);
      mf_area_project(&ov, 200000, 0, 240, 240, &sx, &sy); assert(sx > 240);
      mf_area_project(&ov, -200000, 0, 240, 240, &sx, &sy); assert(sx < 0);
      mf_area_project(&ov, 0, 200000, 240, 240, &sx, &sy); assert(sy < 0); }
    assert(mu_hit(0, 402, 32, 38) == MU_GEAR && mu_hit(0, 402, 224, 38) == MU_EXIT && mu_hit(0, 402, 128, 38) == MU_RING && mu_hit(0, 402, 84, 38) == MU_GEAR && mu_hit(0, 402, 85, 38) == MU_RING && mu_hit(0, 402, 170, 38) == MU_EXIT);
    assert(mu_hit(0, 402, 32, 100) == MU_NONE && mu_hit(0, 402, 100, 150) == MU_NONE);
    assert(mu_hit_offline(0, 0, 402, 20, 320) == MU_ZIN && mu_hit_offline(0, 0, 402, 20, 380) == MU_ZOUT && mu_hit_offline(0, 0, 402, 70, 300) == MU_NONE && mu_hit(0, 402, 20, 200) == MU_NONE);
    assert(mu_hit_offline(0, 0, 256, 20, 170) == MU_ZIN && mu_hit_offline(0, 0, 256, 20, 240) == MU_ZOUT);        /* a shorter picture keeps the zoom column at its bottom */
    assert(mu_hit(1, 402, 25, 30) == MU_CLOSE && mu_hit(1, 402, 128, 30) == MU_CLOSE && mu_hit(1, 402, 255, 0) == MU_SETTINGS && mu_hit(1, 402, 255, 61) == MU_SETTINGS);
    assert(mu_hit(4,402,128,100)==MU_SET_TIMEOUT && mu_hit(4,402,128,220)==MU_SET_MUSIC);
    assert(mu_hit(5,402,128,80)==MU_SET_ROW0 && mu_hit(5,402,128,390)==MU_SET_MORE && mu_hit(5,402,128,30)==MU_CLOSE);
    assert(mu_hit(1, 402, 35, 149) == MU_TAB_VIEW && mu_hit(2, 402, 120, 149) == MU_TAB_TRACK && mu_hit(1, 402, 35, 150) == MU_NONE && mu_hit(3, 402, 210, 109) == MU_TAB_PACE && mu_hit(3, 402, 128, 110) == MU_MODE);
    assert(mu_hit(1, 402, 35, 82) == MU_TAB_VIEW && mu_hit(1, 402, 120, 82) == MU_TAB_TRACK && mu_hit(1, 402, 210, 82) == MU_TAB_PACE);
    assert(mu_hit(1, 402, 35, 358) == MU_ROTL && mu_hit(1, 402, 97, 358) == MU_FIT && mu_hit(1, 402, 159, 358) == MU_NORTH && mu_hit(1, 402, 221, 358) == MU_ROTR);
    assert(mu_hit_offline(2, 1, 402, 35, 358) == MU_REVERSE && mu_hit_offline(2, 1, 402, 97, 358) == MU_PLAY && mu_hit_offline(2, 1, 402, 159, 358) == MU_STOP && mu_hit_offline(2, 1, 402, 221, 358) == MU_FORWARD);
    assert(mu_hit_offline(2, 0, 402, 97, 358) == MU_DEAD);
    assert(mu_hit(1, 402, 0, 401) == MU_ROTL && mu_hit(1, 402, 255, 401) == MU_ROTR);
    assert(mu_hit(1, 402, 64, MU_BOTTOM(402) - 6) == MU_FIT && mu_hit(1, 402, 64, MU_BOTTOM(402) - 7) == MU_NONE);
    assert(mu_hit_offline(3, 1, 402, 30, 125) == MU_MODE && mu_hit_offline(3, 1, 402, 50, 300) == MU_PACE_DN && mu_hit_offline(3, 1, 402, 200, 300) == MU_PACE_UP);
    assert(mu_hit(1, 402, 128, 200) == MU_NONE && mu_hit(2, 402, 128, 200) == MU_NONE);
    assert(mu_hit(3, 256, 30, 120) == MU_MODE && mu_hit(3, 256, 30, 210) == MU_PACE_DN);
    assert(mu_hit(1, 402, -1, 0) == MU_NONE && mu_hit(1, 402, 256, 0) == MU_NONE);
    { unsigned menu, pct, spx; md_u32 grey_a = 0, grey_b = 0;
      for (menu = 0; menu < 7; menu++) for (pct = 0; pct <= 101; pct += 1) for (spx = 0; spx < 101; spx += 25) {
          gopen(&g); mu_draw(&g.c, (int)menu, pct * 7u, pct, pct != 50, spx, 0); gcheck(&g);
      }
      gopen(&g); mu_draw(&g.c, 0, 0, 25, 1, 40, 0); { md_u32 i; for (i = 0; i < W * H; i++) grey_a += (g.mem[GUARD + i * 2 + 1] << 8 | g.mem[GUARD + i * 2]) == MU_GREEN; }
      gopen(&g); mu_draw(&g.c, 0, 0, 75, 1, 40, 0); { md_u32 i; for (i = 0; i < W * H; i++) grey_b += (g.mem[GUARD + i * 2 + 1] << 8 | g.mem[GUARD + i * 2]) == MU_GREEN; }
      assert(grey_a > 50 && grey_b > 2 * grey_a); }                            /* the green arc is longer at 75 % than at 25 % */
    /* the closed header's controls sit on grey circles (gear, X, ring), the open menu does not change; outside them the map survives */
    { gopen(&g); memset(g.c.pix, 0, W * H * 2); mu_draw(&g.c, 0, 0, 0, 0, 0, 0);
      assert((g.c.pix[(MU_HY * W + 40 + 24) * 2] | (g.c.pix[(MU_HY * W + 40 + 24) * 2 + 1] << 8)) == MU_DARK);      /* right of the gear's teeth, still inside its circle */
      assert((g.c.pix[(MU_HY * W + 216 + 24) * 2] | (g.c.pix[(MU_HY * W + 216 + 24) * 2 + 1] << 8)) == MU_DARK);
      assert((g.c.pix[(MU_HY * W + 128) * 2] | (g.c.pix[(MU_HY * W + 128) * 2 + 1] << 8)) == MU_DARK);  /* the text's box, as high as the circles */
      assert((g.c.pix[((MU_HY - MU_BTN_R) * W + 128) * 2] | (g.c.pix[((MU_HY - MU_BTN_R) * W + 128) * 2 + 1] << 8)) == MU_DARK);
      assert((g.c.pix[((MU_HY - MU_BTN_R - 1) * W + 128) * 2] | (g.c.pix[((MU_HY - MU_BTN_R - 1) * W + 128) * 2 + 1] << 8)) == 0);
      assert((g.c.pix[((MU_HY + MU_BTN_R) * W + 128) * 2] | (g.c.pix[((MU_HY + MU_BTN_R) * W + 128) * 2 + 1] << 8)) == 0);
      assert((g.c.pix[((MU_HY - MU_BTN_R) * W + MU_TBOX_X0) * 2] | (g.c.pix[((MU_HY - MU_BTN_R) * W + MU_TBOX_X0) * 2 + 1] << 8)) == 0);   /* a rounded corner */
    }
    /* Rounded control corners blend into the underlying map instead of stair-stepping. */
    { int x,y,partial=0; gopen(&g); memset(g.c.pix,0,W*H*2); mu_rbox_col(&g.c,20,20,100,80,18,MU_WHITE);
      for (y=20;y<40;y++) for(x=20;x<40;x++) { int p=(y*W+x)*2; unsigned col=g.c.pix[p] | (g.c.pix[p+1]<<8); if (col && col!=MU_WHITE) partial++; }
      assert(partial>0); gcheck(&g);
    }
    { int kind; for (kind=1;kind<=3;kind++) { int x,y,partial=0; gopen(&g); memset(g.c.pix,0,W*H*2);
        mu_popup(&g.c,kind,70,1);
        for (y=0;y<H;y++) for(x=0;x<W;x++) { int p=(y*W+x)*2; unsigned col=g.c.pix[p] | (g.c.pix[p+1]<<8);
            if (col && col!=MU_DARK && col!=0x1082u) partial++; }
        assert(partial>0); gcheck(&g);
    } }
    /* the scale bar has a black outline under its white line */
    { gopen(&g); memset(g.c.pix, 0xff, W * H * 2); mu_draw(&g.c, 0, 0, 0, 0, 80, 0);
      { int yy = MU_SCALE_Y(H), xx = MU_SCALE_RIGHT - 40; assert((g.c.pix[(yy * W + xx) * 2] | (g.c.pix[(yy * W + xx) * 2 + 1] << 8)) == MU_WHITE);
        assert((g.c.pix[((yy + 2) * W + xx) * 2] | (g.c.pix[((yy + 2) * W + xx) * 2 + 1] << 8)) != MU_WHITE); } }
    /* Progress remains visible above each menu, without altering the map below it. */
    { static Guarded other; int menu, x, y;
      for (menu = 0; menu < 4; menu++) {
        gopen(&g); gopen(&other); mu_draw(&g.c, menu, 0, 0, 0, 0, 0); mu_draw(&other.c, menu, 0, 75, 1, 0, 0);
        for (y = 0; y < MU_BAR_H; y++) for (x = 0; x < W; x++) {
          unsigned col = other.c.pix[(y * W + x) * 2] | (other.c.pix[(y * W + x) * 2 + 1] << 8);
          assert(col == (x < W * 3 / 4 ? MU_GREEN : MU_TRACK));
        }
        assert(memcmp(g.c.pix + MU_BAR_H * W * 2, other.c.pix + MU_BAR_H * W * 2, (H - MU_BAR_H) * W * 2) == 0);
        gcheck(&g); gcheck(&other);
      } }
    /* The disabled Track row retains all four legible icons on dark tiles. */
    { int x, y = MU_BOTTOM(H) + 38; const int centers[] = { 35, 97, 159, 221 };
      gopen(&g); mu_draw(&g.c, 2, 0, 0, 0, 0, 0); mu_track_disabled(&g.c);
      for (x = 0; x < 4; x++) {
          int p = (y * W + centers[x]) * 2;
          assert((g.c.pix[p] | (g.c.pix[p + 1] << 8)) == 0xad55u);
      }
      assert((g.c.pix[((y - 20) * W + 97) * 2] | (g.c.pix[((y - 20) * W + 97) * 2 + 1] << 8)) == MU_DARK);
      gcheck(&g);
    }
    /* Transport glyphs stay centred in their tiles and have blended edge pixels. */
    { int play; for (play = 0; play <= 1; play++) { int x, y, left = W, right = 0, top = H, bottom = 0, blended = 0;
        gopen(&g); memset(g.c.pix, 0, W * H * 2); mu_transport(&g.c, 97, 200, play, MU_WHITE);
        for (y = 180; y < 220; y++) for (x = 75; x < 120; x++) {
            unsigned col = g.c.pix[(y * W + x) * 2] | (g.c.pix[(y * W + x) * 2 + 1] << 8);
            if (col) { if (x < left) left = x; if (x > right) right = x; if (y < top) top = y; if (y > bottom) bottom = y; if (col != MU_WHITE) blended++; }
        }
        assert(left >= 86 && right <= 108 && top >= 188 && bottom <= 211 && blended > 0);
        assert(left + right >= 192 && left + right <= 195 && top + bottom >= 398 && top + bottom <= 401);
        gcheck(&g);
    } }
    /* A partially filled ring has blended green edge pixels against black. */
    { unsigned i, blended = 0; gopen(&g); memset(g.c.pix, 0, W * H * 2); mu_progress(&g.c, 128, MU_HY, 50);
      for (i = 0; i < W * H; i++) { unsigned col = g.c.pix[i * 2] | (g.c.pix[i * 2 + 1] << 8);
          if ((col & 0xf81f) == 0 && (col & 0x07e0) != 0 && col != MU_GREEN) blended++; }
      assert(blended > 0); }
    /* Map pixels outside the actual controls survive in both header states. */
    { unsigned menu; for (menu = 0; menu < 2; menu++) {
        gopen(&g); mf_plot(&g.c, 120, 5, MF_WATER_COL); mu_draw(&g.c, menu, 0, 0, 0, 0, 0);
        assert((g.c.pix[(5 * W + 120) * 2] | (g.c.pix[(5 * W + 120) * 2 + 1] << 8)) == MF_WATER_COL);
    } }
    /* the sub-metre projection equals the metre one for whole metres, and moves by the right fraction between them */
    { unsigned k; for (k = 0; k < 2000; k++) {
        int x = (int)rnd(400) - 200, y = (int)rnd(400) - 200, a, b2, c2, d2, e1, e2, f1, f2;
        v.cx = ((int)rnd(600) - 300) * 16 + (int)rnd(16); v.cy = ((int)rnd(600) - 300) * 16 + (int)rnd(16); v.angle = rnd(360);
        mf_level(&v, rnd(MF_NZOOM)); md_view_update(&v);
        { int r1 = mf_screen(&v, x, y, 256, 402, &a, &b2), r2 = mf_screen16(&v, x * 16, y * 16, 256, 402, &c2, &d2);
          if (r1 != r2) assert(a - c2 <= 1 && c2 - a <= 1 && b2 - d2 <= 1 && d2 - b2 <= 1 && (a <= 1 || a >= 254 || b2 <= 1 || b2 >= 400));    /* the two round the sub-pixel differently: only a pixel on the border may differ */
          if (r1 && r2) assert(a - c2 <= 1 && c2 - a <= 1 && b2 - d2 <= 1 && d2 - b2 <= 1); }
        /* eight sixteenths = half a metre: between the neighbours, never more than a pixel outside them */
        (void)(mf_screen16(&v, x * 16, y * 16, 4096, 4096, &e1, &f1), mf_screen16(&v, x * 16 + 8, y * 16, 4096, 4096, &e2, &f2));
        { int ex = e2 - e1, ey = f2 - f1, bx = (int)v.zoom / 512 + 2; assert(ex <= bx && ex >= -bx && ey <= bx && ey >= -bx); }
    } }
    /* far levels: a unit is 2^sh metres; the 22 levels, the glide number, the projection, the pan, the scale bar and the picks */
    { MdView fv; md_u32 k, px, len; int sx, sy, x, y;
      for (k = 0; k < MF_NZOOM; k++) { md_view_init(&fv, 0, 0, 0, 256); mf_level(&fv, k); { md_u32 e = mf_zoom_q16(&fv); MdView g2 = fv; mf_set_zoom_q16(&g2, e); assert(g2.zoom == fv.zoom && g2.sh == fv.sh); }
          if (k) { MdView p2 = fv; md_view_init(&p2, 0, 0, 0, 256); mf_level(&p2, k - 1u); assert(mf_zoom_q16(&p2) < mf_zoom_q16(&fv)); } }
      md_view_init(&fv, 0, 0, 0, 256); mf_level(&fv, 0); md_view_update(&fv);                      /* 1/4096 px per metre: 200 km are 48 px */
      assert(fv.sh == 7 && md_project(&fv, 200000, 0, 240, 240, &sx, &sy) && sx == 168 && sy == 120);
      assert(md_project(&fv, -200000, 100000, 240, 240, &sx, &sy) && sx == 71 && sy == 96);
      assert(mf_screen16(&fv, 200000 * 16, 0, 240, 240, &sx, &sy) && sx == 168);
      assert(!md_project(&fv, 3000000, 0, 240, 240, &sx, &sy));                                    /* beyond MD_FAR units */
      x = fv.cx; md_pan(&fv, 10, 0); assert(fv.cx < x && x - fv.cx > 40000 * 16 && x - fv.cx < 41000 * 16);   /* 10 px = 41 km */
      assert(!mf_unscreen16(&fv, 240, 240, 100, 100, &x, &y));                                      /* no picking at the far levels */
      { md_u32 e, last = 0; MdView z;                                                                /* the glide: log2 is monotonic, exact at powers of two, and never gives a zero zoom */
        for (e = 16; e <= 262144u; e += 1u + e / 50u) { md_u32 l = mf_zoom_log(e); assert(l >= last); last = l; assert(mf_zoom_exp(l) <= e + e / 100u + 1u && mf_zoom_exp(l) + e / 100u + 1u >= e); }
        for (e = 16; e <= 262144u; e <<= 1) assert(mf_zoom_exp(mf_zoom_log(e)) == e);
        assert(mf_zoom_log(262144u) - mf_zoom_log(16u) == 14u * 256u);
        for (e = 0; e < 16u; e++) { md_view_init(&z, 0, 0, 0, 256); mf_set_zoom_q16(&z, e); assert(z.zoom == 8 && z.sh == 7); }
        md_view_init(&z, 0, 0, 0, 8); z.sh = 7; md_pan(&z, 64, -64); }
      len = mf_scale(fv.zoom, fv.sh, 100, &px); assert(len == 200000 && px == 48);
      md_view_init(&fv, 0, 0, 0, 256); mf_level(&fv, MF_FAR_LEVELS - 1u); len = mf_scale(fv.zoom, fv.sh, 100, &px); assert(len == 5000 && px == 78);
      /* the 500 km map fits the farthest level; its route is drawn from end to end, its minor roads are not */
      { MfMap fm; unsigned fn; unsigned char *fb = load("scaled_far.bin", &fn); Guarded fg; md_u32 lv, drawn; unsigned col, nz = 0;
        assert(mf_parse(&fm, fb, fn) == MF_OK && fm.scale == 8);
        lv = mf_fit(&fm, &fv, 232); assert(lv <= 1u && fv.cx == 0 && fv.cy == 0);
        gopen(&fg); drawn = mf_render(&fg.c, &fv, &fm, 0, 0); gcheck(&fg); assert(drawn > 100u);
        for (col = 0; col < W * H; col++) if (fg.c.pix[col * 2] || fg.c.pix[col * 2 + 1]) nz++;
        assert(nz > 200u);
        { int yy, left = 0, right = 0; for (yy = H / 2 - 4; yy <= H / 2 + 4; yy++) { left |= fg.c.pix[(yy * W + 70) * 2] | fg.c.pix[(yy * W + 70) * 2 + 1]; right |= fg.c.pix[(yy * W + W - 70) * 2] | fg.c.pix[(yy * W + W - 70) * 2 + 1]; }
          assert(left && right); } } }
    /* the position of the centre itself is the middle of the picture, fraction or not */
    { int sx, sy; v.cx = 37 * 16 + 5; v.cy = -12 * 16 + 11; v.angle = 90; v.zoom = 512; md_view_update(&v);
      assert(mf_screen16(&v, v.cx, v.cy, 256, 402, &sx, &sy) && sx == 128 && sy == 201); }
    /* bearings: compass degrees clockwise from north, within a degree, every direction */
    { int d; for (d = 0; d < 360; d++) { int dx = (int)(sin(d * 3.14159265358979 / 180) * 1000 + (sin(d * 3.14159265358979 / 180) < 0 ? -0.5 : 0.5)), dy = (int)(cos(d * 3.14159265358979 / 180) * 1000 + (cos(d * 3.14159265358979 / 180) < 0 ? -0.5 : 0.5));
        int r = (int)mf_bearing(dx, dy), e = r - d; if (e > 180) e -= 360; if (e < -180) e += 360; assert(e >= -1 && e <= 1); }
      assert(mf_bearing(0, 0) == 0 && mf_bearing(0, 5) == 0 && mf_bearing(5, 0) == 90 && mf_bearing(0, -5) == 180 && mf_bearing(-5, 0) == 270); }
    /* the route heading: east then a bend north (40 m look-ahead), and a route that goes out and comes back */
    { md_u8 rb[64]; MfMap rm; md_u32 deg; unsigned q;
      static const short pts[][2] = { {0,0}, {100,0}, {200,0}, {200,100}, {200,200}, {100,200}, {0,200}, {0,100}, {0,0} };   /* a square, anticlockwise from the start... east first */
      memset(&rm, 0, sizeof rm); rm.scale = 1; rm.buf = rb; rm.route_off = 0; rm.nroute = 9;
      for (q = 0; q < 9; q++) { rb[q * 4] = (md_u8)pts[q][0]; rb[q * 4 + 1] = (md_u8)(pts[q][0] >> 8); rb[q * 4 + 2] = (md_u8)pts[q][1]; rb[q * 4 + 3] = (md_u8)(pts[q][1] >> 8); }
      assert(mf_route_heading(&rm, 50 * 16, 3 * 16, 0, 0, &deg) && deg == 90);                  /* on the east leg, near its start */
      assert(mf_route_heading(&rm, 200 * 16, 50 * 16, 0, 0, &deg) && deg == 0);                 /* on the north leg */
      assert(mf_route_heading(&rm, 150 * 16, 200 * 16 + 5, 0, 0, &deg) && deg > 268 && deg < 272);   /* on the west leg, 5/16 m off */
      assert(mf_route_heading(&rm, 190 * 16, 0, 0, 0, &deg) && deg > 14 && deg < 22);       /* 10 m before the bend: 10 m east and 30 m north ahead, 18 degrees */
      assert(mf_route_heading(&rm, 0, 50 * 16, 0, 0, &deg) && (deg > 178 && deg < 182));        /* the last leg runs south */
      /* start and end are the same place: the progress decides which pass is meant */
      assert(mf_route_heading(&rm, 0, 0, 1, 2, &deg) && deg == 90);
      assert(mf_route_heading(&rm, 0, 0, 1, 99, &deg) && deg > 178 && deg < 182);
      rm.nroute = 1; assert(!mf_route_heading(&rm, 0, 0, 0, 0, &deg)); }
    /* The raster GPS card stays within its rounded bounds. */
    { md_u8 pixels[256 * 256 * 2]; MdCanvas c;
      memset(pixels, 0, sizeof pixels); md_canvas(&c, pixels, 256, 256, 16);
      mu_gps_card(&c);
      assert(!c.pix[(104 * 256 + 12) * 2] && !c.pix[(104 * 256 + 12) * 2 + 1]);
      assert(c.pix[(104 * 256 + 128) * 2] || c.pix[(104 * 256 + 128) * 2 + 1]);
      assert(!c.pix[(190 * 256 + 128) * 2] && !c.pix[(190 * 256 + 128) * 2 + 1]);
    }
    /* Approximate location: true radius scales with zoom; huge radii fill only the
       viewport, with guard bytes intact. Unknown legacy accuracy changes nothing. */
    { md_u8 pixels[2 * 32 * 32 + 16]; MdCanvas c; unsigned k;
      memset(pixels, 0xa5, sizeof pixels); md_canvas(&c, pixels + 8, 32, 32, 16);
      memset(c.pix, 0, 32 * 32 * 2); mu_accuracy(&c, 16, 16, 0, 256);
      for (k = 0; k < 32 * 32 * 2; k++) assert(c.pix[k] == 0);
      mu_accuracy(&c, 16, 16, 5, 256);
      assert(c.pix[(16 * 32 + 16) * 2] || c.pix[(16 * 32 + 16) * 2 + 1]);
      assert(c.pix[(16 * 32 + 21) * 2] || c.pix[(16 * 32 + 21) * 2 + 1]);
      assert(!c.pix[(16 * 32 + 22) * 2] && !c.pix[(16 * 32 + 22) * 2 + 1]);
      memset(c.pix, 0, 32 * 32 * 2); mu_accuracy(&c, 16, 16, 5, 512);
      assert(c.pix[(16 * 32 + 26) * 2] || c.pix[(16 * 32 + 26) * 2 + 1]);
      assert(!c.pix[(16 * 32 + 27) * 2] && !c.pix[(16 * 32 + 27) * 2 + 1]);
      memset(c.pix, 0, 32 * 32 * 2); mu_accuracy(&c, 0, 0, 65535, 1024);
      for (k = 0; k < 32 * 32; k++) assert(c.pix[k * 2] || c.pix[k * 2 + 1]);
      for (k = 0; k < 8; k++) assert(pixels[k] == 0xa5 && pixels[sizeof pixels - 1 - k] == 0xa5);
    }
    free(bb); free(b);
    printf("mapfile_test: ok\n");
    return 0;
}
