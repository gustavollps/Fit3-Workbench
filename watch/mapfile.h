#ifndef FIT3_MAPFILE_H
#define FIT3_MAPFILE_H
/* The band map file (/user/map.bin) and the map app's road renderer. Freestanding like mapdraw.h (no libc, no libgcc,
   no globals, no 64-bit, no float), host-tested by tests/mapfile_test.c with fixtures from mapbin.py.

   File layout (written by the companion, android/.../map/MapFile.kt, MapBuilder.build; little endian):
     0  "MAP1"
     4  u16 road record count
     6  u16 route point count
     8  u32 route length in metres
    12  i32 origin latitude e7, 16 i32 origin longitude e7 (phone use only)
    20  road records: u8 class (0 major .. 3 paths), u8 point count, count x (i16 x, i16 y) metres east/north of the origin
        then the route: route count x (i16 x, i16 y)
   MAP2 adds a u16 water record count at offset 20, followed by roads, water records (same layout,
   class 0 river/canal or 1 stream/drain/ditch), then the route. MAP1 remains supported.
   MAP3 adds another u16 ring count at offset 22, followed after the waterways by rings:
   u8 role (0 outer, 1 inner), u16 point count, then i16 x/y points, implicitly closed.
   Each outer is followed by its holes; water bodies are unioned. The route follows the rings.
   MAP4 is the MAP3 header followed by u16 scale (metres per unit, 1..8) and a zero u16, so records start at offset 28. Every i16 of a
   MAP4 file (roads, water, rings, route) is in units of `scale` metres east/north of the origin; the band multiplies by the scale
   wherever it reads a point (mf_pt), so everything after that is in metres as before. MAP1-3 are scale 1.
   The file ends exactly after the route (the Kotlin decoder rejects trailing bytes too).

   mf_parse is stricter than the Kotlin decoder, on everything the builder guarantees: class <= 3, at least 2 points per
   record, either no route or at least 2 route points, every segment at most MD_SEG_MAX_M metres along each axis (MapBuilder cuts at 127 m minus the scale),
   size <= MF_MAX_BYTES (the builder's budget). A file that passes cannot make the renderer read outside the buffer. */
#include "mapdraw.h"

#define MF_FN static __attribute__((unused))
#define MF_HEADER 20u
#define MF_MAX_BYTES (512u * 1024u)

enum { MF_OK = 0, MF_MISSING, MF_TOO_BIG, MF_SHORT, MF_MAGIC, MF_BAD_CLASS, MF_BAD_COUNT, MF_BAD_SEGMENT, MF_TRAILING, MF_NO_ROUTE, MF_NOMEM, MF_STOP_OPUS };   /* MF_STOP_OPUS: Opus music holds memory and the map would pass the heap budget (heapguard.h) */

typedef struct {
    const md_u8 *buf; md_u32 size;
    md_u32 nroads, nwater, nrings, nroute, length_m, roads_off, water_off, rings_off, route_off;
    int scale;                           /* metres per stored unit (1 for MAP1-3) */
    int minx, miny, maxx, maxy;          /* bounding box of everything (metres) */
    int rminx, rminy, rmaxx, rmaxy;      /* bounding box of the route */
} MfMap;

MF_FN int mf_i16(const md_u8 *p) { return (int)(short)(md_u16)(p[0] | (p[1] << 8)); }
/* a stored coordinate in metres: sc is the file's metres per unit (MfMap.scale) */
MF_FN int mf_pt(int sc, const md_u8 *p) { return mf_i16(p) * sc; }
#define MF_FAR_BOX 0x3fffffff             /* box sentinel: the scaled coordinates no longer fit 16 bits */
MF_FN md_u32 mf_u16(const md_u8 *p) { return (md_u32)p[0] | ((md_u32)p[1] << 8); }
MF_FN md_u32 mf_u32(const md_u8 *p) { return mf_u16(p) | (mf_u16(p + 2) << 16); }

MF_FN const char *mf_error_text(int err) {
    switch (err) {
    case MF_OK: return "ok";
    case MF_MISSING: return "No map: send one from the phone";
    case MF_TOO_BIG: return "Map file too large";
    case MF_SHORT: return "Map file truncated: send it again";
    case MF_MAGIC: return "Not a map file: send it again";
    case MF_NOMEM: return "Not enough memory for the map";
    case MF_STOP_OPUS: return "Stop Opus music first, then open the map";
    default: return "Map file corrupt: send it again";
    }
}

/* checks a run of n points at p (all inside the buffer: the caller checked) and widens the box; 0 if a segment is too long */
MF_FN int mf_points(int sc, const md_u8 *p, md_u32 n, int *bb) {
    md_u32 i; int px = 0, py = 0;
    for (i = 0; i < n; i++, p += 4) {
        int x = mf_pt(sc, p), y = mf_pt(sc, p + 2);
        if (i) {
            int dx = x - px, dy = y - py;
            if (dx > MD_SEG_MAX_M || dx < -MD_SEG_MAX_M || dy > MD_SEG_MAX_M || dy < -MD_SEG_MAX_M) return 0;
        }
        if (x < bb[0]) bb[0] = x;
        if (y < bb[1]) bb[1] = y;
        if (x > bb[2]) bb[2] = x;
        if (y > bb[3]) bb[3] = y;
        px = x; py = y;
    }
    return 1;
}

