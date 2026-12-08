#ifndef FIT3_MAPDRAW_H
#define FIT3_MAPDRAW_H
/* Map drawing core for the band, freestanding (no libc, no libgcc, no globals, no 64-bit arithmetic,
   no floats), host-tested by tests/mapdraw_test.c. Used by map_probe.c now and by the map app later.

   What it does: projects road vertices given in metres (relative to a region origin, 16-bit range) into a
   viewport (centre, rotation, zoom), clips each segment to the bitmap, and draws it 2 px wide into a
   bitmap the app owns. The bitmap is what an lv_img shows (docs/map-feasibility.md).

   Bitmap formats are the firmware's LVGL ones (hub.c icons, docs/f3x.md):
     bpp 2   LV_IMG_CF_INDEXED_2BIT   4 palette entries of 4 bytes (B,G,R,A), then rows of ceil(w/4) bytes, leftmost pixel in the high bits
     bpp 4   LV_IMG_CF_INDEXED_4BIT   16 palette entries, then rows of ceil(w/2) bytes, leftmost pixel in the high nibble
     bpp 16  LV_IMG_CF_TRUE_COLOR     RGB565 little-endian, rows of w*2 bytes, no palette
   MdCanvas.pix points at the first PIXEL byte (after the palette). Colour index 0 = background,
   1 = minor road, 2 = major road, 3 = accent; indexed formats store the index, RGB565 stores md_pal565(index).

   Safety contract (a wrong write corrupts the band's heap and faults it):
   - md_plot checks every pixel against the canvas, so nothing can be written outside it.
   - md_clip rejects (does not draw) a segment with a projected coordinate beyond +-MD_COORD_LIM, so its
     32-bit arithmetic cannot overflow. The phone must therefore cut every way into pieces of at most
     MD_SEG_MAX_M metres (at the highest zoom, MD_ZOOM_MAX, that is at most 512 px). */
#define MD_FN static __attribute__((unused))
typedef unsigned char md_u8;
typedef unsigned short md_u16;
typedef unsigned int md_u32;

#define MD_COORD_LIM 16384        /* projected pixels beyond this are not drawn (overflow guard) */
#define MD_SEG_MAX_M 128          /* longest segment the converter may emit, metres */
#define MD_ZOOM_MAX 1024          /* pixels per metre in Q8 (4 px/m) */
#define MD_ZOOM_MIN 8             /* 1/32 px per metre */
#define MD_FAR 16384              /* a vertex further than this from the view centre (metres) is treated as off the map */

enum { MD_BG = 0, MD_MINOR = 1, MD_MAJOR = 2, MD_ACCENT = 3 };

typedef struct { md_u8 *pix; md_u32 w, h, bpp, stride; } MdCanvas;
/* The view: centre in 1/16 m (cx, cy), map rotation in degrees (counter-clockwise), zoom in pixels per metre, Q8. s, c, ox, oy are derived:
   call md_view_update after changing any field (md_view_init sets them all). */
typedef struct { int cx, cy; md_u32 angle; int zoom; int s, c, ox, oy; int sh; } MdView;
/* Far levels (docs/map-app.md, "Far zoom"): when sh > 0 the world is drawn in units of 2^sh metres: every world offset from the centre is shifted
   right by sh before the rotation, and `zoom` is then pixels per unit (Q8), so pixels per metre = zoom / 2^(8+sh). That keeps the projection inside
   32 bits for a 524 km map and lets a view span up to about 1000 km. sh = 0 is the plain view. The unit's remainder of the centre is ignored (ox = oy = 0). */
/* a length in metres as pixels at this view's zoom */
#define MD_LEN_PX(v, m) ((md_u32)(((md_u32)(m) * (md_u32)(v)->zoom) >> (8 + (v)->sh)))

