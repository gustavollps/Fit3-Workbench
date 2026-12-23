/* Photo app files (docs/photo-app.md), written by the companion (android PhotoFrame.kt, same layouts), read by watch/photo_app.c.
   Freestanding and host-tested (watch/tests/photofile_test.c): no libc, no globals, no float.

   PHOTO_DIR (watch/photodir.h) "/photo0.bin" .. "/photo9.bin" (PF_SLOTS files, a ring of the last pictures sent; the companion picks the slot, see photost.bin),
   little endian, each rewritten whole when it gets a new picture:
     0  "PHJ1", sequence and flags, width, height, and reserved zero (as below)
    12  u32 JPEG byte length, bounded by PF_JPEG_MAX
    16  u32 CRC-32 of palette, lookup, and JPEG
    20  256 RGB565 palette entries, then 4096 RGB444 lookup bytes, then JPEG data.
   On the band the JPEG is decoded once to a retained indexed image used for zoom and pan.
   Three sizes, told apart by the dimensions alone (no flag, no new magic): a picture fitted to half the screen per side (PF_LOW_W x PF_LOW_H,
   "small": each file pixel shown 2x2 at 1x, for fast transfers), to the screen (PF_W x PF_H, one file pixel per screen pixel) or to twice that
   per side (PF_SRC_W x PF_SRC_H, "high resolution": shown 2:1 averaged at 1x, native at 2x). A fitted picture touches its box on one side, so
   width > PF_W or height > PF_H means the large box and width <= PF_LOW_W and height <= PF_LOW_H the small one (pf_scale, pf_mul).

   PHOTO_DIR "/photost.bin", 8 bytes: "PST1", u8 sequence (1..255), u8 code (PF_OK ...), u8 newest slot (0..PF_SLOTS-1: the file holding the
   newest picture), u8 count (0..PF_SLOTS: pictures kept). The picture before the newest is in the slot before it, wrapping (pf_slot_at).
   Written after the photo file in the same session, so an OK status with sequence s means the newest slot holds a complete picture with
   sequence s. Every status (also an error one) carries the current newest slot and count, so the band finds the kept pictures on open. */
#ifndef FIT3_PHOTOFILE_H
#define FIT3_PHOTOFILE_H
#include "photodir.h"

typedef unsigned char pf_u8; typedef unsigned short pf_u16; typedef unsigned int pf_u32;
#define PF_FN static __attribute__((unused))

#define PF_SLOTS 10u                    /* pictures kept on the band: PHOTO_DIR "/photo<slot>.bin" */
#define PF_PATH_LEN (sizeof(PHOTO_DIR "/photoN.bin"))   /* a slot path and its NUL */
#define PF_STATUS_PATH PHOTO_DIR "/photost.bin"
#define PF_REQUEST "PHOTO"              /* the reply text to the companion notice (android Notifications.PHOTO) */
#define PF_OPEN "PHOTO OPEN"            /* the app opened (and every PF_BEAT_MS while open): the companion holds a warm band session for the picture transfer (android PhotoWarm) */
#define PF_CLOSE "PHOTO CLOSE"          /* the app closed: the companion releases that session */
#define PF_BEAT_MS 60000u               /* the companion drops the warm session after 2.5 beats are missed */
#define PF_REQUEST_NEW "PHOTO NEW"      /* the same after the band fired the shutter: only a picture taken after the request may answer */
/* Either request may end in " 0", " 1" or " 2" (small, normal, large: the picture size the band wants, e.g. "PHOTO 0", "PHOTO NEW 2");
   without it the companion uses its own "Photo size" setting (android Notifications.photoSize). */
