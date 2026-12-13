/* The Map app's on-picture controls (watch/map_app.c): drawn into the map bitmap itself, so they cost no LVGL objects and no
   memory, and hit-tested by position. Freestanding, host-tested (watch/tests/mapfile_test.c).

   Layout in the full-screen picture, 256 wide and up to 402 high (docs/map-app.md):
     closed header : gear (left, centre 40,50), the progress text in a fixed rounded box (76..179 x 22..77), X = exit (right, centre 216,50)
     open controls : header and tabs over the map; View and Track buttons at the bottom, Pace controls in the middle
     bottom left   : zoom in (+) above zoom out (-)
     bottom right  : the scale bar (its length is a label of the app, placed above it)
   Icons are made of lines, discs and arcs: the band font has no symbols for them. */
#ifndef FIT3_MAPUI_H
#define FIT3_MAPUI_H
#include "mapdraw.h"
#include "mapfile.h"

#define MU_FN static __attribute__((unused))

enum { MU_NONE = 0, MU_GEAR, MU_EXIT, MU_ZIN, MU_ZOUT, MU_ROTL, MU_FIT, MU_NORTH, MU_ROTR, MU_DEAD, MU_RING, MU_PLAY, MU_STOP, MU_REVERSE, MU_FORWARD, MU_MODE, MU_PACE_DN, MU_PACE_VAL, MU_PACE_UP, MU_CLOSE, MU_TAB_VIEW, MU_TAB_TRACK, MU_TAB_PACE, MU_SETTINGS, MU_SET_TIMEOUT, MU_SET_MUSIC, MU_SET_ROW0, MU_SET_ROW1, MU_SET_ROW2, MU_SET_ROW3, MU_SET_MORE, MU_BIG, MU_SET_ALERTS };
#define MU_HY 50                          /* centre line of the header icons (below the screen's rounded corners) */
#define MU_HEAD_H 96
#define MU_BAR_X0 6
#define MU_BAR_X1 250
#define MU_BAR_W 61                       /* four zones of 61 px from MU_BAR_X0 */
#define MU_SCALE_RIGHT 232
#define MU_ZOOM_X 58
#define MU_ZIN_Y(h) ((h) - 84)           /* the zoom buttons' centres, from the bottom of the picture of height h (with a GPS position: no dock) */
#define MU_ZOUT_Y(h) ((h) - 38)
#define MU_ZOOM_Y0(h) ((h) - 110)         /* the zoom column's hit zone starts here, split halfway */
#define MU_ZOOM_SPLIT(h) ((h) - 61)
#define MU_SCALE_Y(h) ((h) - 30)
#define MU_SCALE_Y_DOCK(h) ((h) - 100)   /* the scale above the dock */
#define MU_BAR_H 12                        /* the progress bar along the top edge */
#define MU_DOCK_Y0(h) ((h) - 84)           /* the closed screen's bottom dock, only while the offline estimate can run: zoom out, zoom in, play/pause */
#define MU_DOCK_ZIN_X 84
#define MU_DOCK_PLAY_X 164

#define MU_BTN_R 28                        /* the grey circle behind the gear and the X */
#define MU_TBOX_X0 76                      /* the progress text's fixed box between the gear and the X, as high as their circles */
#define MU_TBOX_X1 180
#define MU_TBOX_R 16
#define MU_RING_R 40                       /* and behind the progress ring (its outer edge is at 39.5) */
#define MU_DARK 0x2124u
#define MU_CYAN 0x05dfu                    /* Music player accent */
#define MU_BLUE 0x039fu                    /* the position dot's blue; the locate button when the map follows the position */
#define MU_TRACK 0x4a69u
#define MU_GREEN 0x07e0u
#define MU_WHITE 0xffffu
#define MU_RED 0xf986u

/* Pages: 0 closed, 1 View, 2 Track, 3 Pace. */
#define MU_BOTTOM(h) ((h) - 88)
#define MU_PACE_MODE(h) (110 + ((h) - 256) * 2 / 146)
#define MU_PACE_VALUE(h) (145 + ((h) - 256) * 18 / 146)
#define MU_PACE_BUTTON(h) (191 + ((h) - 256) * 57 / 146)
#define MU_PACE_END(h) (245 + ((h) - 256) * 105 / 146)
/* the tabs are 42 px tall on the screen; their touch zone runs further down, to the next control (the Pace rows, else well into the empty area) */
#define MU_TAB_END(menu, h) ((menu) == 3 ? MU_PACE_MODE(h) : 150)
MU_FN int mu_hit(int menu, int h, int x, int y) {
    if (x < 0 || x >= 256 || y < 0 || y >= h) return MU_NONE;
    if (menu) {
        if (y < 62) return menu <= 3 && x >= 198 ? MU_SETTINGS : MU_CLOSE;
        if (menu == 4) { int rowh = (h - 86) / 3; if (y < 74) return MU_DEAD; if (y < 74 + rowh) return MU_SET_TIMEOUT; if (y < 74 + 2 * rowh) return MU_SET_MUSIC; return MU_SET_ALERTS; }
        if (menu >= 5) {
            int rowh = (h - 110) / 4;
            if (y >= 70 && y < 70 + rowh * 4) return MU_SET_ROW0 + (y - 70) / rowh;
            return y >= 70 + rowh * 4 ? MU_SET_MORE : MU_DEAD;
        }
        if (y >= 62 && y < MU_TAB_END(menu, h)) return MU_TAB_VIEW + (x < 88 ? 0 : x < 168 ? 1 : 2);
        if (menu == 3) {
            if (y >= MU_PACE_MODE(h) && y < MU_PACE_VALUE(h)) return MU_MODE;
            if (y >= MU_PACE_VALUE(h) && y < MU_PACE_BUTTON(h)) return MU_PACE_VAL;
            if (y >= MU_PACE_BUTTON(h) && y < MU_PACE_END(h)) return x < 128 ? MU_PACE_DN : MU_PACE_UP;
        } else if (y >= MU_BOTTOM(h) - 6) {  /* expand the buttons to the bottom edge */
            int k = x / 64;
            if (menu == 1) return MU_ROTL + k;
            return k == 0 ? MU_REVERSE : k == 1 ? MU_PLAY : k == 2 ? MU_STOP : MU_FORWARD;
        }
        return MU_NONE;
    }
    if (y >= MU_DOCK_Y0(h)) return x < MU_DOCK_ZIN_X ? MU_ZOUT : x < MU_DOCK_PLAY_X ? MU_ZIN : MU_PLAY;
    if (y >= MU_HEAD_H) return MU_NONE;
    if (x < 85) return MU_GEAR;
    if (x >= 170) return MU_EXIT;
    return MU_RING;
}
MU_FN int mu_hit_offline(int menu, int offline, int h, int x, int y) {
    int hit = mu_hit(menu, h, x, y);
    if (!menu && !offline) {                                       /* with a GPS position (or no route) the closed screen keeps the small zoom column */
        if (hit == MU_PLAY || hit == MU_ZIN || hit == MU_ZOUT) hit = MU_NONE;
        if (x >= 0 && x < 256 && y >= MU_ZOOM_Y0(h) && x < MU_ZOOM_X && y < h) return y < MU_ZOOM_SPLIT(h) ? MU_ZIN : MU_ZOUT;
        return hit;
    }
    if (!offline && ((hit >= MU_PLAY && hit <= MU_PACE_UP))) return MU_DEAD;
    return hit;
}