/* sin(0..90 degrees) in Q15 */
static const short md_sin90[91] = {
    0, 572, 1144, 1715, 2286, 2856, 3425, 3993, 4560, 5126, 5690, 6252, 6813, 7371, 7927, 8481, 9032, 9580, 10126, 10668,
    11207, 11743, 12275, 12803, 13328, 13848, 14364, 14876, 15383, 15886, 16383, 16876, 17364, 17846, 18323, 18794, 19260,
    19720, 20173, 20621, 21062, 21497, 21925, 22347, 22762, 23170, 23571, 23964, 24351, 24730, 25101, 25465, 25821, 26169,
    26509, 26841, 27165, 27481, 27788, 28087, 28377, 28659, 28932, 29196, 29451, 29697, 29934, 30162, 30381, 30591, 30791,
    30982, 31163, 31335, 31498, 31650, 31794, 31927, 32051, 32165, 32269, 32364, 32448, 32523, 32587, 32642, 32687, 32722,
    32747, 32762, 32767 };

MD_FN int md_sin(md_u32 d) {
    d %= 360u;
    if (d <= 90u) return md_sin90[d];
    if (d <= 180u) return md_sin90[180u - d];
    if (d <= 270u) return -md_sin90[d - 180u];
    return -md_sin90[360u - d];
}
MD_FN int md_cos(md_u32 d) { return md_sin(d + 90u); }

MD_FN md_u16 md_pal565(md_u32 idx) {
    static const md_u16 p[4] = { 0x0841u, 0x7bcfu, 0xffffu, 0xfd20u };   /* near black, grey, white, orange */
    return p[idx & 3u];
}

MD_FN void md_canvas(MdCanvas *c, md_u8 *pix, md_u32 w, md_u32 h, md_u32 bpp) {
    c->pix = pix; c->w = w; c->h = h; c->bpp = bpp; c->stride = (w * bpp + 7u) / 8u;
}
MD_FN md_u32 md_bytes(const MdCanvas *c) { return c->stride * c->h; }

/* every pixel set to colour index idx (pix 4-byte aligned in the app: the bulk is written a word at a time) */
MD_FN void md_clear(MdCanvas *c, md_u32 idx) {
    md_u32 n = md_bytes(c), i = 0, word, v = idx & 3u;
    if (c->bpp == 2u) word = v * 0x55555555u;
    else if (c->bpp == 4u) word = v * 0x11111111u;
    else word = (md_u32)md_pal565(v) * 0x10001u;
    if ((((md_u32)(unsigned long)c->pix) & 3u) == 0u) { md_u32 *q = (md_u32 *)c->pix; for (; i + 4u <= n; i += 4u) *q++ = word; }
    for (; i < n; i++) c->pix[i] = (md_u8)(word >> ((i & 3u) * 8u));       /* any tail, or an unaligned buffer (host tests) */
}

MD_FN void md_plot(MdCanvas *c, int x, int y, md_u32 idx) {
    md_u8 *p;
    if ((md_u32)x >= c->w || (md_u32)y >= c->h) return;
    p = c->pix + (md_u32)y * c->stride;
    if (c->bpp == 4u) {
        p += (md_u32)x >> 1;
        if (x & 1) *p = (md_u8)((*p & 0xf0u) | (idx & 15u)); else *p = (md_u8)((*p & 0x0fu) | ((idx & 15u) << 4));
    } else if (c->bpp == 2u) {
        md_u32 sh = (3u - ((md_u32)x & 3u)) * 2u;
        p += (md_u32)x >> 2;
        *p = (md_u8)((*p & ~(3u << sh)) | ((idx & 3u) << sh));
    } else {
        md_u16 v = md_pal565(idx);
        p += (md_u32)x * 2u; p[0] = (md_u8)v; p[1] = (md_u8)(v >> 8);
    }
}