/* validates the whole file; MF_OK fills m (m->buf points into buf, which must outlive m) */
MF_FN int mf_parse(MfMap *m, const md_u8 *buf, md_u32 size) {
    md_u32 off, k, version;
    int bb[4] = { MF_FAR_BOX, MF_FAR_BOX, -MF_FAR_BOX, -MF_FAR_BOX }, rb[4] = { MF_FAR_BOX, MF_FAR_BOX, -MF_FAR_BOX, -MF_FAR_BOX }, sc = 1;
    if (size > MF_MAX_BYTES) return MF_TOO_BIG;
    if (size < 4u) return MF_SHORT;
    if (buf[0] != 'M' || buf[1] != 'A' || buf[2] != 'P' || (buf[3] != '1' && buf[3] != '2' && buf[3] != '3' && buf[3] != '4')) return MF_MAGIC;
    version = buf[3] - '0';
    if (size < MF_HEADER) return MF_SHORT;
    if (version >= 2u && size < MF_HEADER + (version == 4u ? 8u : version == 3u ? 4u : 2u)) return MF_SHORT;
    m->nroads = mf_u16(buf + 4); m->nroute = mf_u16(buf + 6); m->length_m = mf_u32(buf + 8);
    m->nwater = version >= 2u ? mf_u16(buf + 20) : 0u;
    m->nrings = version >= 3u ? mf_u16(buf + 22) : 0u;
    if (version == 4u) { sc = (int)mf_u16(buf + 24); if (sc < 1 || sc > 8 || mf_u16(buf + 26)) return MF_BAD_COUNT; }
    m->scale = sc;
    off = MF_HEADER + (version == 4u ? 8u : version == 3u ? 4u : version == 2u ? 2u : 0u); m->roads_off = off;
    for (k = 0; k < m->nroads; k++) {
        md_u32 cls, n;
        if (size - off < 2u) return MF_SHORT;
        cls = buf[off]; n = buf[off + 1u];
        if (cls > 3u) return MF_BAD_CLASS;
        if (n < 2u) return MF_BAD_COUNT;
        off += 2u;
        if (size - off < n * 4u) return MF_SHORT;
        if (!mf_points(sc, buf + off, n, bb)) return MF_BAD_SEGMENT;
        off += n * 4u;
    }
    m->water_off = off;
    for (k = 0; k < m->nwater; k++) {
        md_u32 cls, n;
        if (size - off < 2u) return MF_SHORT;
        cls = buf[off]; n = buf[off + 1u];
        if (cls > 1u) return MF_BAD_CLASS;
        if (n < 2u) return MF_BAD_COUNT;
        off += 2u;
        if (size - off < n * 4u) return MF_SHORT;
        if (!mf_points(sc, buf + off, n, bb)) return MF_BAD_SEGMENT;
        off += n * 4u;
    }
    m->rings_off = off;
    for (k = 0; k < m->nrings; k++) {
        md_u32 role, n, j;
        if (size - off < 3u) return MF_SHORT;
        role = buf[off]; n = mf_u16(buf + off + 1u); off += 3u;
        if (role > 1u || (k == 0u && role != 0u)) return MF_BAD_CLASS;
        if (n < 3u) return MF_BAD_COUNT;
        if (size - off < n * 4u) return MF_SHORT;
        for (j = 0; j < n; j++) {
            int x = mf_pt(sc, buf + off + 4u * j), y = mf_pt(sc, buf + off + 4u * j + 2u);
            if (x < bb[0]) bb[0] = x;
            if (y < bb[1]) bb[1] = y;
            if (x > bb[2]) bb[2] = x;
            if (y > bb[3]) bb[3] = y;
        }
        off += n * 4u;
    }
    if (m->nroute == 1u || (!m->nroute && m->length_m)) return MF_NO_ROUTE;
    if (size - off < m->nroute * 4u) return MF_SHORT;
    if (!mf_points(sc, buf + off, m->nroute, rb)) return MF_BAD_SEGMENT;
    m->route_off = off;
    if (size - off != m->nroute * 4u) return MF_TRAILING;
    m->buf = buf; m->size = size;
    if (!m->nroute) {
        /* Area maps fit their actual geometry. An empty area remains centred at
           the geographic origin instead of inheriting the sentinel bounds. */
        if (!m->nroads && !m->nwater && !m->nrings) bb[0] = bb[1] = bb[2] = bb[3] = 0;
        rb[0] = bb[0]; rb[1] = bb[1]; rb[2] = bb[2]; rb[3] = bb[3];
    }
    m->rminx = rb[0]; m->rminy = rb[1]; m->rmaxx = rb[2]; m->rmaxy = rb[3];
    m->minx = bb[0] < rb[0] ? bb[0] : rb[0]; m->miny = bb[1] < rb[1] ? bb[1] : rb[1];
    m->maxx = bb[2] > rb[2] ? bb[2] : rb[2]; m->maxy = bb[3] > rb[3] ? bb[3] : rb[3];
    return MF_OK;
}

/* per-record bounding boxes (4 shorts per road: minx, miny, maxx, maxy, in file units: multiply by m->scale for metres), for skipping roads
   outside the view. Optional: the renderer works without them (bb = 0). */
MF_FN void mf_boxes(const MfMap *m, short *bb) {
    md_u32 off = m->roads_off, k;
    for (k = 0; k < m->nroads; k++) {
        md_u32 n = m->buf[off + 1u];
        int b[4] = { 32767, 32767, -32768, -32768 };
        mf_points(1, m->buf + off + 2u, n, b);
        bb[4u * k] = (short)b[0]; bb[4u * k + 1u] = (short)b[1]; bb[4u * k + 2u] = (short)b[2]; bb[4u * k + 3u] = (short)b[3];
        off += 2u + n * 4u;
    }
}

/* the road class under each route segment (segment i: route point i to i+1), so the route is drawn as wide as the road it follows:
   the widest class (lowest number) with a road segment within MF_ROUTE_NEAR metres of the segment's middle; 3 (a path) if none.
   out holds nroute bytes; bb (from mf_boxes) or 0 only speeds it up. */
#define MF_ROUTE_NEAR 12
MF_FN void mf_route_classes(const MfMap *m, const short *bb, md_u8 *out) {
    md_u32 i;
    for (i = 0; i < m->nroute; i++) {
        const md_u8 *rp = m->buf + m->route_off + 4u * i;
        md_u32 cls = 3u, k, off = m->roads_off;
        int mx, my;
        if (i + 1u >= m->nroute) { out[i] = 3; continue; }
        mx = (mf_pt(m->scale, rp) + mf_pt(m->scale, rp + 4)) / 2; my = (mf_pt(m->scale, rp + 2) + mf_pt(m->scale, rp + 6)) / 2;
        for (k = 0; k < m->nroads && cls > 0u; k++) {
            md_u32 n = m->buf[off + 1u], rc = m->buf[off], j;
            if (rc < cls && (!bb || !(bb[4u * k + 2u] * m->scale < mx - MF_ROUTE_NEAR || bb[4u * k] * m->scale > mx + MF_ROUTE_NEAR || bb[4u * k + 3u] * m->scale < my - MF_ROUTE_NEAR || bb[4u * k + 1u] * m->scale > my + MF_ROUTE_NEAR))) {
                const md_u8 *p = m->buf + off + 2u;
                for (j = 0; j + 1u < n; j++, p += 4) {
                    int ax = mf_pt(m->scale, p), ay = mf_pt(m->scale, p + 2), bx = mf_pt(m->scale, p + 4) - ax, by = mf_pt(m->scale, p + 6) - ay, px = mx - ax, py = my - ay, t, d2, ex, ey;
                    int len2 = bx * bx + by * by;
                    if (px > 200 || px < -200 || py > 200 || py < -200) continue;   /* far from this segment (keeps the products small) */
                    t = len2 ? (px * bx + py * by) : 0;                              /* the closest point: clamp t/len2 to 0..1 */
                    if (t <= 0) { ex = px; ey = py; }
                    else if (t >= len2) { ex = px - bx; ey = py - by; }
                    else { ex = px - (bx * t / len2); ey = py - (by * t / len2); }
                    d2 = ex * ex + ey * ey;
                    if (d2 <= MF_ROUTE_NEAR * MF_ROUTE_NEAR) { cls = rc; break; }
                }
            }
            off += 2u + n * 4u;
        }
        out[i] = (md_u8)cls;
    }
}