/* ---- primitives ---- */
MU_FN int mu_pol(int r, int deg, int cos_not_sin) { int v = cos_not_sin ? md_cos((md_u32)(deg + 3600)) : md_sin((md_u32)(deg + 3600)); return (r * v + (v < 0 ? -16384 : 16384)) / 32768; }
/* Four subpixel samples give controls smooth edges without another framebuffer.  Blend
   against the current map pixel, so the same primitives work over roads and the menu. */
MU_FN void mu_blend(MdCanvas *c, int x, int y, md_u16 col, int coverage) {
    md_u8 *p; md_u16 old; int r, g, b;
    if (!coverage || (md_u32)x >= c->w || (md_u32)y >= c->h) return;
    if (coverage == 4) { mf_plot(c, x, y, col); return; }
    p = c->pix + (md_u32)y * c->stride + (md_u32)x * 2u;
    old = (md_u16)(p[0] | ((md_u16)p[1] << 8));
    r = (((old >> 11) * (4 - coverage)) + ((col >> 11) * coverage) + 2) >> 2;
    g = ((((old >> 5) & 63) * (4 - coverage)) + (((col >> 5) & 63) * coverage) + 2) >> 2;
    b = (((old & 31) * (4 - coverage)) + ((col & 31) * coverage) + 2) >> 2;
    mf_plot(c, x, y, (md_u16)((r << 11) | (g << 5) | b));
}
/* The heading light: a translucent blue cone from (cx, cy) that fades outwards, like the viewing beam of a map's position dot. deg is the
   direction on the screen, counter-clockwise from the +x axis (90 = up). Drawn under the dot, over the map. */
#define MU_BEAM_R 62
MU_FN void mu_heading(MdCanvas *c, int cx, int cy, int deg) {
    int ux = md_cos((md_u32)(deg + 3600)), uy = -md_sin((md_u32)(deg + 3600)), x, y;       /* Q15, screen axes */
    for (y = -MU_BEAM_R; y <= MU_BEAM_R; y++) for (x = -MU_BEAM_R; x <= MU_BEAM_R; x++) {
        int d2 = x * x + y * y, along = (x * ux + y * uy) >> 5, across = (x * uy - y * ux) >> 5, ac = across < 0 ? -across : across, lv;
        if (d2 > MU_BEAM_R * MU_BEAM_R || along <= 0 || ac * 3 > along * 2) continue;
        lv = d2 < 20 * 20 ? 3 : d2 < 40 * 40 ? 2 : 1;
        mu_blend(c, cx + x, cy + y, 0x5d3fu, lv);
    }
}
MU_FN void mu_disc(MdCanvas *c, int cx, int cy, int r, md_u16 col) {
    int y, x, sx, sy, rr = r * 4;
    for (y = -r - 1; y <= r; y++) for (x = -r - 1; x <= r; x++) {
        int cov = 0;
        for (sy = 1; sy <= 3; sy += 2) for (sx = 1; sx <= 3; sx += 2) {
            int dx = x * 4 + sx, dy = y * 4 + sy;
            if (dx * dx + dy * dy <= rr * rr) cov++;
        }
        mu_blend(c, cx + x, cy + y, col, cov);
    }
}
/* A fixed-size reference marker: a smooth teardrop (dark rim, white rim, red body, white eye). The point (cx, cy) is the geographic
   coordinate (the tip); the head sits above it, and the marker does not scale with the map. Each layer is the hull of a circle and the tip,
   sampled four times per pixel like mu_disc. MU_PIN_H is the marker's height above the point (for hit tests and label placement). */
