#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../mapdraw.h"

/* reads a pixel back as a colour index (565: by matching the palette) */
static unsigned px(const MdCanvas *c, int x, int y) {
    const md_u8 *p = c->pix + (unsigned)y * c->stride;
    if (c->bpp == 4) { md_u8 b = p[x >> 1]; return (x & 1) ? (b & 15u) : (unsigned)(b >> 4); }
    if (c->bpp == 2) { return (p[x >> 2] >> ((3 - (x & 3)) * 2)) & 3u; }
    { md_u16 v = (md_u16)(p[x * 2] | (p[x * 2 + 1] << 8)); unsigned i; for (i = 0; i < 4; i++) if (md_pal565(i) == v) return i; return 99; }
}
static unsigned count(const MdCanvas *c, unsigned idx) {
    unsigned n = 0; int x, y;
    for (y = 0; y < (int)c->h; y++) for (x = 0; x < (int)c->w; x++) n += px(c, x, y) == idx;
    return n;
}
static uint32_t rng_state = 12345;
static int rnd(int lo, int hi) { rng_state = rng_state * 1664525u + 1013904223u; return lo + (int)((rng_state >> 8) % (unsigned)(hi - lo + 1)); }

enum { GUARD = 32 };
/* a canvas inside guard bytes: any write outside it is caught */
typedef struct { md_u8 mem[GUARD + 256 * 402 * 2 + GUARD] __attribute__((aligned(8))); MdCanvas c; } Guarded;
static void gopen(Guarded *g, unsigned w, unsigned h, unsigned bpp) {
    memset(g->mem, 0xa5, sizeof g->mem);
    md_canvas(&g->c, g->mem + GUARD, w, h, bpp);
    md_clear(&g->c, MD_BG);
}
static void gcheck(const Guarded *g) {
    unsigned i, n = md_bytes(&g->c);
    for (i = 0; i < GUARD; i++) assert(g->mem[i] == 0xa5);
    for (i = 0; i < GUARD; i++) assert(g->mem[GUARD + n + i] == 0xa5);
}