#define PF_W 256u                       /* the screen */
#define PF_H 402u
#define PF_LOW_W (PF_W / 2u)            /* the small picture's box */
#define PF_LOW_H (PF_H / 2u)
#define PF_SRC_W (2u * PF_W)            /* the largest picture: twice the screen per side */
#define PF_SRC_H (2u * PF_H)
#define PF_HEADER 528u                  /* internal indexed buffer: 16 + 256 * 2 */
#define PF_MAX_BYTES (PF_HEADER + PF_SRC_W * PF_SRC_H)   /* 412,176 */
#define PF_JPEG_HEADER 20u              /* PHJ1 header before palette, RGB444 lookup and JPEG */
#define PF_JPEG_PALETTE 512u
#define PF_JPEG_LUT 4096u
#define PF_JPEG_MAX 196608u
#define PF_JPEG_PREFIX (PF_JPEG_HEADER + PF_JPEG_PALETTE + PF_JPEG_LUT)
#define PF_JPEG_MAX_BYTES (PF_JPEG_PREFIX + PF_JPEG_MAX)
#define PF_STATUS_BYTES 8u
/* 5 and 6 are the band's own; 8 (PF_SAME) answers a request whose newest camera picture is already the newest kept one: nothing was sent, the band shows that slot; 7 answers PF_REQUEST_NEW when no picture newer than the request appeared in time */
enum { PF_OK = 0, PF_E_PERMISSION = 1, PF_E_NO_PHOTO = 2, PF_E_DECODE = 3, PF_E_BUSY = 4, PF_E_TIMEOUT = 5, PF_E_FILE = 6, PF_E_NOT_NEW = 7, PF_SAME = 8 };

typedef int pf_i32;
typedef struct { pf_u32 seq, flags, w, h; const pf_u8 *pal, *idx; } PfImage;

PF_FN void pf_path(char *out, pf_u32 slot) {
    const char *p = PHOTO_DIR "/photo"; pf_u32 i = 0;
    while (*p) out[i++] = *p++;
    out[i++] = (char)('0' + slot % 10u);
    p = ".bin"; while (*p) out[i++] = *p++;
    out[i] = 0;
}
/* the slot of the i-th newest picture (0: the newest), given the newest slot */
PF_FN pf_u32 pf_slot_at(pf_u32 newest, pf_u32 i) { return (newest + PF_SLOTS - i % PF_SLOTS) % PF_SLOTS; }

PF_FN pf_u32 pf_u16le(const pf_u8 *p) { return (pf_u32)p[0] | ((pf_u32)p[1] << 8); }
PF_FN pf_u32 pf_u32le(const pf_u8 *p) { return pf_u16le(p) | (pf_u16le(p + 2) << 16); }

/* zlib CRC-32, bitwise (no table: an f3x image has no writable data and this keeps .rodata small) */
PF_FN pf_u32 pf_crc32(const pf_u8 *p, pf_u32 n) {
    pf_u32 c = 0xffffffffu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8u; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
    return ~c;
}

/* 1 when the n bytes are a status record (the slot and count fields in range) */
PF_FN int pf_status_ok(const pf_u8 *b, pf_u32 n) {
    return n == PF_STATUS_BYTES && b[0] == 'P' && b[1] == 'S' && b[2] == 'T' && b[3] == '1' && b[4] && b[6] < PF_SLOTS && b[7] <= PF_SLOTS;
}
/* the newest slot and the count a valid status record carries */
PF_FN int pf_status_slots(const pf_u8 *b, pf_u32 n, pf_u32 *newest, pf_u32 *count) {
    if (!pf_status_ok(b, n)) return 0;
    *newest = b[6]; *count = b[7];
    return 1;
}
/* 1 and the code when the n bytes are a status record whose sequence differs from seq0; *seq gets the sequence */
PF_FN int pf_answer(const pf_u8 *b, pf_u32 n, pf_u32 seq0, pf_u32 *code, pf_u32 *seq) {
    if (!pf_status_ok(b, n)) return 0;
    *seq = b[4];
    if (b[4] == seq0) return 0;
    *code = b[5];
    return 1;
}

/* The file's whole size from its first 16 bytes (the band has no seek and allocates exactly this before reading on); 0 when the header is not a photo file's */
PF_FN pf_u32 pf_size(const pf_u8 *b, pf_u32 n) {
    pf_u32 w, h;
    if (n < 16u || b[0] != 'P' || b[1] != 'H' || b[2] != 'O' || b[3] != '1' || !b[4] || b[10] || b[11]) return 0;
    w = pf_u16le(b + 6); h = pf_u16le(b + 8);
    if (!w || !h || w > PF_SRC_W || h > PF_SRC_H) return 0;
    return PF_HEADER + w * h;
}
/* 1 when the n bytes are a whole, intact photo file; fills *im (pointers into b) */
PF_FN int pf_parse(const pf_u8 *b, pf_u32 n, PfImage *im) {
    pf_u32 w, h, size = pf_size(b, n);
    if (!size || n != size) return 0;
    w = pf_u16le(b + 6); h = pf_u16le(b + 8);
    if (pf_crc32(b + 16, n - 16u) != pf_u32le(b + 12)) return 0;
    im->seq = b[4]; im->flags = b[5]; im->w = w; im->h = h; im->pal = b + 16; im->idx = b + PF_HEADER;
    return 1;
}