#define MU_PIN_H 38
#define MU_PIN_RED 0xf0a2u
MU_FN void mu_pin_layer(MdCanvas *c, int cx, int cy, int hc, int r, int h0, int slope, int ty, md_u16 col) {
    int y, x, sx, sy;
    for (y = -(hc + r + 1); y <= 2; y++) for (x = -r - 1; x <= r; x++) {
        int cov = 0;
        for (sy = 1; sy <= 3; sy += 2) for (sx = 1; sx <= 3; sx += 2) {
            int u = x * 4 + sx, v = -(y * 4 + sy), w = v - hc * 4, in;
            in = u * u + w * w <= r * r * 16;
            if (!in && v >= h0 * 4 && v <= ty * 4) { int lim = (v - h0 * 4) * slope / 1024; in = u <= lim && u >= -lim; }
            cov += in;
        }
        mu_blend(c, cx + x, cy + y, col, cov);
    }
}
MU_FN void mu_ref_pin(MdCanvas *c, int cx, int cy) {
    mu_pin_layer(c, cx, cy, 23, 13, 0, 702, 16, 0x3800u);       /* rim */
    mu_pin_layer(c, cx, cy, 23, 11, 1, 591, 18, MU_WHITE);
    mu_pin_layer(c, cx, cy, 23, 9, 3, 516, 19, MU_PIN_RED);       /* body */
    mu_disc(c, cx, cy - 23, 4, MU_WHITE);
}

#define MU_REF_LABEL_W 160
#define MU_REF_LABEL_H 42
typedef struct { int x, y; } MuRefLabel;
MU_FN int mu_ref_labels_visible(int zoom) { return zoom >= mf_zooms[MF_NZOOM - 4u]; }
/* Position a label above or below its pin, keeping it inside the controls and
   away from previously placed labels. Later pins still retain their markers. */
MU_FN int mu_ref_label(int h, int x, int y, const MuRefLabel *used, md_u32 n, MuRefLabel *out) {
    int k, xx = x - MU_REF_LABEL_W / 2;
    if (xx < 0) xx = 0;
    if (xx > 256 - MU_REF_LABEL_W) xx = 256 - MU_REF_LABEL_W;
    for (k = 0; k < 2; k++) {
        int yy = k ? y + 3 : y - MU_PIN_H - 3 - MU_REF_LABEL_H; md_u32 i;
        if (yy < MU_HEAD_H || yy + MU_REF_LABEL_H > h - 110) continue;
        for (i = 0; i < n; i++)
            if (xx < used[i].x + MU_REF_LABEL_W && xx + MU_REF_LABEL_W > used[i].x &&
                yy < used[i].y + MU_REF_LABEL_H && yy + MU_REF_LABEL_H > used[i].y) break;
        if (i == n) { out->x = xx; out->y = yy; return 1; }
    }
    return 0;
}
/* Draw the GPS card in the map bitmap, like the other controls. The firmware's
   separate rounded LVGL object draws striped in the emulator. Labels stay LVGL. */
/* a dark rounded rectangle over x0..x1-1, y0..y1-1, corner radius r */
MU_FN void mu_rbox_col(MdCanvas *c, int x0, int y0, int x1, int y1, int r, md_u16 col) {
    int x, y;
    for (y = y0; y < y1; y++) for (x = x0; x < x1; x++) {
        int corner_x = x < x0 + r || x >= x1 - r;
        int corner_y = y < y0 + r || y >= y1 - r;
        if (!corner_x || !corner_y) mf_plot(c, x, y, col);
        else {
            int sx, sy, cov = 0, cx = 4 * (x < x0 + r ? x0 + r : x1 - r), cy = 4 * (y < y0 + r ? y0 + r : y1 - r);
            for (sy = 1; sy <= 3; sy += 2) for (sx = 1; sx <= 3; sx += 2) {
                int dx = x * 4 + sx - cx, dy = y * 4 + sy - cy;
                if (dx * dx + dy * dy <= 16 * r * r) cov++;
            }
            mu_blend(c, x, y, col, cov);
        }
    }
}
MU_FN void mu_rbox(MdCanvas *c, int x0, int y0, int x1, int y1, int r) { mu_rbox_col(c, x0, y0, x1, y1, r, MU_DARK); }
MU_FN void mu_gps_card(MdCanvas *c) { mu_rbox(c, 12, 104, 244, 190, 18); }
/* Popups retain LVGL hit targets and labels; these bitmap surfaces share the
   same smoothed corners as the controls, including over a changing map. */
MU_FN void mu_popup(MdCanvas *c, int kind, int top, int buttons) {
    int i;
    if (kind == 1) {
        mu_rbox_col(c,28,110,228,260,24,0x1082u);
        if (buttons) { mu_rbox(c,36,190,124,238,24); mu_rbox(c,132,190,220,238,24); }
    } else if (kind == 2) {
        for (i=0; i<3; i++) mu_rbox(c,48,top+i*68,208,top+i*68+56,16);
    } else if (kind == 3) {
        for (i=0; i<4; i++) mu_rbox(c,16+(i%2)*116,top+42+(i/2)*90,124+(i%2)*116,top+122+(i/2)*90,16);
    }
}
/* A true-scale uncertainty circle under the location dot. Only visit visible pixels, so a
   kilometre-scale network fix costs at most one viewport, even at maximum zoom.
   The caller supplies a centre inside the canvas. No square of a large radius is needed. */