/* ---- zoom: a table of levels, Q8 pixels per unit (about x1.41 per step; the seven far levels at the start are x2 steps). A level is a zoom
   value and a shift (MdView.sh, mapdraw.h): the far levels 1/4 ... 1/128 of 8/256 px per metre are 8 px per unit of 2^sh metres. ---- */
#define MF_NZOOM 22u
static const md_u16 mf_zooms[MF_NZOOM] = { 8, 8, 8, 8, 8, 8, 8, 8, 11, 16, 23, 32, 45, 64, 91, 128, 181, 256, 362, 512, 724, 1024 };
static const md_u8 mf_zsh[MF_NZOOM] = { 7, 6, 5, 4, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
#define MF_FAR_LEVELS 7u         /* levels below this index draw only the larger roads (see mf_render_t) */
/* the zoom and shift of level k into a view (the caller calls md_view_update) */
MF_FN void mf_level(MdView *v, md_u32 k) { v->zoom = mf_zooms[k]; v->sh = (int)mf_zsh[k]; }
/* the zoom as Q16 pixels per metre (one number for animating between levels), and back */
MF_FN md_u32 mf_zoom_q16(const MdView *v) { return ((md_u32)v->zoom << 8) >> v->sh; }
MF_FN void mf_set_zoom_q16(MdView *v, md_u32 e) {
    int sh = 0;
    if (e < 16u) e = 16u;                                   /* the farthest level (zoom 8, sh 7): never a zero zoom, which the renderer divides by */
    if (e > 262144u) e = 262144u;
    while (sh < 7 && ((e << sh) >> 8) < 8u) sh++;
    v->sh = sh; v->zoom = (int)((e << sh) >> 8);
}
/* log2 of a Q16 zoom in Q8 (piecewise linear between powers of two: monotonic, exact at the powers) and its inverse: the zoom glide runs on this,
   so a trip across the 16384x range of levels moves through them evenly */
MF_FN md_u32 mf_zoom_log(md_u32 e) {
    md_u32 fl = 0;
    if (e < 1u) e = 1u;
    while ((e >> fl) > 1u) fl++;
    return (fl << 8) + (fl >= 8u ? (e >> (fl - 8u)) : (e << (8u - fl))) - 256u;
}
MF_FN md_u32 mf_zoom_exp(md_u32 l) { md_u32 fl = l >> 8; return ((256u + (l & 255u)) << fl) >> 8; }
/* the highest level at which a box of w x h metres fits in `px` pixels */
MF_FN md_u32 mf_fit_level(md_u32 w, md_u32 h, md_u32 px) {
    md_u32 span = w > h ? w : h, k = MF_NZOOM;
    while (k > 1u) {
        k--;
        if (span * mf_zooms[k] <= (px * 256u) << mf_zsh[k]) return k;
    }
    return 0;
}
/* the farthest level the view may zoom out to: the one that fits the whole map's box (everything, not only the route; at least 500 m across so a
   tiny map still has some surroundings), and one more out so a turned view still shows all of it. A 10 km walk never offers the 1000 km levels. */
MF_FN md_u32 mf_zmin(const MfMap *m, md_u32 px) {
    md_u32 w = (md_u32)(m->maxx - m->minx), h = (md_u32)(m->maxy - m->miny), k;
    if (w < 500u) w = 500u;
    if (h < 500u) h = 500u;
    k = mf_fit_level(w, h, px);
    return k ? k - 1u : 0u;
}
/* view on the whole route, north up; returns the zoom level */
MF_FN md_u32 mf_fit(const MfMap *m, MdView *v, md_u32 px) {
    md_u32 lv = mf_fit_level((md_u32)(m->rmaxx - m->rminx), (md_u32)(m->rmaxy - m->rminy), px);
    md_view_init(v, 0, 0, 0, mf_zooms[lv]); v->sh = (int)mf_zsh[lv];
    v->cx = (m->rminx + m->rmaxx) * 8; v->cy = (m->rminy + m->rmaxy) * 8;   /* the middle, in 1/16 m */
    md_view_update(v);
    return lv;
}
/* the level and the centre (1/16 m) that fit the box (metres) in px pixels with the view turned by `angle` degrees: the turned box's extent is a
   conservative bound (the corners), so the whole box shows in any orientation; the centre is the box's middle whatever the turn */
MF_FN md_u32 mf_fit_box(int minx, int miny, int maxx, int maxy, md_u32 angle, md_u32 px, int *cx, int *cy) {
    md_u32 w = (md_u32)(maxx - minx), h = (md_u32)(maxy - miny), s = (md_u32)(md_sin(angle) < 0 ? -md_sin(angle) : md_sin(angle)), c = (md_u32)(md_cos(angle) < 0 ? -md_cos(angle) : md_cos(angle));
    md_u32 rw = ((w * (c >> 5) + h * (s >> 5)) >> 10) + 1u, rh = ((w * (s >> 5) + h * (c >> 5)) >> 10) + 1u;   /* w, h <= 2^20 m: the sums stay below 2^32 */
    *cx = (minx + maxx) * 8; *cy = (miny + maxy) * 8;
    return mf_fit_level(rw, rh, px);
}
/* the re-centre button cycles: whole map, route, whole map, route... `last` is what the previous tap fitted (0: none since the view last changed,
   1 the map, 2 the route); returns what this tap fits. Without a route to show (or one that is the whole map) every tap fits the map. */
/* Cycle map, route, position; unavailable destinations are skipped. */
MF_FN md_u32 mf_recentre_next(md_u32 last, int has_route, int has_position) {
    if (last == 1u && has_route) return 2u;
    if ((last == 1u || last == 2u) && has_position) return 3u;
    return 1u;
}
/* keeps the view centre within the map's box plus a margin (metres), so a drag cannot lose the map */
MF_FN void mf_clamp(const MfMap *m, MdView *v, int margin) {
    int lo, hi;
    lo = (m->minx - margin) * 16; hi = (m->maxx + margin) * 16;
    v->cx = v->cx < lo ? lo : (v->cx > hi ? hi : v->cx);
    lo = (m->miny - margin) * 16; hi = (m->maxy + margin) * 16;
    v->cy = v->cy < lo ? lo : (v->cy > hi ? hi : v->cy);
    md_view_update(v);
}
/* ---- the heading of the route at a position: the angle to turn the map by (counter-clockwise degrees, so the road runs up the screen) ---- */
MF_FN md_u32 mf_isqrt(md_u32 v) { md_u32 r = 0, bit = 1u << 30; while (bit > v) bit >>= 2; while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; } return r; }
/* the compass bearing of (dx east, dy north): degrees clockwise from north, 0..359, +-1 degree; 0 for (0, 0) */
MF_FN md_u32 mf_bearing(int dx, int dy) {
    md_u32 ax = (md_u32)(dx < 0 ? -dx : dx), ay = (md_u32)(dy < 0 ? -dy : dy), lo, hi, a, t;
    while (ax > 32767u || ay > 32767u) { ax >>= 1; ay >>= 1; }
    if (!ax && !ay) return 0;
    lo = ax < ay ? ax : ay; hi = ax < ay ? ay : ax;
    for (a = 0; a < 45u; a++) if ((md_u32)md_sin(a) * hi >= (md_u32)md_cos(a) * lo) break;    /* the smallest angle whose tangent reaches lo / hi */
    t = ax <= ay ? a : 90u - a;                                                                 /* angle from north, 0..90 */
    if (dx >= 0) return dy >= 0 ? t : 180u - t;
    return dy < 0 ? 180u + t : (360u - t) % 360u;
}
#define MF_LOOK_16 640                    /* the heading is that of the route this far ahead (40 m, in 1/16 m): a curve does not make it jump from vertex to vertex */
#define MF_HEAD_SLACK_16 320              /* segments within this much (20 m) of the nearest one compete on progress */
#define MF_FAR_16 16384                   /* differences are clamped to 1024 m so the products fit 32 bits */
MF_FN int absdiff16(int a, int b) { return a > b ? a - b : b - a; }
MF_FN int mf_cl16(int v) { return v > MF_FAR_16 ? MF_FAR_16 : (v < -MF_FAR_16 ? -MF_FAR_16 : v); }
/* segment i (point i to i+1) as seen from (x16, y16): its length (1/16 m), the squared distance from the position to it, the position's share u (0..256) along it */
MF_FN void mf_seg16(const MfMap *m, md_u32 i, int x16, int y16, md_u32 *len, md_u32 *d2, md_u32 *u) {
    const md_u8 *p = m->buf + m->route_off + 4u * i;
    int ax = mf_pt(m->scale, p) * 16, ay = mf_pt(m->scale, p + 2) * 16, bx = mf_pt(m->scale, p + 4) * 16 - ax, by = mf_pt(m->scale, p + 6) * 16 - ay;
    int px = mf_cl16(x16 - ax), py = mf_cl16(y16 - ay), ex, ey, t, l2 = bx * bx + by * by, uu;
    t = px * bx + py * by;
    uu = (l2 > 0 && t > 0) ? (t >> 4) * 256 / ((l2 >> 4) + 1) : 0;
    if (uu > 256) uu = 256;
    ex = px - ((bx * uu) >> 8); ey = py - ((by * uu) >> 8);
    *len = mf_isqrt((md_u32)l2); *d2 = (md_u32)(ex * ex + ey * ey); *u = (md_u32)uu;
}
/* the heading for a position (sixteenths of a metre): the segment of the route nearest to it, or, among the nearly-as-near ones (a route that goes out
   and comes back, or crosses itself), the one closest to the progress (0..100 %, when has_pct); then the bearing from the position's projection on
   the route to the route MF_LOOK_16 further on. Returns 0 if there is no route. */