/* Validated compressed envelope size. The first 20 bytes are read before allocating. */
PF_FN pf_u32 pf_jpeg_size(const pf_u8 *b, pf_u32 n) {
    pf_u32 w, h, len;
    if (n < PF_JPEG_HEADER || b[0] != 'P' || b[1] != 'H' || b[2] != 'J' || b[3] != '1' || !b[4] || b[10] || b[11]) return 0;
    w = pf_u16le(b + 6); h = pf_u16le(b + 8); len = pf_u32le(b + 12);
    if (!w || !h || w > PF_SRC_W || h > PF_SRC_H || !len || len > PF_JPEG_MAX) return 0;
    return PF_JPEG_PREFIX + len;
}
PF_FN int pf_jpeg_ok(const pf_u8 *b, pf_u32 n) {
    pf_u32 size = pf_jpeg_size(b, n);
    return size && n == size && pf_crc32(b + PF_JPEG_HEADER, n - PF_JPEG_HEADER) == pf_u32le(b + 16);
}

/* 2 for a picture in the large box (two file pixels per screen pixel at 1x), else 1 */
PF_FN pf_u32 pf_scale(const PfImage *im) { return im->w > PF_W || im->h > PF_H ? 2u : 1u; }
/* 2 for a picture in the small box (each file pixel is 2 x 2 screen pixels at 1x), else 1 */
PF_FN pf_u32 pf_mul(const PfImage *im) { return im->w <= PF_LOW_W && im->h <= PF_LOW_H ? 2u : 1u; }

/* The visible window. z: 1 (the picture fitted to the screen), 2 or 4 (screen pixels per fitted pixel). ox, oy: the screen's top left
   in the zoomed picture, in screen pixels; negative when the zoomed picture is narrower or lower than the screen (it is then centred). */
typedef struct { pf_u32 z, s, m, w, h, fw, fh; pf_i32 ox, oy; } PfView;   /* s: file pixels per screen pixel at 1x (1 or 2); m: screen pixels per file pixel at 1x (1 or 2) */
#define PF_ZOOM_MAX 4u
PF_FN pf_u32 pf_view_zw(const PfView *v) { return v->w * v->z * v->m / v->s; }
PF_FN pf_u32 pf_view_zh(const PfView *v) { return v->h * v->z * v->m / v->s; }
PF_FN pf_i32 pf_axis_clamp(pf_i32 o, pf_u32 zl, pf_u32 fl) {
    if (zl <= fl) return -(pf_i32)((fl - zl) / 2u);
    if (o < 0) return 0;
    return o > (pf_i32)(zl - fl) ? (pf_i32)(zl - fl) : o;
}
PF_FN void pf_view_clamp(PfView *v) { v->ox = pf_axis_clamp(v->ox, pf_view_zw(v), v->fw); v->oy = pf_axis_clamp(v->oy, pf_view_zh(v), v->fh); }
PF_FN void pf_view_fit(PfView *v, const PfImage *im, pf_u32 fw, pf_u32 fh) {
    v->z = 1; v->s = pf_scale(im); v->m = pf_mul(im); v->w = im->w; v->h = im->h; v->fw = fw; v->fh = fh; v->ox = v->oy = 0; pf_view_clamp(v);
}
/* zoom to nz (1, 2 or 4) keeping the screen centre on the same picture point */
PF_FN void pf_view_zoom(PfView *v, pf_u32 nz) {
    pf_i32 cx = v->ox + (pf_i32)(v->fw / 2u), cy = v->oy + (pf_i32)(v->fh / 2u);
    if (nz != 1u && nz != 2u && nz != 4u) return;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    v->ox = (pf_i32)((pf_u32)cx * nz / v->z) - (pf_i32)(v->fw / 2u); v->oy = (pf_i32)((pf_u32)cy * nz / v->z) - (pf_i32)(v->fh / 2u);
    v->z = nz; pf_view_clamp(v);
}
/* a drag by (dx, dy) screen pixels moves the picture with the finger */
PF_FN void pf_view_pan(PfView *v, pf_i32 dx, pf_i32 dy) { v->ox -= dx; v->oy -= dy; pf_view_clamp(v); }