MU_FN void mu_accuracy(MdCanvas *c, int cx, int cy, md_u32 accuracy_m, int zoom) {
    md_u32 radius;
    int x, y, rr, inner, xmin, xmax, ymin, ymax, full;
    if (!accuracy_m || zoom < MD_ZOOM_MIN || zoom > MD_ZOOM_MAX ||
        (md_u32)cx >= c->w || (md_u32)cy >= c->h) return;
    if (accuracy_m > 65535u) accuracy_m = 65535u;
    radius = (accuracy_m * (md_u32)zoom + 255u) / 256u;
    full = radius >= c->w + c->h;
    /* Normal map canvases are <=256x402. Bound squared distances independently of input. */
    if (c->w > 1024u || c->h > 1024u) return;
    rr = full ? 0 : (int)(radius * radius);
    inner = !full && radius > 2u ? (int)((radius - 2u) * (radius - 2u)) : 0;
    xmin = full || radius > (md_u32)cx ? 0 : cx - (int)radius;
    xmax = full || radius >= c->w - (md_u32)cx ? (int)c->w - 1 : cx + (int)radius;
    ymin = full || radius > (md_u32)cy ? 0 : cy - (int)radius;
    ymax = full || radius >= c->h - (md_u32)cy ? (int)c->h - 1 : cy + (int)radius;
    for (y = ymin; y <= ymax; y++) for (x = xmin; x <= xmax; x++) {
        int dx = x - cx, dy = y - cy, d = dx * dx + dy * dy;
        if (full || d <= rr) mu_blend(c, x, y, MU_BLUE, !full && d >= inner ? 3 : 1);
    }
}
/* Round-capped line, sampled at half-pixel intervals. All icon coordinates are
   small, keeping the squared-distance products safely within 32 bits. */
MU_FN void mu_line(MdCanvas *c, int x0, int y0, int x1, int y1, md_u16 col, int width) {
    int x, y, sx, sy, r = width * 2, dx = (x1 - x0) * 4, dy = (y1 - y0) * 4;
    int len = dx * dx + dy * dy, pad = (width + 2) / 2 + 1;
    int xmin = (x0 < x1 ? x0 : x1) - pad, xmax = (x0 > x1 ? x0 : x1) + pad;
    int ymin = (y0 < y1 ? y0 : y1) - pad, ymax = (y0 > y1 ? y0 : y1) + pad;
    for (y = ymin; y <= ymax; y++) for (x = xmin; x <= xmax; x++) {
        int cov = 0;
        for (sy = 1; sy <= 3; sy += 2) for (sx = 1; sx <= 3; sx += 2) {
            int px = (x - x0) * 4 + sx, py = (y - y0) * 4 + sy, dot = px * dx + py * dy;
            int inside;
            if (!len || dot <= 0) inside = px * px + py * py <= r * r;
            else if (dot >= len) { px -= dx; py -= dy; inside = px * px + py * py <= r * r; }
            else { long long cross = (long long)px * dy - (long long)py * dx; inside = cross * cross <= (long long)r * r * len; }
            cov += inside;
        }
        mu_blend(c, x, y, col, cov);
    }
}
/* Sample the actual circular band, rather than a polygon of rounded integer
   vertices. Sixteen coverage levels blend against the map or menu beneath. */
MU_FN void mu_arc(MdCanvas *c, int cx, int cy, int r, int t0, int t1, md_u16 col, md_u32 w) {
    int x, y, sx, sy, outer = r * 8 + (int)w * 4, inner = r * 8 - (int)w * 4;
    int extent = (outer + 7) / 8, sweep = t1 - t0;
    int ax = md_cos((md_u32)(t0 + 3600)) >> 7, ay = md_sin((md_u32)(t0 + 3600)) >> 7;
    int bx = md_cos((md_u32)(t1 + 3600)) >> 7, by = md_sin((md_u32)(t1 + 3600)) >> 7;
    for (y = -extent - 1; y <= extent; y++) for (x = -extent - 1; x <= extent; x++) {
        int coverage = 0, mx = x * 8 + 4, my = y * 8 + 4, centre = mx * mx + my * my;
        int lo = inner > 6 ? inner - 6 : 0, hi = outer + 6;
        if (centre < lo * lo || centre > hi * hi) continue;
        for (sy = 1; sy < 8; sy += 2) for (sx = 1; sx < 8; sx += 2) {
            int dx = x * 8 + sx, dy = -(y * 8 + sy), d = dx * dx + dy * dy;
            int left = ax * dy - ay * dx, right = dx * by - dy * bx;
            if (d <= outer * outer && (inner <= 0 || d >= inner * inner) &&
                (sweep >= 360 || (sweep <= 180 ? left >= 0 && right >= 0 : left >= 0 || right >= 0))) coverage++;
        }
        if (coverage) {
            int px = cx + x, py = cy + y; md_u8 *p; md_u16 old; int red, green, blue;
            if ((md_u32)px >= c->w || (md_u32)py >= c->h) continue;
            p = c->pix + (md_u32)py * c->stride + (md_u32)px * 2u;
            old = (md_u16)(p[0] | ((md_u16)p[1] << 8));
            red = (((old >> 11) * (16 - coverage)) + ((col >> 11) * coverage) + 8) >> 4;
            green = ((((old >> 5) & 63) * (16 - coverage)) + (((col >> 5) & 63) * coverage) + 8) >> 4;
            blue = (((old & 31) * (16 - coverage)) + ((col & 31) * coverage) + 8) >> 4;
            mf_plot(c, px, py, (md_u16)((red << 11) | (green << 5) | blue));
        }
    }
}

/* Composite both parts of the progress ring in one pass, so its antialiased
   outer edge blends with the map instead of retaining a grey track fringe. */