MF_FN int mf_route_heading(const MfMap *m, int x16, int y16, md_u32 has_pct, md_u32 pct, md_u32 *deg) {
    md_u32 i, len, d2, u, best = 0, bu = 0, dmin = 0xffffffffu, total = 0, cum = 0, target, bdiff = 0xffffffffu, lim, rem, blen = 0;
    int tx, ty, qx, qy;
    if (m->nroute < 2u) return 0;
    for (i = 0; i + 1u < m->nroute; i++) { mf_seg16(m, i, x16, y16, &len, &d2, &u); total += len; if (d2 < dmin) dmin = d2; }
    lim = mf_isqrt(dmin) + MF_HEAD_SLACK_16; lim *= lim;
    target = pct > 100u ? total : total / 100u * pct + total % 100u * pct / 100u;
    for (i = 0; i + 1u < m->nroute; cum += len, i++) {
        md_u32 diff;
        mf_seg16(m, i, x16, y16, &len, &d2, &u);
        if (d2 > lim) continue;
        if (has_pct) { md_u32 at = cum + (len * u >> 8); diff = at > target ? at - target : target - at; }
        else diff = d2;
        if (diff < bdiff) { bdiff = diff; best = i; bu = u; blen = len; }
    }
    { const md_u8 *p = m->buf + m->route_off + 4u * best;
      int ax = mf_pt(m->scale, p) * 16, ay = mf_pt(m->scale, p + 2) * 16, bx = mf_pt(m->scale, p + 4) * 16, by = mf_pt(m->scale, p + 6) * 16;
      qx = ax + (((bx - ax) * (int)bu) >> 8); qy = ay + (((by - ay) * (int)bu) >> 8);                 /* the projection */
      rem = blen - (blen * bu >> 8); tx = bx; ty = by;                                                /* walk to the point MF_LOOK_16 on */
      if ((md_u32)MF_LOOK_16 <= rem && blen) { tx = qx + (bx - qx) * MF_LOOK_16 / (int)rem; ty = qy + (by - qy) * MF_LOOK_16 / (int)rem; }
      else {
          md_u32 left = MF_LOOK_16 - rem; md_u32 j = best + 1u;
          while (j + 1u < m->nroute) {
              const md_u8 *s = m->buf + m->route_off + 4u * j;
              int sx = mf_pt(m->scale, s) * 16, sy = mf_pt(m->scale, s + 2) * 16, ex = mf_pt(m->scale, s + 4) * 16, ey = mf_pt(m->scale, s + 6) * 16;
              md_u32 sl = mf_isqrt((md_u32)((ex - sx) * (ex - sx) + (ey - sy) * (ey - sy)));
              tx = ex; ty = ey;
              if (left <= sl && sl) { tx = sx + (ex - sx) * (int)left / (int)sl; ty = sy + (ey - sy) * (int)left / (int)sl; break; }
              left -= sl; j++;
          }
      }
      if (absdiff16(tx, qx) + absdiff16(ty, qy) < 32) { tx = bx; ty = by; qx = ax; qy = ay; }          /* at the very end of the route: that segment's own direction */
    }
    *deg = mf_bearing(tx - qx, ty - qy);
    return 1;
}
/* a scale bar: the longest round length (metres) that is at most max_px long at this zoom; *px gets its length in pixels */
MF_FN md_u32 mf_scale(int zoom, int sh, md_u32 max_px, md_u32 *px) {
    static const md_u32 len[17] = { 200000, 100000, 50000, 20000, 10000, 5000, 2000, 1000, 500, 200, 100, 50, 20, 10, 5, 2, 1 };
    md_u32 k;
    for (k = 0; k < 17u; k++) {
        md_u32 p = (len[k] * (md_u32)zoom) >> (8 + sh);
        if (p <= max_px) { *px = p; return len[k]; }
    }
    *px = (md_u32)zoom >> (8 + sh); return 1;
}