/* Bresenham, both ends included; the ends must be inside the canvas or plot drops the pixel */
MD_FN void md_line(MdCanvas *c, int x0, int y0, int x1, int y1, md_u32 idx) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy;
    for (;;) {
        int e2;
        md_plot(c, x0, y0, idx);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
/* 2 px wide: the line and its copy one pixel to the side across the minor axis */
MD_FN void md_line2(MdCanvas *c, int x0, int y0, int x1, int y1, md_u32 idx) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    md_line(c, x0, y0, x1, y1, idx);
    if (dx >= dy) md_line(c, x0, y0 + 1, x1, y1 + 1, idx); else md_line(c, x0 + 1, y0, x1 + 1, y1, idx);
}

/* Cohen-Sutherland against [0,w-1] x [0,h-1]. Returns 1 and the clipped ends in place, or 0 when nothing is visible or a
   coordinate is beyond MD_COORD_LIM. Intersections use 32-bit products of values below 2^15: no overflow. */
MD_FN md_u32 md_outcode(int x, int y, int w, int h) { return (md_u32)((x < 0) | ((x > w - 1) << 1) | ((y < 0) << 2) | ((y > h - 1) << 3)); }
MD_FN int md_clip(int *px0, int *py0, int *px1, int *py1, int w, int h) {
    int x0 = *px0, y0 = *py0, x1 = *px1, y1 = *py1, n;
    if (x0 > MD_COORD_LIM || x0 < -MD_COORD_LIM || y0 > MD_COORD_LIM || y0 < -MD_COORD_LIM) return 0;
    if (x1 > MD_COORD_LIM || x1 < -MD_COORD_LIM || y1 > MD_COORD_LIM || y1 < -MD_COORD_LIM) return 0;
    for (n = 0; n < 8; n++) {
        md_u32 o0 = md_outcode(x0, y0, w, h), o1 = md_outcode(x1, y1, w, h), o;
        int x = 0, y = 0;
        if (!(o0 | o1)) { *px0 = x0; *py0 = y0; *px1 = x1; *py1 = y1; return 1; }
        if (o0 & o1) return 0;
        o = o0 ? o0 : o1;
        if (o & 8u) { x = x0 + (x1 - x0) * (h - 1 - y0) / (y1 - y0); y = h - 1; }
        else if (o & 4u) { x = x0 + (x1 - x0) * (0 - y0) / (y1 - y0); y = 0; }
        else if (o & 2u) { y = y0 + (y1 - y0) * (w - 1 - x0) / (x1 - x0); x = w - 1; }
        else { y = y0 + (y1 - y0) * (0 - x0) / (x1 - x0); x = 0; }
        if (o == o0) { x0 = x; y0 = y; } else { x1 = x; y1 = y; }
    }
    return 0;
}

MD_FN void md_view_update(MdView *v) {
    int fx = v->cx & 15, fy = v->cy & 15;                      /* the part of the centre below one metre, 0..15 sixteenths */
    v->s = md_sin(v->angle); v->c = md_cos(v->angle);
    if (v->sh) { v->ox = 0; v->oy = 0; return; }
    v->ox = (((fx * v->c - fy * v->s + 16384) >> 15) * v->zoom) >> 12;
    v->oy = (((fx * v->s + fy * v->c + 16384) >> 15) * v->zoom) >> 12;
}
MD_FN void md_view_init(MdView *v, int cx_m, int cy_m, md_u32 angle, int zoom) {
    v->cx = cx_m * 16; v->cy = cy_m * 16; v->angle = angle % 360u; v->zoom = zoom; v->sh = 0; md_view_update(v);
}
/* the finger moved by (dx, dy) pixels: the map follows it, i.e. the centre moves against it, through the rotation. dx and dy are clamped to +-64 px per call (overflow guard). */
MD_FN void md_pan(MdView *v, int dx, int dy) {
    int a, b, wx, wy;
    dx = dx > 64 ? 64 : (dx < -64 ? -64 : dx); dy = dy > 64 ? 64 : (dy < -64 ? -64 : dy);
    { int z = v->zoom < 8 ? 8 : v->zoom;                       /* never below the farthest level's 8: the products below stay inside 32 bits */
      a = (dx * 4096) / z; b = -(dy * 4096) / z; }     /* the finger's move in 1/16 m on the rotated map: <= 64*4096/8 = 2^15 */
    wx = ((a * v->c + b * v->s + 16384) >> 15) * (1 << v->sh);   /* back through the rotation to world axes (far levels: a unit is 2^sh m) */
    wy = ((-a * v->s + b * v->c + 16384) >> 15) * (1 << v->sh);
    v->cx -= wx; v->cy -= wy; md_view_update(v);
}