MU_FN void mu_progress(MdCanvas *c, int cx, int cy, md_u32 pct) {
    int x, y, sx, sy, start = 90 - (int)(pct * 360u / 100u), sweep = 90 - start;
    int ax = md_cos((md_u32)(start + 3600)) >> 7, ay = md_sin((md_u32)(start + 3600)) >> 7;
    int bx = md_cos(90u) >> 7, by = md_sin(90u) >> 7;
    int inner = 35 * 8 - 10 * 4, outer = 35 * 8 + 10 * 4;
    for (y = -43; y <= 42; y++) for (x = -43; x <= 42; x++) {
        int green = 0, track = 0, mx = x * 8 + 4, my = y * 8 + 4, centre = mx * mx + my * my;
        int lo = inner - 6, hi = outer + 6;
        if (centre < lo * lo || centre > hi * hi) continue;
        for (sy = 1; sy < 8; sy += 2) for (sx = 1; sx < 8; sx += 2) {
            int dx = x * 8 + sx, dy = -(y * 8 + sy), d = dx * dx + dy * dy;
            int left = ax * dy - ay * dx, right = dx * by - dy * bx;
            if (d < inner * inner || d > outer * outer) continue;
            if (sweep >= 360 || (sweep > 0 && (sweep <= 180 ? left >= 0 && right >= 0 : left >= 0 || right >= 0))) green++;
            else track++;
        }
        if (green + track) {
            int px = cx + x, py = cy + y, bg = 16 - green - track; md_u8 *p; md_u16 old; int red, g, blue;
            if ((md_u32)px >= c->w || (md_u32)py >= c->h) continue;
            p = c->pix + (md_u32)py * c->stride + (md_u32)px * 2u; old = (md_u16)(p[0] | ((md_u16)p[1] << 8));
            red = ((old >> 11) * bg + (MU_GREEN >> 11) * green + (MU_TRACK >> 11) * track + 8) >> 4;
            g = (((old >> 5) & 63) * bg + ((MU_GREEN >> 5) & 63) * green + ((MU_TRACK >> 5) & 63) * track + 8) >> 4;
            blue = ((old & 31) * bg + (MU_GREEN & 31) * green + (MU_TRACK & 31) * track + 8) >> 4;
            mf_plot(c, px, py, (md_u16)((red << 11) | (g << 5) | blue));
        }
    }
}

/* ---- icons, centred at (cx, cy), about 28 px across ---- */
MU_FN void mu_gear(MdCanvas *c, int cx, int cy, md_u16 col) {
    int k;
    for (k = 0; k < 8; k++) mu_line(c, cx + mu_pol(11, k * 45, 1), cy - mu_pol(11, k * 45, 0), cx + mu_pol(17, k * 45, 1), cy - mu_pol(17, k * 45, 0), col, 5u);
    mu_arc(c, cx, cy, 10, 0, 360, col, 6u);
}
MU_FN void mu_cross(MdCanvas *c, int cx, int cy, md_u16 col) {
    mu_line(c, cx - 9, cy - 9, cx + 9, cy + 9, col, 3u); mu_line(c, cx - 9, cy + 9, cx + 9, cy - 9, col, 3u);
}
MU_FN void mu_plus(MdCanvas *c, int cx, int cy, int plus) {
    mu_line(c, cx - 8, cy, cx + 8, cy, MU_WHITE, 3u);
    if (plus) mu_line(c, cx, cy - 8, cx, cy + 8, MU_WHITE, 3u);
}
/* a 270 degree circular arrow; ccw = 1 turns counter-clockwise (rotate left) */
MU_FN void mu_rot(MdCanvas *c, int cx, int cy, int ccw) {
    int s = ccw ? 135 : 45, dir = ccw ? 1 : -1, ex, ey, bx, by, te;
    te = s + dir * 270;
    mu_arc(c, cx, cy, 16, ccw ? s : te, ccw ? te : s, MU_WHITE, 5u);
    ex = cx + mu_pol(16, te, 1); ey = cy - mu_pol(16, te, 0);
    bx = -dir * -md_sin((md_u32)(te + 3600)); by = -dir * -md_cos((md_u32)(te + 3600));   /* the back direction, Q15, screen axes: -T, T = dir * (-sin t, -cos t) */
    {
        int sgn;
        for (sgn = -1; sgn <= 1; sgn += 2) {
            int cs = md_cos(40u), sn = sgn * md_sin(40u);
            int rx = (bx * cs - by * sn) >> 15, ry = (bx * sn + by * cs) >> 15;
            mu_line(c, ex, ey, ex + ((11 * rx) >> 15), ey + ((11 * ry) >> 15), MU_WHITE, 5u);
        }
    }
}
MU_FN void mu_locate(MdCanvas *c, int cx, int cy, md_u16 col) {
    int k;
    mu_arc(c, cx, cy, 13, 0, 360, col, 4u);
    for (k = 0; k < 4; k++) mu_line(c, cx + mu_pol(13, k * 90, 1), cy - mu_pol(13, k * 90, 0), cx + mu_pol(21, k * 90, 1), cy - mu_pol(21, k * 90, 0), col, 4u);
    mu_disc(c, cx, cy, 5, col);
}
/* the needle's red end points to north: the map is turned counter-clockwise by `angle`, so north is `angle` degrees counter-clockwise from up */
MU_FN void mu_compass(MdCanvas *c, int cx, int cy, md_u32 angle) {
    int i, a = (int)(angle % 360u), nx = -mu_pol(15, a, 0), ny = -mu_pol(15, a, 1);   /* screen offset of the north tip */
    mu_arc(c, cx, cy, 19, 0, 360, MU_WHITE, 4u);
    for (i = -6; i <= 6; i++) {
        int bx = cx + mu_pol(i, a, 1), by = cy - mu_pol(i, a, 0);                 /* the base, across the needle */
        mu_line(c, cx + nx, cy + ny, bx, by, MU_RED, 1u); mu_line(c, cx - nx, cy - ny, bx, by, MU_WHITE, 1u);
    }
}

