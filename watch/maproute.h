/* Click-and-hold route finding on the band map (docs/map-app.md, "Click and hold route finding"). Freestanding, host-tested by tests/maproute_test.c.

   Band to phone: a long press on a plain map pixel is turned into map metres (mf_unscreen_m, mapfile.h), then into map-file units (mr_to_units), and sent as a notification reply:
       "GO <mode> <x> <y> <crc>"   mode: c car, b bike, w walking (chosen in a popup on the band before anything is sent);
                            x, y: signed decimal map-file units (metres divided by MfMap.scale) east and north of the map origin; crc: the map file's CRC32, eight lowercase hex digits
   (the identity the phone checks; the same CRC as POS3 and the slot index). Longest text: "GO w -32768 -32768 ffffffff", 27 characters.

   Phone to band, two parts. A route is only ever delivered whole and verified:
   1. the overlay MR_PATH (MAP_DIR "/maproute.bin"), one fixed path rewritten whole, at most MR_MAX_BYTES (1620) bytes, written (and read back) only for a found route;
      a failure never touches it:
       0  "RTE1"
       4  u32 sequence = the status sequence of the answer that announces it
       8  u32 CRC32 of the map the route is for
       12 u8 1 (route), 13 u8 zero
       14 u16 point count n, 2..MR_MAX_POINTS
       16 u32 route length in metres
       20 n x (i16 x, i16 y) map-file units east and north of the map origin; every segment at most MD_SEG_MAX_M metres along each axis
      The size must be exactly 20 + 4 n; anything else is not a record, so a rewrite in progress or a foreign file never draws.
   2. the outcome in the status file MR_STATUS_PATH, 8 bytes, the same kind of channel as /user/home_result.bin (written by the phone over the band's
      file service, polled by the band; the 48-byte home table has all 24 entries in use, so this has its own fixed file):
       0  "RRS1"
       4  u8 sequence (1..255, never 0; the phone bumps it for every answer; the band takes the first one different from the one it saw when it sent the request)
       5  u8 code: MR_OK or one of the failures below
       6  u16 zero
      MR_OK is written only after the overlay was written and read back identical, and its sequence is the overlay's. */
#ifndef FIT3_MAPROUTE_H
#define FIT3_MAPROUTE_H
#include "mapfile.h"
#include "mapdir.h"
#include "mapoffline.h"

#define MR_HEADER 20u
#define MR_MAX_POINTS 400u
/* Map-file coordinates are i16 units of `sc` metres (MfMap.scale, 1 for MAP1-3) east and north of the map origin; this file's route points and the GO command use
   the same units. Everything that moves between screen metres and map-file units goes through mr_to_units/mr_from_units and takes sc. */
#define MR_MAX_BYTES (MR_HEADER + 4u * MR_MAX_POINTS)
#define MR_PATH MAP_DIR "/maproute.bin"
#define MR_TEXT_MAX 32u                       /* buffer for mr_text, including the terminating zero */
#define MR_COL 0xf81fu                        /* magenta: the found route, apart from the orange route and the blue position */
#define MR_FN static __attribute__((unused))

#define MR_STATUS_PATH MAP_DIR "/maproutest.bin"
#define MR_STATUS_BYTES 8u
enum { MR_OK = 10, MR_NO_ROUTE = 11, MR_NO_START = 12, MR_TOO_FAR = 13, MR_UNKNOWN_MAP = 14, MR_EXPIRED = 15, MR_NET = 16, MR_REFUSED = 17, MR_BAD_ANSWER = 18,
       MR_WRITE_FAIL = 19, MR_VERIFY_FAIL = 20, MR_BAD_REQUEST = 21, MR_LAST = 21 };
/* local outcomes of the band: no reply in time, the announced overlay is missing or wrong */
enum { MR_E_TIMEOUT = 100, MR_E_FILE = 101 };

typedef struct { md_u32 seq, crc, n, length_m; const md_u8 *pts; } MrRec;