/* ---- drawing, RGB565 only ---- */
MF_FN void mf_plot(MdCanvas *c, int x, int y, md_u16 col) {
    md_u8 *p;
    if ((md_u32)x >= c->w || (md_u32)y >= c->h) return;
    p = c->pix + (md_u32)y * c->stride + (md_u32)x * 2u; p[0] = (md_u8)col; p[1] = (md_u8)(col >> 8);
}
/* Blend a fractional edge pixel with what is already underneath it, in RGB565. */
MF_FN void mf_edge(MdCanvas *c, int x, int y, md_u16 col, md_u32 alpha) {
    md_u8 *p; md_u32 old, r, g, b;
    if (!alpha || (md_u32)x >= c->w || (md_u32)y >= c->h) return;
    if (alpha >= 256u) { mf_plot(c, x, y, col); return; }
    p = c->pix + (md_u32)y * c->stride + (md_u32)x * 2u;
    old = (md_u32)p[0] | ((md_u32)p[1] << 8);
    r = (((col >> 11) * alpha + (old >> 11) * (256u - alpha) + 128u) >> 8);
    g = ((((col >> 5) & 63u) * alpha + ((old >> 5) & 63u) * (256u - alpha) + 128u) >> 8);
    b = (((col & 31u) * alpha + (old & 31u) * (256u - alpha) + 128u) >> 8);
    old = (r << 11) | (g << 5) | b; p[0] = (md_u8)old; p[1] = (md_u8)(old >> 8);
}

/* A horizontal run of pixels x0..x1 (inclusive) on row y, clipped once, then written without per-pixel bounds checks. */
MF_FN void mf_run(MdCanvas *c, int x0, int x1, int y, md_u16 col) {
    md_u8 *p; md_u8 lo = (md_u8)col, hi = (md_u8)(col >> 8);
    if ((md_u32)y >= c->h) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= (int)c->w) x1 = (int)c->w - 1;
    if (x0 > x1) return;
    p = c->pix + (md_u32)y * c->stride + (md_u32)x0 * 2u;
    for (; x0 <= x1; x0++, p += 2) { p[0] = lo; p[1] = hi; }
}
/* A vertical run of pixels y0..y1 (inclusive) in column x. */
MF_FN void mf_vrun(MdCanvas *c, int x, int y0, int y1, md_u16 col) {
    md_u8 *p; md_u8 lo = (md_u8)col, hi = (md_u8)(col >> 8);
    if ((md_u32)x >= c->w) return;
    if (y0 < 0) y0 = 0;
    if (y1 >= (int)c->h) y1 = (int)c->h - 1;
    if (y0 > y1) return;
    p = c->pix + (md_u32)y0 * c->stride + (md_u32)x * 2u;
    for (; y0 <= y1; y0++, p += c->stride) { p[0] = lo; p[1] = hi; }
}

/* Fixed-point coverage along the minor axis gives diagonals soft edges without a second bitmap.
   Endpoints are clipped first; the small divisions and all products fit in signed 32 bits.
   Per step along the major axis: two soft edge pixels and a solid run between them, the run written in one clipped pass. */