/* Filled transport icons use the same four subpixel samples as the line icons. */
MU_FN void mu_transport(MdCanvas *c, int cx, int cy, int play, md_u16 col) {
    int x, y, sx, sy;
    for (y = -12; y < 12; y++) for (x = -11; x < 12; x++) {
        int cov = 0;
        for (sy = 1; sy <= 3; sy += 2) for (sx = 1; sx <= 3; sx += 2) {
            int px = x * 4 + sx, py = y * 4 + sy, ay = py < 0 ? -py : py;
            if (play) cov += ay <= 44 && px >= -40 && (px + 40) * 44 <= (44 - ay) * 84;
            else { int ax = px < 0 ? -px : px, dx = ax > 28 ? ax - 28 : 0, dy = ay > 28 ? ay - 28 : 0;
                   cov += ax <= 40 && ay <= 40 && dx * dx + dy * dy <= 144; }
        }
        mu_blend(c, cx + x, cy + y, col, cov);
    }
}

/* ---- the whole overlay. pct 0..100 is drawn only with has_progress; scale_px is the scale bar's length (0 = none); h = picture height ---- */
/* follow: the map follows the position, shown by the locate button turning blue */
MU_FN void mu_draw_ex(MdCanvas *c, int menu, md_u32 angle, md_u32 pct, int has_progress, md_u32 scale_px, int follow, int dock) {
    int h = (int)c->h, x0 = MU_SCALE_RIGHT - (int)scale_px, sy = menu || dock ? h - 100 : MU_SCALE_Y(h), k;
    if (pct > 100u) pct = 100u;
    if (menu) {
        int y = MU_BOTTOM(h) + 38;
        mu_rbox(c, 5, 12, 251, 57, 16);
        mu_line(c, 32, 25, 23, 34, MU_WHITE, 4); mu_line(c, 23, 34, 32, 43, MU_WHITE, 4);
        if (menu >= 4) {
            if (menu == 4) { int rh = (h - 86) / 3; for (k = 0; k < 3; k++) mu_rbox(c, 6, 74 + k * rh, 250, 74 + (k + 1) * rh - 6, 14); }
            else { int rowh = (h - 110) / 4; for (k = 0; k < (menu == 6 ? 2 : 4); k++) mu_rbox(c, 6, 70 + k * rowh, 250, 70 + (k + 1) * rowh - 5, 15); 
                if (menu == 5) mu_rbox(c, 6, 70 + 4 * rowh, 250, h - 12, 14); }
            return;
        }
        mu_rbox_col(c, 198, 16, 246, 53, 13, 0x39e7u); mu_gear(c, 222, 34, MU_WHITE);
        for (k = 0; k < 3; k++)
            mu_rbox_col(c, 5 + k * 83, 62, 83 + k * 83, 104, 15, k == menu - 1 ? MU_CYAN : MU_DARK);
        if (menu == 3) {
            mu_rbox(c, 12, MU_PACE_MODE(h), 244, MU_PACE_VALUE(h) - 6, 16);
            mu_line(c, 224, MU_PACE_MODE(h)+12, 231, MU_PACE_MODE(h)+19, MU_WHITE, 3);
            mu_line(c, 231, MU_PACE_MODE(h)+19, 224, MU_PACE_MODE(h)+26, MU_WHITE, 3);
            mu_rbox(c, 12, MU_PACE_VALUE(h), 244, MU_PACE_BUTTON(h)-6, 18);
            mu_rbox(c, 12, MU_PACE_BUTTON(h), 124, MU_PACE_END(h), 20);
            mu_rbox(c, 132, MU_PACE_BUTTON(h), 244, MU_PACE_END(h), 20);
            y = (MU_PACE_BUTTON(h)+MU_PACE_END(h))/2;
            mu_line(c, 52, y, 84, y, MU_WHITE, 7);
            mu_line(c, 172, y, 204, y, MU_WHITE, 7); mu_line(c, 188, y-16, 188, y+16, MU_WHITE, 7);
        } else {
            for (k = 0; k < 4; k++) mu_rbox_col(c, 6 + k * 62, MU_BOTTOM(h), 62 + k * 62, h - 12, 18, menu == 2 && k == 1 ? MU_CYAN : MU_DARK);
            if (menu == 1) {
                mu_rot(c, 35, y, 1); mu_locate(c, 97, y, follow ? MU_BLUE : MU_WHITE);
                mu_compass(c, 159, y, angle); mu_rot(c, 221, y, 0);
            } else {
                mu_line(c, 24, y, 46, y, MU_WHITE, 4); mu_line(c, 24, y, 32, y-8, MU_WHITE, 4); mu_line(c, 24, y, 32, y+8, MU_WHITE, 4);
                mu_transport(c, 97, y, 1, 0);
                mu_transport(c, 159, y, 0, MU_WHITE);
                mu_line(c, 210, y, 232, y, MU_WHITE, 4); mu_line(c, 232, y, 224, y-8, MU_WHITE, 4); mu_line(c, 232, y, 224, y+8, MU_WHITE, 4);
            }
        }
    } else {
        mu_rbox(c, 4, MU_HY - MU_BTN_R, 76, MU_HY + MU_BTN_R, 19); mu_rbox(c, 180, MU_HY - MU_BTN_R, 252, MU_HY + MU_BTN_R, 19);
        mu_rbox(c, MU_TBOX_X0, MU_HY-MU_BTN_R, MU_TBOX_X1, MU_HY+MU_BTN_R, MU_TBOX_R);
        mu_gear(c, 40, MU_HY, MU_WHITE); mu_cross(c, 216, MU_HY, MU_WHITE);
        if (dock) {
            mu_rbox(c, 6, h - 76, 80, h - 12, 20); mu_plus(c, 43, h - 44, 0);
            mu_rbox(c, 86, h - 76, 160, h - 12, 20); mu_plus(c, 123, h - 44, 1);
        } else {
            mu_rbox(c, 10, MU_ZIN_Y(h)-20, 50, MU_ZIN_Y(h)+20, 13); mu_plus(c, 30, MU_ZIN_Y(h), 1);
            mu_rbox(c, 10, MU_ZOUT_Y(h)-20, 50, MU_ZOUT_Y(h)+20, 13); mu_plus(c, 30, MU_ZOUT_Y(h), 0);
        }
    }
    if (has_progress) { int x, yy, end = (int)(c->w * pct / 100u);
        for (yy = 0; yy < MU_BAR_H && yy < h; yy++) for (x = 0; x < (int)c->w; x++) mf_plot(c, x, yy, x < end ? MU_GREEN : MU_TRACK);
    }
    if (scale_px && menu != 3) {
        mu_line(c, x0, sy, MU_SCALE_RIGHT, sy, 0, 5); mu_line(c, x0, sy-7, x0, sy+7, 0, 5); mu_line(c, MU_SCALE_RIGHT, sy-7, MU_SCALE_RIGHT, sy+7, 0, 5);
        mu_line(c, x0, sy, MU_SCALE_RIGHT, sy, MU_WHITE, 3); mu_line(c, x0, sy-7, x0, sy+7, MU_WHITE, 3); mu_line(c, MU_SCALE_RIGHT, sy-7, MU_SCALE_RIGHT, sy+7, MU_WHITE, 3);
    }
}