int main(void) {
    static Guarded g;
    const unsigned bpps[3] = { 2, 4, 16 };
    unsigned b, i;
    int x, y;

    /* trigonometry */
    assert(md_sin(0) == 0 && md_sin(90) == 32767 && md_sin(180) == 0 && md_sin(270) == -32767 && md_sin(360) == 0 && md_sin(450) == 32767);
    assert(md_cos(0) == 32767 && md_cos(90) == 0 && md_cos(180) == -32767 && md_cos(270) == 0);
    assert(md_sin(30) == 16383 && md_sin(150) == 16383 && md_sin(210) == -16383 && md_sin(330) == -16383);
    for (i = 0; i < 360; i++) { long a = md_sin(i), c = md_cos(i); long n = a * a + c * c; assert(n > 1073000000L && n < 1075000000L); }

    /* strides, byte counts, clearing */
    { MdCanvas c; md_u8 buf[64];
      md_canvas(&c, buf, 10, 3, 4); assert(c.stride == 5 && md_bytes(&c) == 15);
      md_canvas(&c, buf, 10, 3, 2); assert(c.stride == 3 && md_bytes(&c) == 9);
      md_canvas(&c, buf, 10, 3, 16); assert(c.stride == 20 && md_bytes(&c) == 60);
      md_canvas(&c, buf, 256, 256, 4); assert(md_bytes(&c) == 32768);
      md_canvas(&c, buf, 256, 256, 2); assert(md_bytes(&c) == 16384); }
    gopen(&g, 7, 5, 4); md_clear(&g.c, MD_MAJOR); for (i = 0; i < 18; i++) assert(g.c.pix[i] == 0x22); gcheck(&g);
    gopen(&g, 7, 5, 4); md_clear(&g.c, MD_ACCENT); assert(g.c.pix[0] == 0x33 && g.c.pix[17] == 0x33); gcheck(&g);
    gopen(&g, 7, 5, 2); md_clear(&g.c, MD_ACCENT); for (i = 0; i < 10; i++) assert(g.c.pix[i] == 0xff); gcheck(&g);
    gopen(&g, 7, 5, 2); md_clear(&g.c, MD_MINOR); for (i = 0; i < 10; i++) assert(g.c.pix[i] == 0x55); gcheck(&g);
    gopen(&g, 7, 5, 16); md_clear(&g.c, MD_MAJOR); for (i = 0; i < 70; i++) assert(g.c.pix[i] == 0xff); gcheck(&g);
    gopen(&g, 3, 3, 16); md_clear(&g.c, MD_ACCENT); assert(g.c.pix[0] == 0x20 && g.c.pix[1] == 0xfd && g.c.pix[17] == 0xfd); gcheck(&g);
    { /* an unaligned buffer takes the byte path and gives the same bytes */
      static md_u8 raw[64]; MdCanvas c; memset(raw, 0, sizeof raw);
      md_canvas(&c, raw + 1, 9, 5, 4); md_clear(&c, MD_MAJOR); for (i = 0; i < md_bytes(&c); i++) assert(c.pix[i] == 0x22); assert(raw[0] == 0 && raw[1 + md_bytes(&c)] == 0); }

    /* plot: nibble and 2-bit order, neighbours untouched, outside ignored */
    gopen(&g, 4, 2, 4); md_plot(&g.c, 0, 0, 2); md_plot(&g.c, 1, 0, 3); md_plot(&g.c, 3, 1, 1);
    assert(g.c.pix[0] == 0x23 && g.c.pix[1] == 0x00 && g.c.pix[2] == 0x00 && g.c.pix[3] == 0x01);
    md_plot(&g.c, -1, 0, 2); md_plot(&g.c, 4, 0, 2); md_plot(&g.c, 0, -1, 2); md_plot(&g.c, 0, 2, 2); md_plot(&g.c, 1000000, 1000000, 2); gcheck(&g);
    assert(g.c.pix[0] == 0x23 && g.c.pix[3] == 0x01);
    gopen(&g, 4, 1, 2); md_plot(&g.c, 0, 0, 1); md_plot(&g.c, 1, 0, 2); md_plot(&g.c, 2, 0, 3); md_plot(&g.c, 3, 0, 1);
    assert(g.c.pix[0] == 0x6d);                                    /* 01 10 11 01 */
    md_plot(&g.c, 1, 0, 0); assert(g.c.pix[0] == 0x4d); gcheck(&g);
    gopen(&g, 2, 1, 16); md_plot(&g.c, 1, 0, MD_ACCENT); assert(g.c.pix[0] == 0x41 && g.c.pix[1] == 0x08 && g.c.pix[2] == 0x20 && g.c.pix[3] == 0xfd); gcheck(&g);

    /* lines on every format: a horizontal, a vertical and a diagonal line have exactly the right pixels */
    for (b = 0; b < 3; b++) {
        gopen(&g, 16, 16, bpps[b]); md_line(&g.c, 2, 3, 12, 3, MD_MAJOR);
        assert(count(&g.c, MD_MAJOR) == 11); for (x = 2; x <= 12; x++) assert(px(&g.c, x, 3) == MD_MAJOR);
        gopen(&g, 16, 16, bpps[b]); md_line(&g.c, 5, 1, 5, 14, MD_MINOR);
        assert(count(&g.c, MD_MINOR) == 14); for (y = 1; y <= 14; y++) assert(px(&g.c, 5, y) == MD_MINOR);
        gopen(&g, 16, 16, bpps[b]); md_line(&g.c, 0, 0, 9, 9, MD_ACCENT);
        assert(count(&g.c, MD_ACCENT) == 10); for (x = 0; x <= 9; x++) assert(px(&g.c, x, x) == MD_ACCENT);
        gopen(&g, 16, 16, bpps[b]); md_line(&g.c, 12, 3, 2, 3, MD_MAJOR); assert(count(&g.c, MD_MAJOR) == 11);   /* direction does not matter */
        gopen(&g, 16, 16, bpps[b]); md_line(&g.c, 4, 4, 4, 4, MD_MAJOR); assert(count(&g.c, MD_MAJOR) == 1);   /* a point */
        gopen(&g, 16, 16, bpps[b]); md_line2(&g.c, 2, 3, 12, 3, MD_MAJOR);
        assert(count(&g.c, MD_MAJOR) == 22); for (x = 2; x <= 12; x++) assert(px(&g.c, x, 3) == MD_MAJOR && px(&g.c, x, 4) == MD_MAJOR);
        gopen(&g, 16, 16, bpps[b]); md_line2(&g.c, 5, 1, 5, 14, MD_MAJOR);
        assert(count(&g.c, MD_MAJOR) == 28); for (y = 1; y <= 14; y++) assert(px(&g.c, 5, y) == MD_MAJOR && px(&g.c, 6, y) == MD_MAJOR);
        gcheck(&g);
        /* a line leaving the canvas never writes outside it (the pixels are dropped) */
        gopen(&g, 16, 16, bpps[b]); md_line2(&g.c, -40, -40, 60, 60, MD_MAJOR); md_line2(&g.c, 10, 15, 10, 60, MD_MAJOR); gcheck(&g);
    }

    /* clipping */
    { int x0, y0, x1, y1;
      x0 = 1; y0 = 2; x1 = 6; y1 = 5; assert(md_clip(&x0, &y0, &x1, &y1, 8, 8) && x0 == 1 && y0 == 2 && x1 == 6 && y1 == 5);
      x0 = 9; y0 = 2; x1 = 20; y1 = 5; assert(!md_clip(&x0, &y0, &x1, &y1, 8, 8));                    /* fully right */
      x0 = -5; y0 = -5; x1 = -1; y1 = 20; assert(!md_clip(&x0, &y0, &x1, &y1, 8, 8));                 /* fully left */
      x0 = -10; y0 = 5; x1 = 10; y1 = 5; assert(md_clip(&x0, &y0, &x1, &y1, 8, 8) && x0 == 0 && x1 == 7 && y0 == 5 && y1 == 5);
      x0 = 3; y0 = -10; x1 = 3; y1 = 20; assert(md_clip(&x0, &y0, &x1, &y1, 8, 8) && x0 == 3 && x1 == 3 && y0 == 0 && y1 == 7);
      x0 = -4; y0 = -4; x1 = 12; y1 = 12; assert(md_clip(&x0, &y0, &x1, &y1, 8, 8) && x0 == 0 && y0 == 0 && x1 == 7 && y1 == 7);   /* diagonal through the corners */
      x0 = -8; y0 = 4; x1 = 4; y1 = 16; assert(!md_clip(&x0, &y0, &x1, &y1, 8, 8) || (x0 >= 0 && y0 >= 0));   /* passes the corner outside or just touches it */
      x0 = 0; y0 = 0; x1 = MD_COORD_LIM + 1; y1 = 0; assert(!md_clip(&x0, &y0, &x1, &y1, 8, 8));       /* beyond the guard: refused, no overflow */
      x0 = -MD_COORD_LIM - 1; y0 = 0; x1 = 3; y1 = 3; assert(!md_clip(&x0, &y0, &x1, &y1, 8, 8));
      x0 = -MD_COORD_LIM; y0 = -MD_COORD_LIM; x1 = MD_COORD_LIM; y1 = MD_COORD_LIM; assert(md_clip(&x0, &y0, &x1, &y1, 256, 402));   /* the extreme still clips without overflow */
      assert(x0 >= 0 && x1 <= 255 && y0 >= 0 && y1 <= 401);
      /* fuzz: whatever comes out is inside the canvas and on the original line (within a pixel) */
      for (i = 0; i < 200000; i++) {
          int w = rnd(1, 300), h = rnd(1, 410), a0 = rnd(-MD_COORD_LIM, MD_COORD_LIM), b0 = rnd(-MD_COORD_LIM, MD_COORD_LIM), a1, b1, c0, d0, c1, d1;
          if (i & 1) { a0 = rnd(-300, 600); b0 = rnd(-300, 600); }
          a1 = (i & 2) ? rnd(-300, 600) : rnd(-MD_COORD_LIM, MD_COORD_LIM); b1 = (i & 2) ? rnd(-300, 600) : rnd(-MD_COORD_LIM, MD_COORD_LIM);
          c0 = a0; d0 = b0; c1 = a1; d1 = b1;
          if (md_clip(&c0, &d0, &c1, &d1, w, h)) {
              assert(c0 >= 0 && c0 < w && c1 >= 0 && c1 < w && d0 >= 0 && d0 < h && d1 >= 0 && d1 < h);
              if (a1 != a0 || b1 != b0) {          /* cross product of the original direction with each clipped end: within about a pixel of the line */
                  long long cr0 = (long long)(a1 - a0) * (d0 - b0) - (long long)(b1 - b0) * (c0 - a0), cr1 = (long long)(a1 - a0) * (d1 - b0) - (long long)(b1 - b0) * (c1 - a0);
                  long long len = (long long)(a1 - a0) * (a1 - a0) + (long long)(b1 - b0) * (b1 - b0);
                  assert(cr0 * cr0 <= 4 * len && cr1 * cr1 <= 4 * len);     /* distance <= 2 px */
              }
          }
      }
    }

    /* projection: north up at angle 0; the map turns counter-clockwise with the angle; zoom scales */
    { MdView v; int sx, sy; md_view_init(&v, 0, 0, 0, 256);
      assert(md_project(&v, 0, 0, 100, 100, &sx, &sy) && sx == 50 && sy == 50);
      assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 60 && sy == 50);     /* east is right */
      assert(md_project(&v, 0, 10, 100, 100, &sx, &sy) && sx == 50 && sy == 40);     /* north is up */
      v.angle = 90; md_view_update(&v); assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 50 && sy == 40);   /* east turned to the top */
      assert(md_project(&v, 0, 10, 100, 100, &sx, &sy) && sx == 40 && sy == 50);               /* north turned to the left */
      v.angle = 180; md_view_update(&v); assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 40 && sy == 50);
      v.angle = 270; md_view_update(&v); assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 50 && sy == 60);
      v.angle = 360; md_view_update(&v); assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 60 && sy == 50);
      v.angle = 0; v.zoom = 512; md_view_update(&v); assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 70 && sy == 50);
      v.zoom = 128; md_view_update(&v); assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 55 && sy == 50);
      md_view_init(&v, 100, -50, 0, 256); assert(md_project(&v, 110, -60, 100, 100, &sx, &sy) && sx == 60 && sy == 60);   /* the centre moves the origin */
      assert(!md_project(&v, 100 + MD_FAR + 1, -50, 100, 100, &sx, &sy));                              /* far vertices are refused */
      assert(!md_project(&v, 100, -50 - MD_FAR - 1, 100, 100, &sx, &sy));
      assert(md_project(&v, 100 + MD_FAR, -50 + MD_FAR, 100, 100, &sx, &sy));
      /* at the extremes (+-MD_FAR, the largest zoom) the products stay inside 32 bits: the result is huge but the clip then refuses it */
      v.zoom = MD_ZOOM_MAX; v.angle = 45; md_view_update(&v); assert(md_project(&v, 100 + MD_FAR, -50 + MD_FAR, 100, 100, &sx, &sy));
    }

    /* a centre below one metre, and panning: the map follows the finger */
    { MdView v; int sx, sy, sx2, sy2;
      md_view_init(&v, 0, 0, 0, MD_ZOOM_MAX); v.cx = 8; md_view_update(&v);          /* centre 0.5 m east */
      assert(md_project(&v, 10, 0, 100, 100, &sx, &sy) && sx == 88 && sy == 50);       /* 9.5 m * 4 px/m = 38 */
      md_view_init(&v, 0, 0, 0, 256); md_pan(&v, 10, 0); assert(v.cx == -160 && v.cy == 0);   /* finger 10 px right: centre 10 m west */
      md_pan(&v, 0, 10); assert(v.cy == 160);                                         /* finger down: centre north */
      md_view_init(&v, 0, 0, 0, 256); md_pan(&v, 1000, -1000); assert(v.cx == -64 * 16 && v.cy == -64 * 16);   /* clamped to 64 px per call */
      for (i = 0; i < 100000; i++) {
          int dx = rnd(-64, 64), dy = rnd(-64, 64), wx, wy;
          md_view_init(&v, rnd(-2000, 2000), rnd(-2000, 2000), (md_u32)rnd(0, 359), rnd(MD_ZOOM_MIN, MD_ZOOM_MAX));
          wx = (v.cx >> 4) + rnd(-300, 300); wy = (v.cy >> 4) + rnd(-300, 300);
          if (!md_project(&v, wx, wy, 256, 256, &sx, &sy)) continue;
          md_pan(&v, dx, dy);
          assert(md_project(&v, wx, wy, 256, 256, &sx2, &sy2));
          assert(sx2 - sx - dx >= -3 && sx2 - sx - dx <= 3 && sy2 - sy - dy >= -3 && sy2 - sy - dy <= 3);   /* the point under the finger stays under it */
      }
    }

    /* whole segments through every format: the right pixels, and nothing outside the canvas */
    for (b = 0; b < 3; b++) {
        MdView v; md_view_init(&v, 0, 0, 0, 256);
        gopen(&g, 100, 100, bpps[b]);
        assert(md_segment(&g.c, &v, -20, 0, 20, 0, MD_MAJOR) && count(&g.c, MD_MAJOR) == 82);          /* x 30..70, two rows */
        assert(px(&g.c, 30, 50) == MD_MAJOR && px(&g.c, 70, 50) == MD_MAJOR && px(&g.c, 29, 50) == MD_BG && px(&g.c, 71, 50) == MD_BG);
        gopen(&g, 100, 100, bpps[b]); v.angle = 90; md_view_update(&v);
        assert(md_segment(&g.c, &v, -20, 0, 20, 0, MD_MAJOR) && px(&g.c, 50, 30) == MD_MAJOR && px(&g.c, 50, 70) == MD_MAJOR);   /* turned a quarter */
        gopen(&g, 100, 100, bpps[b]); v.angle = 0; md_view_update(&v);
        assert(!md_segment(&g.c, &v, 500, 500, 520, 500, MD_MAJOR) && count(&g.c, MD_MAJOR) == 0);       /* off the view */
        assert(!md_segment(&g.c, &v, 100000, 0, 100010, 0, MD_MAJOR));                                   /* off the map */
        assert(md_segment(&g.c, &v, -1000, 0, 1000, 0, MD_MAJOR) && px(&g.c, 0, 50) == MD_MAJOR && px(&g.c, 99, 50) == MD_MAJOR);   /* crossing the view */
        gcheck(&g);
    }

    /* fuzz: random views and random segments, all formats: never a write outside the canvas */
    for (b = 0; b < 3; b++) {
        gopen(&g, 256, 256, bpps[b]);
        for (i = 0; i < 100000; i++) {
            MdView v; md_view_init(&v, rnd(-30000, 30000), rnd(-30000, 30000), (md_u32)rnd(0, 719), rnd(MD_ZOOM_MIN, MD_ZOOM_MAX));
            if (i & 1) { v.cx = rnd(-1600, 1600); v.cy = rnd(-1600, 1600); md_view_update(&v); }
            md_segment(&g.c, &v, rnd(-30000, 30000) / ((i & 1) ? 100 : 1), rnd(-30000, 30000) / ((i & 1) ? 100 : 1),
                       rnd(-30000, 30000) / ((i & 1) ? 100 : 1), rnd(-30000, 30000) / ((i & 1) ? 100 : 1), (md_u32)rnd(0, 3));
        }
        gcheck(&g);
    }

    /* the synthetic map: deterministic, inside its range, drawn in both classes */
    { static short a[2 * 250 * 9], c[2 * 250 * 9]; md_synth(a, 250, 8, 1000, 7); md_synth(c, 250, 8, 1000, 7); assert(!memcmp(a, c, sizeof a));
      md_synth(c, 250, 8, 1000, 8); assert(memcmp(a, c, sizeof a));
      for (i = 0; i < 2 * 250 * 9; i++) assert(a[i] >= -1000 && a[i] <= 1000);
      for (b = 0; b < 3; b++) {
          MdView v; unsigned k, j, drawn = 0; md_view_init(&v, 0, 0, 33, 128);
          gopen(&g, 256, 256, bpps[b]);
          for (k = 0; k < 250; k++) for (j = 0; j < 8; j++) { const short *p = a + 2 * (k * 9 + j); drawn += (unsigned)md_segment(&g.c, &v, p[0], p[1], p[2], p[3], md_poly_class(k)); }
          assert(drawn > 100 && count(&g.c, MD_MINOR) > 500 && count(&g.c, MD_MAJOR) > 50);
          gcheck(&g);
      }
    }
    puts("mapdraw_test ok");
    return 0;
}