MF_FN void mf_aa_line(MdCanvas *c, int x0, int y0, int x1, int y1, md_u16 col, md_u32 width) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int horiz = dx >= dy, major = horiz ? dx : dy, step = horiz ? (x1 >= x0 ? 1 : -1) : (y1 >= y0 ? 1 : -1);
    int pos = (horiz ? y0 : x0) * 256, delta = major ? ((horiz ? y1 - y0 : x1 - x0) * 256) / major : 0;
    int at = horiz ? x0 : y0, i;
    if (width < 1u) width = 1u;
    if (width > 80u) width = 80u;
    for (i = 0; i <= major; i++, at += step, pos += delta) {
        int start = pos - ((int)width - 1) * 128, base = start >> 8;
        md_u32 frac = (md_u32)(start - base * 256);
        if (horiz) { mf_edge(c, at, base, col, 256u - frac); mf_vrun(c, at, base + 1, base + (int)width - 1, col); mf_edge(c, at, base + (int)width, col, frac); }
        else { mf_edge(c, base, at, col, 256u - frac); mf_run(c, base + 1, base + (int)width - 1, at, col); mf_edge(c, base + (int)width, at, col, frac); }
    }
}
/* Bresenham, `width` copies (1..4) side by side across the minor axis: offsets 0, +1, -1, +2 */
MF_FN void mf_line(MdCanvas *c, int x0, int y0, int x1, int y1, md_u16 col, md_u32 width) {
    static const signed char offs[4] = { 0, 1, -1, 2 };
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy, horiz = dx >= dy;
    md_u32 k;
    if (width < 1u) width = 1u;
    if (width > 4u) width = 4u;
    for (;;) {
        int e2;
        for (k = 0; k < width; k++) { if (horiz) mf_plot(c, x0, y0 + offs[k], col); else mf_plot(c, x0 + offs[k], y0, col); }
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
/* a thick line: `width` px measured across the line (5..80), made of runs across the minor axis, and a round cap at both ends */
/* A joint between two route/road segments: an anti-aliased disc as wide as the narrower of the two lines. mf_aa_line's width is measured across the
   minor axis, so on a diagonal the line is only width * major / length wide; a disc of the nominal width stood out of the street at every bend.
   (dxa, dya) and (dxb, dyb) are the two segments' screen vectors. Radius in eighths of a pixel; four by four samples per pixel give the edge. */
MF_FN int mf_eff8(md_u32 w, int dx, int dy) {
    md_u32 ax = (md_u32)(dx < 0 ? -dx : dx), ay = (md_u32)(dy < 0 ? -dy : dy), major = ax > ay ? ax : ay, len = mf_isqrt(ax * ax + ay * ay);
    if (w > 80u) w = 80u;
    return len ? (int)(w * 4u * major / len) : 0;
}
MF_FN void mf_joint(MdCanvas *c, int cx, int cy, md_u32 wa, int dxa, int dya, md_u32 wb, int dxb, int dyb, md_u16 col) {
    int ra = mf_eff8(wa, dxa, dya), rb = mf_eff8(wb, dxb, dyb), r = ra < rb ? ra : rb, x, y, px = (r + 7) / 8 + 1, sx, sy;
    if (r < 6 || cx + px < 0 || cy + px < 0 || cx - px >= (int)c->w || cy - px >= (int)c->h) return;
    for (y = -px; y <= px; y++) for (x = -px; x <= px; x++) {
        int in = 0;
        for (sy = -3; sy <= 3; sy += 2) for (sx = -3; sx <= 3; sx += 2) { int u = x * 8 + sx, v = y * 8 + sy; in += u * u + v * v <= r * r; }
        if (in) mf_edge(c, cx + x, cy + y, col, (md_u32)in * 16u);
    }
}
MF_FN void mf_disc(MdCanvas *c, int cx, int cy, int r, md_u16 col) {
    int y, hw = r;
    if (cx + r < 0 || cy + r < 0 || cx - r >= (int)c->w || cy - r >= (int)c->h) return;
    for (y = 0; y <= r; y++) {                                              /* hw: the widest x with x*x + y*y <= r*r, shrinking as the rows leave the centre */
        while (hw > 0 && hw * hw + y * y > r * r) hw--;
        mf_run(c, cx - hw, cx + hw, cy + y, col);
        if (y) mf_run(c, cx - hw, cx + hw, cy - y, col);
    }
}
MF_FN void mf_wline(MdCanvas *c, int x0, int y0, int x1, int y1, md_u16 col, md_u32 width) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx - dy, horiz = dx >= dy;
    int major = horiz ? dx : dy, minor = horiz ? dy : dx, ext, half, k;
    if (width > 80u) width = 80u;
    ext = major ? (int)width * (major + ((minor * 3) >> 3)) / major : (int)width;     /* the run across the minor axis for a perpendicular width (length ~ major + 0.4 minor) */
    half = ext / 2;
    for (;;) {
        int e2;
        for (k = -half; k < ext - half; k++) { if (horiz) mf_plot(c, x0, y0 + k, col); else mf_plot(c, x0 + k, y0, col); }
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
/* Clip the centreline outside the bitmap by the maximum stroke width. Clipping it
   at the bitmap itself cuts a thick diagonal short before its edge reaches it. */
MF_FN md_u32 mf_poly(MdCanvas *c, const MdView *v, int sc, const md_u8 *p, md_u32 n, md_u16 col, md_u32 width) {
    md_u32 i, drawn = 0; int x0 = 0, y0 = 0, ok0, pdx = 0, pdy = 0, have_prev = 0;
    ok0 = md_project(v, mf_pt(sc, p), mf_pt(sc, p + 2), (int)c->w, (int)c->h, &x0, &y0);
    for (i = 1; i < n; i++) {
        int x1, y1, ok1, a, b, cc, d;
        p += 4;
        ok1 = md_project(v, mf_pt(sc, p), mf_pt(sc, p + 2), (int)c->w, (int)c->h, &x1, &y1);
        if (v->sh && ok0 && ok1 && x1 == x0 && y1 == y0) continue;      /* far levels: most segments are under a pixel */
        if (ok0 && ok1) {
            a = x0 + 82; b = y0 + 82; cc = x1 + 82; d = y1 + 82;
            if (md_clip(&a, &b, &cc, &d, (int)c->w + 164, (int)c->h + 164)) {
                mf_aa_line(c, a - 82, b - 82, cc - 82, d - 82, col, width);
                /* Round joins fill bends (not at the ends: terminal caps would protrude through junctions). */
                if (have_prev && width > 2u) mf_joint(c, x0, y0, width, pdx, pdy, width, x1 - x0, y1 - y0, col);
                pdx = x1 - x0; pdy = y1 - y0; have_prev = 1;
                drawn++;
            } else have_prev = 0;
        } else have_prev = 0;
        x0 = x1; y0 = y1; ok0 = ok1;
    }
    return drawn;
}

/* road style per class: colour (RGB565) and width; the route on top */
static const md_u16 mf_col[4] = { 0xbdf7u, 0xad55u, 0x94b2u, 0x73aeu };   /* subdued greys against black */
static const md_u8 mf_width[4] = { 3, 2, 1, 1 };
/* the smallest true width in metres per class, so the roads grow when zoomed in (major and secondary roads 15 m, streets 10 m, paths 5 m) */
static const md_u8 mf_minm[4] = { 15, 15, 10, 5 };
#define MF_ROUTE_COL 0xfd20u                                               /* orange */
#define MF_ROUTE_WIDTH 4u
#define MF_BG_COL 0x0000u
#define MF_WATER_COL 0x4dffu                                              /* bright cyan-blue */

/* Project polygon vertices even when their shoreline lies far outside the viewport.
   Splitting each product avoids overflow while retaining the same Q15 precision as md_project. */
MF_FN void mf_area_project(const MdView *v, int wx, int wy, int w, int h, int *sx, int *sy) {
    int dx = (wx - (v->cx >> 4)) >> v->sh, dy = (wy - (v->cy >> 4)) >> v->sh;
    int rx = dx * (v->c >> 11) - dy * (v->s >> 11) + ((dx * (v->c & 2047) - dy * (v->s & 2047) + 1024) >> 11);
    int ry = dx * (v->s >> 11) + dy * (v->c >> 11) + ((dx * (v->s & 2047) + dy * (v->c & 2047) + 1024) >> 11);
    int lim = 0x7fffffff / (v->zoom > 0 ? v->zoom : 1);     /* a scaled map reaches 262 km: clamp so rx * zoom cannot overflow (only vertices far beyond the screen move) */
    if (rx > lim) rx = lim; else if (rx < -lim) rx = -lim;
    if (ry > lim) ry = lim; else if (ry < -lim) ry = -lim;
    *sx = w / 2 + ((rx * v->zoom) >> 12) - v->ox;
    *sy = h / 2 - ((ry * v->zoom) >> 12) + v->oy;
}

/* 0 <= numerator <= denominator, Q12 without a potentially overflowing multiply. */
MF_FN int mf_fraction12(int numerator, int denominator) {
    int result = 0, i;
    if (denominator > 0 && denominator < (1 << 19)) return numerator >= denominator ? 4095 : (numerator << 12) / denominator;     /* the loop's value (it tops out at 4095), without the loop; the product stays below 2^31 */
    for (i = 0; i < 12; i++) {
        numerator *= 2; result *= 2;
        if (numerator >= denominator) { numerator -= denominator; result++; }
    }
    return result;
}

/* Water bodies as even-odd sets of rings (a role 0 ring starts a body, role 1 rings are its holes), each body unioned with the
   earlier ones. The canvas is done in bands of MF_BAND rows with a 1-bit mask per row: an edge that crosses a row toggles every
   bit from the crossing to the right edge, a finished body paints its set bits. A ring whose projected box misses the canvas is
   skipped (its crossings per row are even, so it changes nothing). Cost is rings x vertices per band, not per row. */
#define MF_BAND 32u
MF_FN void mf_band_flush(MdCanvas *c, md_u32 mask[MF_BAND][8], md_u32 y0, md_u32 rows) {
    md_u32 r, k, nw = (c->w + 31u) >> 5, b;
    for (r = 0; r < rows; r++) {
        for (k = 0; k < nw; k++) {
            md_u32 wd = mask[r][k];
            if (!wd) continue;
            for (b = 0; b < 32u; b++) {
                md_u32 x = k * 32u + b;
                if (x < c->w && ((wd >> b) & 1u)) mf_plot(c, (int)x, (int)(y0 + r), MF_WATER_COL);
            }
            mask[r][k] = 0;
        }
    }
}
MF_FN void mf_areas(MdCanvas *c, const MdView *v, const MfMap *m) {
    md_u32 mask[MF_BAND][8];
    md_u32 y0, off, k, r, i, nw = (c->w + 31u) >> 5;
    if (c->w > 256u) return;
    for (y0 = 0; y0 < c->h; y0 += MF_BAND) {
        md_u32 rows = c->h - y0 < MF_BAND ? c->h - y0 : MF_BAND;
        for (r = 0; r < MF_BAND; r++) for (i = 0; i < 8u; i++) mask[r][i] = 0;
        off = m->rings_off;
        for (k = 0; k < m->nrings; k++) {
            md_u32 role = m->buf[off], n = mf_u16(m->buf + off + 1u), j;
            const md_u8 *p = m->buf + off + 3u;
            int x0, y0p, x1, y1, bx0 = 0x7fffffff, bx1 = -0x7fffffff, by0 = 0x7fffffff, by1 = -0x7fffffff;
            if (role == 0u && k) mf_band_flush(c, mask, y0, rows);
            for (j = 0; j < n; j++) {                                    /* the ring's projected box, only the band's rows matter for y */
                mf_area_project(v, mf_pt(m->scale, p + 4u * j), mf_pt(m->scale, p + 4u * j + 2u), (int)c->w, (int)c->h, &x1, &y1);
                if (x1 < bx0) bx0 = x1;
                if (x1 > bx1) bx1 = x1;
                if (y1 < by0) by0 = y1;
                if (y1 > by1) by1 = y1;
            }
            if (bx1 >= 0 && bx0 < (int)c->w && by1 >= (int)y0 && by0 < (int)(y0 + rows)) {
                mf_area_project(v, mf_pt(m->scale, p + 4u * (n - 1u)), mf_pt(m->scale, p + 4u * (n - 1u) + 2u), (int)c->w, (int)c->h, &x0, &y0p);
                for (j = 0; j < n; j++) {
                    mf_area_project(v, mf_pt(m->scale, p + 4u * j), mf_pt(m->scale, p + 4u * j + 2u), (int)c->w, (int)c->h, &x1, &y1);
                    {
                        int lo = y0p < y1 ? y0p : y1, hi = y0p < y1 ? y1 : y0p, ys, ye, y;
                        ys = lo > (int)y0 ? lo : (int)y0; ye = hi - 1 < (int)(y0 + rows) - 1 ? hi - 1 : (int)(y0 + rows) - 1;
                        /* the old rule: a row y is crossed when (y0 <= y < y1) or (y1 <= y < y0), i.e. lo <= y < hi */
                        for (y = ys; y <= ye; y++) {
                            int dy = y1 - y0p, d = y - y0p, dx = x1 - x0, t, cross; md_u32 *row = mask[y - (int)y0], w;
                            t = mf_fraction12(d < 0 ? -d : d, dy < 0 ? -dy : dy);
                            cross = x0 + (dx / 4096) * t + ((dx % 4096) * t) / 4096;
                            if (cross < 0) cross = 0;
                            if (cross >= (int)c->w) continue;
                            w = (md_u32)cross >> 5;
                            row[w] ^= ~0u << ((md_u32)cross & 31u);
                            for (w++; w < nw; w++) row[w] ^= ~0u;
                        }
                    }
                    x0 = x1; y0p = y1;
                }
            }
            off += 3u + n * 4u;
        }
        mf_band_flush(c, mask, y0, rows);
    }
}

/* the picture's zeroing (word writes when aligned) */
MF_FN void mf_clear(MdCanvas *c) {
    { md_u32 i = 0, n = md_bytes(c);
      if ((((md_u32)(unsigned long)c->pix) & 3u) == 0u) { md_u32 *q = (md_u32 *)c->pix; for (; i + 4u <= n; i += 4u) *q++ = 0u; }
      for (; i < n; i++) c->pix[i] = 0; }
}
/* the route line alone, on top of whatever is in the picture: each segment as wide as the road under it (a path when unknown). Returns the segments drawn. */
MF_FN md_u32 mf_route_draw(MdCanvas *c, const MdView *v, const MfMap *m, const md_u8 *rcls) {
    md_u32 k, drawn = 0;
    { int pdx = 0, pdy = 0, have = 0; md_u32 pw = 0;
    for (k = 0; k + 1u < m->nroute; k++) {                    /* the route on top, each segment as wide as the road under it (a path when unknown) */
        md_u32 w = MD_LEN_PX(v, mf_minm[rcls ? rcls[k] & 3u : 3u]);
        if (w < MF_ROUTE_WIDTH) w = MF_ROUTE_WIDTH;
        drawn += mf_poly(c, v, m->scale, m->buf + m->route_off + 4u * k, 2u, MF_ROUTE_COL, w);
        { int x, y, x1, y1, ok = md_project(v, mf_pt(m->scale, m->buf + m->route_off + 4u * k), mf_pt(m->scale, m->buf + m->route_off + 4u * k + 2u), (int)c->w, (int)c->h, &x, &y);
          int ok1 = md_project(v, mf_pt(m->scale, m->buf + m->route_off + 4u * k + 4u), mf_pt(m->scale, m->buf + m->route_off + 4u * k + 6u), (int)c->w, (int)c->h, &x1, &y1);
          if (ok && ok1) {
              if (have && w > 2u) mf_joint(c, x, y, pw, pdx, pdy, w, x1 - x, y1 - y, MF_ROUTE_COL);   /* as wide as the narrower line at the bend */
              pdx = x1 - x; pdy = y1 - y; pw = w; have = 1;
          } else have = 0; }
    }
    }
    return drawn;
}
/* route-only frame (decision in mapmode.h): cleared background and the route, no water, roads or areas. Cheap enough not to starve the audio engine. */
MF_FN md_u32 mf_render_route(MdCanvas *c, const MdView *v, const MfMap *m, const md_u8 *rcls) { mf_clear(c); return mf_route_draw(c, v, m, rcls); }
/* the whole picture: background, roads class 3 first up to class 0, then the route. bb (from mf_boxes) or 0.
   Returns the segments drawn. */
MF_FN md_u32 mf_render_t(MdCanvas *c, const MdView *v, const MfMap *m, const short *bb, const md_u8 *rcls, md_u32 (*clk)(void), md_u32 *st) {
    md_u32 pass, k, drawn = 0;
    int r, cx = v->cx >> 4, cy = v->cy >> 4;
    /* radius of the visible circle in metres: half the diagonal in px / (zoom / 256), plus the line width */
    r = (int)((((c->w + c->h) * 256u / 2u + 84u * 256u) << v->sh) / (md_u32)v->zoom) + 2;
    mf_clear(c);
    if (m->nrings) mf_areas(c, v, m);
    if (clk) st[0] = clk();                                   /* clear and water bodies done */
    { md_u32 off = m->water_off;
      for (k = 0; k < m->nwater; k++) {
          md_u32 cls = m->buf[off], n = m->buf[off + 1u];
          const md_u8 *p = m->buf + off + 2u;
          md_u32 j; int left = MF_FAR_BOX, bottom = MF_FAR_BOX, right = -MF_FAR_BOX, top = -MF_FAR_BOX;
          md_u32 w = MD_LEN_PX(v, cls == 0u ? 12u : 5u);
          if (w < (cls == 0u ? 4u : 2u)) w = cls == 0u ? 4u : 2u;
          if (v->sh && cls != 0u) { off += 2u + n * 4u; continue; }        /* far levels: rivers only */
          /* Test the world-space bounds before projecting each segment. The same
             conservative radius used for roads includes even the widest stroke. */
          for (j = 0; j < n; j++) {
              int x = mf_pt(m->scale, p + 4u * j), y = mf_pt(m->scale, p + 4u * j + 2u);
              if (x < left) left = x;
              if (x > right) right = x;
              if (y < bottom) bottom = y;
              if (y > top) top = y;
          }
          if (!(right < cx - r || left > cx + r || top < cy - r || bottom > cy + r))
              drawn += mf_poly(c, v, m->scale, p, n, MF_WATER_COL, w);
          off += 2u + n * 4u;
      } }
    if (clk) st[1] = clk();                                   /* waterways done */
    for (pass = 0; pass < 4u; pass++) {
        md_u32 cls = 3u - pass, off = m->roads_off;
        for (k = 0; k < m->nroads; k++) {
            md_u32 n = m->buf[off + 1u];
            if (m->buf[off] == cls && !(v->sh && cls > (v->sh >= 3 ? 0u : 1u))) {      /* far levels: only major roads (class 0) from sh 3 (1/256 px per metre) down, classes 0-1 at sh 1-2 */
                const short *b = bb ? bb + 4u * k : 0;
                if (!b || !(b[2] * m->scale < cx - r || b[0] * m->scale > cx + r || b[3] * m->scale < cy - r || b[1] * m->scale > cy + r)) {
                    md_u32 w = MD_LEN_PX(v, mf_minm[cls]);                              /* the true width in px at this zoom */
                    if (w < mf_width[cls]) w = mf_width[cls];
                    drawn += mf_poly(c, v, m->scale, m->buf + off + 2u, n, mf_col[cls], w);
                }
            }
            off += 2u + n * 4u;
        }
    }
    if (clk) st[2] = clk();                                   /* roads done */
    drawn += mf_route_draw(c, v, m, rcls);
    return drawn;
}
MF_FN md_u32 mf_render(MdCanvas *c, const MdView *v, const MfMap *m, const short *bb, const md_u8 *rcls) { return mf_render_t(c, v, m, bb, rcls, 0, 0); }

/* the same for a point in sixteenths of a metre (the position dot, which glides between fixes): the whole metres go through the
   metre arithmetic of md_project, the sixteenths are added after the rotation, and the centre's own fraction cancels exactly
   (so for whole metres this equals mf_screen) */
MF_FN int mf_screen16(const MdView *v, int x16, int y16, int w, int h, int *sx, int *sy) {
    int dx = ((x16 >> 4) - (v->cx >> 4)) >> v->sh, dy = ((y16 >> 4) - (v->cy >> 4)) >> v->sh, fx = v->sh ? 0 : (x16 & 15) - (v->cx & 15), fy = v->sh ? 0 : (y16 & 15) - (v->cy & 15), rx, ry;
    if (dx > MD_FAR || dx < -MD_FAR || dy > MD_FAR || dy < -MD_FAR) return 0;
    rx = ((dx * v->c - dy * v->s + 1024) >> 11) + ((fx * v->c - fy * v->s + 16384) >> 15);
    ry = ((dx * v->s + dy * v->c + 1024) >> 11) + ((fx * v->s + fy * v->c + 16384) >> 15);
    *sx = w / 2 + ((rx * v->zoom) >> 12);
    *sy = h / 2 - ((ry * v->zoom) >> 12);
    return *sx >= 0 && *sx < w && *sy >= 0 && *sy < h;
}
/* r * c / 32768 rounded, for |r| < 2^20 and |c| <= 32767 without a product beyond 32 bits */
MF_FN int mf_mul15(int r, int c) { int hi = r >> 8, lo = r & 255; return (hi * c + ((lo * c) >> 8) + 64) >> 7; }
/* The inverse of mf_screen16 (docs/map-app.md, "Click and hold route finding"): the canvas pixel (sx, sy) to the point it shows, in sixteenths of a
   metre east and north of the map origin. The centre of the pixel is taken, so the forward projection of the result is that pixel (within one
   pixel with a rotated view: mf_screen16 rounds its rotation in two places). Returns 0 for a pixel outside the canvas or a view with no zoom. */
MF_FN int mf_unscreen16(const MdView *v, int w, int h, int sx, int sy, int *x16, int *y16) {
    int ax, ay, rx, ry;
    if (v->zoom <= 0 || v->sh || sx < 0 || sx >= w || sy < 0 || sy >= h) return 0;
    ax = (2 * (sx - w / 2) + 1) * 2048; ay = -(2 * (sy - h / 2) - 1) * 2048;      /* half pixels in 1/4096 px, |a| <= 2^20; the row is mirrored (mf_screen16 floors ry, y grows down), so its centre is at +0.5 */
    rx = (ax >= 0 ? ax + v->zoom / 2 : ax - v->zoom / 2) / v->zoom;               /* rounded, sixteenths of a metre on the rotated map */
    ry = (ay >= 0 ? ay + v->zoom / 2 : ay - v->zoom / 2) / v->zoom;
    *x16 = v->cx + mf_mul15(rx, v->c) + mf_mul15(ry, v->s);
    *y16 = v->cy - mf_mul15(rx, v->s) + mf_mul15(ry, v->c);
    return 1;
}
/* the same in whole metres (rounded); 0 when it is beyond MF_UNSCREEN_LIM metres from the origin (the caller then converts to file units and checks 16 bits) */
#define MF_UNSCREEN_LIM 1000000
MF_FN int mf_unscreen_m(const MdView *v, int w, int h, int sx, int sy, int *x_m, int *y_m) {
    int a, b;
    if (!mf_unscreen16(v, w, h, sx, sy, &a, &b)) return 0;
    a = (a + 8) >> 4; b = (b + 8) >> 4;
    if (a < -MF_UNSCREEN_LIM || a > MF_UNSCREEN_LIM || b < -MF_UNSCREEN_LIM || b > MF_UNSCREEN_LIM) return 0;
    *x_m = a; *y_m = b;
    return 1;
}
/* where a point (metres) is on the canvas; 0 if it is outside it (the position dot is then hidden) */
MF_FN int mf_screen(const MdView *v, int x_m, int y_m, int w, int h, int *sx, int *sy) {
    if (!md_project(v, x_m, y_m, w, h, sx, sy)) return 0;
    return *sx >= 0 && *sx < w && *sy >= 0 && *sy < h;
}
#endif