MR_FN md_u32 mr_put_int(char *out, md_u32 at, int v) {
    char t[12]; md_u32 u = v < 0 ? (md_u32)0 - (md_u32)v : (md_u32)v, n = 0;
    if (v < 0) out[at++] = '-';
    do { t[n++] = (char)('0' + u % 10u); u /= 10u; } while (u);
    while (n) out[at++] = t[--n];
    return at;
}
enum { MR_CAR = 0, MR_BIKE = 1, MR_WALK = 2 };
/* "GO m x y crc" into out (MR_TEXT_MAX bytes); returns the length without the zero. mode: MR_CAR, MR_BIKE or MR_WALK (anything else is walking) */
MR_FN md_u32 mr_text(char *out, md_u32 mode, int x_m, int y_m, md_u32 crc) {
    md_u32 n = 0, k;
    out[n++] = 'G'; out[n++] = 'O'; out[n++] = ' '; out[n++] = mode == MR_CAR ? 'c' : mode == MR_BIKE ? 'b' : 'w'; out[n++] = ' ';
    n = mr_put_int(out, n, x_m); out[n++] = ' ';
    n = mr_put_int(out, n, y_m); out[n++] = ' ';
    for (k = 0; k < 8u; k++) out[n++] = "0123456789abcdef"[(crc >> (28u - 4u * k)) & 15u];
    out[n] = 0;
    return n;
}

/* 1 and *r filled (r->pts points into b) when the n bytes read are exactly one sane route record; 0 otherwise.
   The checks make it safe to hand pts to the renderer: the count, the size and the segment lengths. */
MR_FN int mr_parse(int sc, const md_u8 *b, md_u32 n, MrRec *r) {
    md_u32 cnt, i; int px = 0, py = 0;
    if (n < MR_HEADER || n > MR_MAX_BYTES || b[0] != 'R' || b[1] != 'T' || b[2] != 'E' || b[3] != '1') return 0;
    cnt = mf_u16(b + 14);
    if (b[12] != 1u || b[13] != 0 || cnt < 2u || cnt > MR_MAX_POINTS || n != MR_HEADER + 4u * cnt) return 0;
    for (i = 0; i < cnt; i++) {
        int x = mf_pt(sc, b + MR_HEADER + 4u * i), y = mf_pt(sc, b + MR_HEADER + 4u * i + 2u);
        if (i && (x - px > MD_SEG_MAX_M || px - x > MD_SEG_MAX_M || y - py > MD_SEG_MAX_M || py - y > MD_SEG_MAX_M)) return 0;
        px = x; py = y;
    }
    r->seq = mf_u32(b + 4); r->crc = mf_u32(b + 8); r->n = cnt; r->length_m = mf_u32(b + 16); r->pts = b + MR_HEADER;
    return 1;
}
/* A restored overlay must match both the latest success sequence and map CRC. */
MR_FN int mr_confirmed(int sc, const md_u8 *b, md_u32 n, md_u32 seq, md_u32 crc, MrRec *r) {
    return seq && mr_parse(sc, b, n, r) && r->seq == seq && r->crc == crc;
}
/* Project a fresh GPS fix onto the calculated route, not the phone's saved-route
   progress. Length along the simplified geometry is scaled to the advertised
   route length. Near self-intersections, prefer the previous progress among
   segments within 10 m of the nearest one. No progress for coarse/off-route fixes. */
static inline __attribute__((always_inline)) int mr_project(const md_u8 *pts, md_u32 n, int sc, md_u32 length_m,
                     int x16, int y16, md_u32 accuracy, md_u32 prev_valid, md_u32 prev_pct,
                     md_u32 *pct, md_u32 *remaining) {
    md_u32 i, pass, total = 0, best_d2 = 0xffffffffu, best_at = 0, nearest_at = 0, best_diff = 0xffffffffu, limit = 0, target = 0;
    if (n < 2u || n > MR_MAX_POINTS || !length_m || length_m > MO_MAX_LENGTH || accuracy > 50u) return 0;
    for (pass = 0; pass < 2u; pass++) {
        md_u32 cum = 0;
        for (i = 0; i + 1u < n; i++) {
            const md_u8 *p = pts + 4u * i;
            int ax = mf_pt(sc, p) * 16, ay = mf_pt(sc, p+2) * 16;
            int dx = mf_pt(sc, p+4)*16-ax, dy = mf_pt(sc, p+6)*16-ay;
            int px = mf_cl16(x16-ax), py = mf_cl16(y16-ay), dot = px*dx+py*dy;
            md_u32 l2 = (md_u32)(dx*dx+dy*dy), u, len, d2, at, diff;
            int ex, ey;
            if (!l2) continue;
            u = dot <= 0 ? 0u : (md_u32)dot >= l2 ? 256u : ((md_u32)dot * 256u) / l2;
            ex = px - (dx*(int)u >> 8); ey = py - (dy*(int)u >> 8);
            d2 = (md_u32)(ex*ex+ey*ey); len = mf_isqrt(l2);
            at = cum + (len*u >> 8);
            if (!pass) { if (d2 < best_d2) { best_d2 = d2; best_at = at; } }
            else if (d2 <= limit && (at > nearest_at ? at-nearest_at : nearest_at-at) > 800u) {
                diff = at > target ? at-target : target-at;
                if (diff < best_diff) { best_diff = diff; best_at = at; }
            }
            cum += len;
        }
        if (!pass) {
            total = cum;
            if (!total || best_d2 > 1600u*1600u) return 0; /* >100 m off route */
            if (!prev_valid || prev_pct > 100u) break;
            target = total * prev_pct / 100u;
            nearest_at = best_at; best_diff = best_at > target ? best_at-target : target-best_at;
            limit = mf_isqrt(best_d2) + 160u; limit *= limit;
        }
    }
    *pct = best_at * 100u / total;
    *remaining = length_m - mo_route_scale(length_m, best_at, total);
    return 1;
}
/* The phone's answer in the status file: 1 with *seq and *code when the n bytes read are a whole record whose sequence is not seq0 (and not 0);
   an unknown code is reported as MR_BAD_ANSWER. 0 when there is nothing new, or the read is short or foreign. */