MU_FN void mu_draw(MdCanvas *c, int menu, md_u32 angle, md_u32 pct, int has_progress, md_u32 scale_px, int follow) { mu_draw_ex(c, menu, angle, pct, has_progress, scale_px, follow, 0); }

/* The closed screen's play/pause button (right of the zoom pair); drawn only while the offline estimate can run. */
MU_FN void mu_play_btn(MdCanvas *c, int h, int playing) {
    int y = h - 44;
    if (playing) { mu_rbox_col(c, 168, h - 76, 250, h - 12, 20, MU_CYAN); mu_line(c, 200, y - 12, 200, y + 12, 0, 6); mu_line(c, 218, y - 12, 218, y + 12, 0, 6); }
    else { mu_rbox(c, 168, h - 76, 250, h - 12, 20); mu_transport(c, 209, y, 1, MU_WHITE); }
}
/* Bold stroke digits for the alert strip and the expanded top button.  The firmware fonts top out at 86 px and are medium weight; these are
   drawn from polylines with a round brush (width 16% of the height, about Roboto Bold), so the number can be any height.  Glyph grid in
   half units: 12 wide (digits) by 20 tall; 99 lifts the pen, 100 ends the glyph. */
static const signed char mu_gl[][40] = {
/* 0 */ { 3,0, 9,0, 12,3, 12,17, 9,20, 3,20, 0,17, 0,3, 3,0, 100 },
/* 1 */ { 1,5, 6,0, 6,20, 100 },
/* 2 */ { 0,3, 3,0, 9,0, 12,3, 12,7, 0,20, 12,20, 100 },
/* 3 */ { 0,0, 12,0, 5,9, 9,9, 12,12, 12,17, 9,20, 3,20, 0,17, 100 },
/* 4 */ { 9,20, 9,0, 0,13, 12,13, 100 },
/* 5 */ { 12,0, 1,0, 0,9, 9,9, 12,12, 12,17, 9,20, 3,20, 0,17, 100 },
/* 6 */ { 11,1, 4,0, 0,4, 0,17, 3,20, 9,20, 12,17, 12,13, 9,10, 3,10, 0,13, 100 },
/* 7 */ { 0,0, 12,0, 5,20, 100 },
/* 8 */ { 3,0, 9,0, 12,3, 12,7, 9,10, 3,10, 0,7, 0,3, 3,0, 99, 3,10, 0,13, 0,17, 3,20, 9,20, 12,17, 12,13, 9,10, 100 },
/* 9 */ { 1,19, 8,20, 12,16, 12,3, 9,0, 3,0, 0,3, 0,7, 3,10, 9,10, 12,7, 100 },
/* % */ { 98,3,4, 98,13,16, 15,0, 1,20, 100 },
/* L */ { 0,0, 0,20, 11,20, 100 },
/* A */ { 0,20, 0,6, 3,0, 9,0, 12,6, 12,20, 99, 0,13, 12,13, 100 },
/* P */ { 0,20, 0,0, 9,0, 12,3, 12,9, 9,12, 0,12, 100 },
/* . */ { 1,19, 1,20, 100 },
/* k */ { 0,0, 0,20, 99, 12,6, 0,14, 99, 4,11, 12,20, 100 },
/* m */ { 0,6, 0,20, 99, 0,10, 3,6, 6,6, 8,10, 8,20, 99, 8,10, 11,6, 14,6, 16,10, 16,20, 100 },
};
MU_FN int mu_gi(char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch == '%' ? 10 : ch == 'L' ? 11 : ch == 'A' ? 12 : ch == 'P' ? 13 : ch == '.' ? 14 : ch == 'k' ? 15 : ch == 'm' ? 16 : -1; }
MU_FN int mu_gw2(char ch) { return ch == '%' || ch == 'm' ? 16 : ch == '.' ? 3 : ch == 'L' ? 11 : ch == ' ' ? 5 : 12; }
MU_FN int mu_text_w(const char *s, int h) {
    int n = 0, w2 = 0, sw = h * 16 / 100;
    for (; *s; s++) { w2 += mu_gw2(*s); n++; }
    w2 += 3 * (n - 1);
    return w2 * (h - sw) / 20 + sw;
}
MU_FN void mu_text(MdCanvas *c, const char *s, int cx, int cy, int h, md_u16 col) {
    int sw = h * 16 / 100, sh = h - sw, ox2 = 0, x0 = cx - mu_text_w(s, h) / 2 + sw / 2, y0 = cy - h / 2 + sw / 2;
    for (; *s; s++) {
        int g = mu_gi(*s), k, px = 0, py = 0, pen = 0;
        if (g >= 0) for (k = 0; mu_gl[g][k] != 100; k += (mu_gl[g][k] == 99 ? 1 : mu_gl[g][k] == 98 ? 3 : 2)) {
            int x, y;
            if (mu_gl[g][k] == 99) { pen = 0; continue; }
            if (mu_gl[g][k] == 98) { pen = 0; mu_disc(c, x0 + (ox2 + mu_gl[g][k + 1]) * sh / 20, y0 + mu_gl[g][k + 2] * sh / 20, sw * 3 / 4 + 1, col); continue; }
            x = x0 + (ox2 + mu_gl[g][k]) * sh / 20; y = y0 + mu_gl[g][k + 1] * sh / 20;
            if (pen) mu_line(c, px, py, x, y, col, sw);
            px = x; py = y; pen = 1;
        }
        ox2 += mu_gw2(*s) + 3;
    }
}
/* The tallest number height (<= maxh) whose text fits maxw. */
MU_FN int mu_fit_h(const char *s, int maxw, int maxh) { while (maxh > 12 && mu_text_w(s, maxh) > maxw) maxh -= 2; return maxh; }
/* The alert: a full-width black strip with cyan edges across the map, one bold number. */
MU_FN void mu_strip(MdCanvas *c, int y0, int y1, const char *s) {
    int x, y, h = mu_fit_h(s, 236, y1 - y0 - 28);
    for (y = y0; y < y1; y++) for (x = 0; x < 256; x++) mf_plot(c, x, y, (y < y0 + 3 || y >= y1 - 3) ? MU_CYAN : 0x0000u);
    mu_text(c, s, 128, (y0 + y1) / 2, h, MU_WHITE);
}
/* The percentage button enlarged in place: it grows from the top centre button's box (gear and X stay), bold number inside. */
MU_FN void mu_top_big(MdCanvas *c, const char *s) {
    mu_rbox_col(c, 62, MU_BAR_H + 3, 194, MU_HEAD_H - 6, 22, MU_CYAN);
    mu_rbox_col(c, 65, MU_BAR_H + 6, 191, MU_HEAD_H - 9, 19, MU_DARK);
    mu_text(c, s, 128, (MU_BAR_H + MU_HEAD_H) / 2 - 1, mu_fit_h(s, 112, 52), MU_WHITE);
}