PF_FN pf_u32 pf_px(const PfImage *im, pf_u32 x, pf_u32 y) { return pf_u16le(im->pal + 2u * im->idx[y * im->w + x]); }
/* the average of four RGB565 colours, per channel */
PF_FN pf_u32 pf_avg4(pf_u32 a, pf_u32 b, pf_u32 c, pf_u32 d) {
    pf_u32 r = ((a >> 11) + (b >> 11) + (c >> 11) + (d >> 11) + 2u) >> 2;
    pf_u32 g = (((a >> 5) & 63u) + ((b >> 5) & 63u) + ((c >> 5) & 63u) + ((d >> 5) & 63u) + 2u) >> 2;
    pf_u32 bl = ((a & 31u) + (b & 31u) + (c & 31u) + (d & 31u) + 2u) >> 2;
    return (r << 11) | (g << 5) | bl;
}
/* Draws the visible window into an RGB565 frame of v->fw x v->fh (black outside the picture): a 2x2 average when the view is coarser than
   the file (large picture at 1x), else each file pixel repeated z * m / s times. Writes every frame pixel; needs no buffer of its own. */
PF_FN void pf_draw_view(const PfImage *im, const PfView *v, pf_u16 *frame) {
    pf_u32 zw = pf_view_zw(v), zh = pf_view_zh(v), f = v->z * v->m, k = f >= v->s ? f / v->s : 0u, sh = k == 8u ? 3u : k == 4u ? 2u : k == 2u ? 1u : 0u, x, y;
    for (y = 0; y < v->fh; y++) {
        pf_u16 *d = frame + y * v->fw; pf_i32 zy = v->oy + (pf_i32)y;
        if (zy < 0 || zy >= (pf_i32)zh) { for (x = 0; x < v->fw; x++) d[x] = 0; continue; }
        for (x = 0; x < v->fw; x++) {
            pf_i32 zx = v->ox + (pf_i32)x;
            if (zx < 0 || zx >= (pf_i32)zw) { d[x] = 0; continue; }
            if (k) d[x] = (pf_u16)pf_px(im, (pf_u32)zx >> sh, (pf_u32)zy >> sh);
            else {                                                    /* 2:1: the average of the 2x2 file pixels (the last row or column repeated) */
                pf_u32 sx = 2u * (pf_u32)zx, sy = 2u * (pf_u32)zy, sx1 = sx + 1u < im->w ? sx + 1u : sx, sy1 = sy + 1u < im->h ? sy + 1u : sy;
                d[x] = (pf_u16)pf_avg4(pf_px(im, sx, sy), pf_px(im, sx1, sy), pf_px(im, sx, sy1), pf_px(im, sx1, sy1));
            }
        }
    }
}
/* Draws the picture fitted to the frame, centred (black around it). */
PF_FN void pf_draw(const PfImage *im, pf_u16 *frame, pf_u32 fw, pf_u32 fh) { PfView v; pf_view_fit(&v, im, fw, fh); pf_draw_view(im, &v, frame); }

/* What the band says about an answer code (title line). */
PF_FN const char *pf_title(pf_u32 code) {
    switch (code) {
    case PF_OK: return "";
    case PF_E_PERMISSION: return "Allow photos";
    case PF_E_NO_PHOTO: return "No camera photo";
    case PF_E_DECODE: return "Photo unreadable";
    case PF_E_BUSY: return "Phone busy";
    case PF_E_TIMEOUT: return "No reply from phone";
    case PF_E_FILE: return "Transfer damaged";
    case PF_E_NOT_NEW: return "No new photo";
    default: return "Request failed";
    }
}
PF_FN const char *pf_detail(pf_u32 code) {
    switch (code) {
    case PF_E_PERMISSION: return "in the companion app";
    case PF_E_NO_PHOTO: return "in DCIM/Camera";
    case PF_E_BUSY: return "Try again";
    case PF_E_TIMEOUT: return "Is the phone near?";
    case PF_E_NOT_NEW: return "Try Shoot again";
    default: return "Try again";
    }
}
#endif