MR_FN int mr_answer(const md_u8 *b, md_u32 n, md_u32 seq0, md_u32 *code, md_u32 *seq) {
    md_u32 q, c;
    if (n != MR_STATUS_BYTES || b[0] != 'R' || b[1] != 'R' || b[2] != 'S' || b[3] != '1' || b[6] || b[7]) return 0;
    q = b[4]; c = b[5];
    if (!q || q == seq0 || c == 0u) return 0;
    *seq = q; *code = (c >= MR_OK && c <= MR_LAST) ? c : MR_BAD_ANSWER;
    return 1;
}
/* metres east/north of the origin (the view's unit) <-> map-file units; 0 when the units do not fit the i16 range */
MR_FN int mr_to_units(int sc, int metres, int *units) { int u = metres >= 0 ? (metres + sc / 2) / sc : -((-metres + sc / 2) / sc); if (u < -32768 || u > 32767) return 0; *units = u; return 1; }
MR_FN int mr_from_units(int sc, int units) { return units * sc; }

/* the text of the card for an outcome (title, detail); the title fits the card (about 24 characters) */
MR_FN const char *mr_title(md_u32 c) {
    return c == MR_OK ? "Route found" : c == MR_NO_ROUTE ? "No route" : c == MR_NO_START ? "No start position" : c == MR_TOO_FAR ? "Route too long" :
           c == MR_UNKNOWN_MAP ? "Map not on phone" : c == MR_EXPIRED ? "Request expired" : c == MR_NET ? "Routing offline" : c == MR_REFUSED ? "Routing refused" :
           c == MR_BAD_ANSWER ? "Bad routing answer" : c == MR_WRITE_FAIL ? "Route not sent" : c == MR_VERIFY_FAIL ? "Route check failed" : c == MR_BAD_REQUEST ? "Bad request" :
           c == MR_E_TIMEOUT ? "No reply from phone" : c == MR_E_FILE ? "Route file missing" : "Route error";
}
MR_FN const char *mr_detail(md_u32 c) {
    return c == MR_OK ? "" : c == MR_NO_ROUTE ? "Nothing to route to there" : c == MR_NO_START ? "Start GPS or load a route" : c == MR_TOO_FAR ? "Pick a closer point" :
           c == MR_UNKNOWN_MAP ? "Send the map again" : c == MR_EXPIRED ? "Hold again" : c == MR_NET ? "Phone has no internet" : c == MR_REFUSED ? "Check routing key/quota" :
           c == MR_BAD_ANSWER ? "Try again later" : c == MR_WRITE_FAIL ? "Band link failed. Retry" : c == MR_VERIFY_FAIL ? "Band file differs. Retry" : c == MR_BAD_REQUEST ? "Update the phone app" :
           "Hold the map to retry";
}

/* the found route, segment by segment, as wide as the orange route; the caller draws the destination pin. Returns the segments drawn. */
MR_FN md_u32 mr_draw(MdCanvas *c, const MdView *v, int sc, const md_u8 *pts, md_u32 n) {
    md_u32 w = MD_LEN_PX(v, 6u);
    if (w < 5u) w = 5u;
    return n >= 2u ? mf_poly(c, v, sc, pts, n, MR_COL, w) : 0u;      /* one run: mf_poly rounds the joins */
}
#endif