/* Keep all Track glyphs legible when offline playback is unavailable. */
MU_FN void mu_track_disabled(MdCanvas *c) {
    int x, y, h = (int)c->h;
    for (y = MU_BOTTOM(h); y < h - 12; y++) for (x = 8; x < 248; x++) {
        md_u8 *p = c->pix + (md_u32)y * c->stride + (md_u32)x * 2u;
        md_u16 col = (md_u16)(p[0] | ((md_u16)p[1] << 8));
        if (col == MU_WHITE) { p[0] = 0x55; p[1] = 0xad; }
        else if (col == MU_CYAN) { p[0] = (md_u8)MU_DARK; p[1] = (md_u8)(MU_DARK >> 8); }
    }
    mu_transport(c, 97, MU_BOTTOM(h) + 38, 1, 0xad55u);
}

/* ---- the saved view (/user/mapview.bin, 20 bytes): zoom level, rotation, centre, and a key of the map it belongs to ---- */
#define MU_VIEW_BYTES 20u
MU_FN void mu_put32(md_u8 *p, md_u32 v) { p[0] = (md_u8)v; p[1] = (md_u8)(v >> 8); p[2] = (md_u8)(v >> 16); p[3] = (md_u8)(v >> 24); }
MU_FN md_u32 mu_get32(const md_u8 *p) { return (md_u32)p[0] | ((md_u32)p[1] << 8) | ((md_u32)p[2] << 16) | ((md_u32)p[3] << 24); }
MU_FN md_u32 mu_map_key(const MfMap *m, md_u32 fsize) { return fsize * 31u + m->nroads * 131u + m->length_m * 17u + m->nroute; }
MU_FN void mu_view_pack(md_u8 *b, md_u32 zl, md_u32 angle, int cx, int cy, md_u32 key) {
    b[0] = 'M'; b[1] = 'V'; b[2] = (md_u8)zl; b[3] = 0; b[4] = (md_u8)angle; b[5] = (md_u8)(angle >> 8); b[6] = 0; b[7] = 0;
    mu_put32(b + 8, key); mu_put32(b + 12, (md_u32)cx); mu_put32(b + 16, (md_u32)cy);
}
/* 1 = valid and for this map; the outputs are only set then */
MU_FN int mu_view_unpack(const md_u8 *b, md_u32 key, md_u32 *zl, md_u32 *angle, int *cx, int *cy) {
    int x = (int)mu_get32(b + 12), y = (int)mu_get32(b + 16), lim = MF_UNSCREEN_LIM * 16;   /* 1/16 m: a scaled map reaches 262 km */
    md_u32 ang = (md_u32)b[4] + ((md_u32)b[5] << 8);
    if (b[0] != 'M' || b[1] != 'V' || b[2] >= MF_NZOOM || ang >= 360u || mu_get32(b + 8) != key) return 0;
    if (x < -lim || x > lim || y < -lim || y > lim) return 0;
    *zl = b[2]; *angle = ang; *cx = x; *cy = y; return 1;
}
#endif