/* world metres -> canvas pixels; returns 0 when the vertex is more than MD_FAR from the centre (callers then skip the segment) */
MD_FN int md_project(const MdView *v, int wx, int wy, int w, int h, int *sx, int *sy) {
    int dx = (wx - (v->cx >> 4)) >> v->sh, dy = (wy - (v->cy >> 4)) >> v->sh, rx, ry;
    if (dx > MD_FAR || dx < -MD_FAR || dy > MD_FAR || dy < -MD_FAR) return 0;
    rx = (dx * v->c - dy * v->s + 1024) >> 11;    /* 1/16 m: |dx*c| <= 2^14 * 2^15, both terms and their sum stay below 2^31; rounded, since 32767 is not exactly 1.0. Whole metres here would jitter by 4 px at 4 px/m */
    ry = (dx * v->s + dy * v->c + 1024) >> 11;
    *sx = w / 2 + ((rx * v->zoom) >> 12) - v->ox;  /* |rx| <= 23170*16, zoom <= 2^10: below 2^29 */
    *sy = h / 2 - ((ry * v->zoom) >> 12) + v->oy;  /* north is up at angle 0 */
    return 1;
}

/* one road segment (metres) -> clipped 2 px line; returns 1 if anything was drawn */
MD_FN int md_segment(MdCanvas *c, const MdView *v, int wx0, int wy0, int wx1, int wy1, md_u32 idx) {
    int x0, y0, x1, y1;
    if (!md_project(v, wx0, wy0, (int)c->w, (int)c->h, &x0, &y0)) return 0;
    if (!md_project(v, wx1, wy1, (int)c->w, (int)c->h, &x1, &y1)) return 0;
    if (!md_clip(&x0, &y0, &x1, &y1, (int)c->w, (int)c->h)) return 0;
    md_line2(c, x0, y0, x1, y1, idx);
    return 1;
}

/* ---- synthetic map for the probe and tests: npoly random-walk polylines of nseg segments of 40 m each,
   inside +-range metres; point (k, j) is at pts[2*(k*(nseg+1)+j)], pts[... + 1]; every 8th polyline is a major road ---- */
MD_FN md_u32 md_rand(md_u32 *s) { *s = *s * 1664525u + 1013904223u; return *s >> 8; }
MD_FN void md_synth(short *pts, md_u32 npoly, md_u32 nseg, int range, md_u32 seed) {
    md_u32 k, j, s = seed;
    for (k = 0; k < npoly; k++) {
        int x = (int)(md_rand(&s) % (md_u32)(2 * range + 1)) - range, y = (int)(md_rand(&s) % (md_u32)(2 * range + 1)) - range;
        md_u32 head = md_rand(&s) % 360u;
        for (j = 0; j <= nseg; j++) {
            short *p = pts + 2u * (k * (nseg + 1u) + j);
            p[0] = (short)x; p[1] = (short)y;
            head = (head + 360u + md_rand(&s) % 61u - 30u) % 360u;
            x += (40 * md_cos(head)) >> 15; y += (40 * md_sin(head)) >> 15;
            x = x > range ? range : (x < -range ? -range : x);
            y = y > range ? range : (y < -range ? -range : y);
        }
    }
}
MD_FN md_u32 md_poly_class(md_u32 k) { return (k & 7u) == 0u ? MD_MAJOR : MD_MINOR; }
#endif
