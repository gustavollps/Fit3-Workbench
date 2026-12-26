/* Reader (docs/reader-app.md): documents, text and pictures on the Galaxy Fit3, sent by the companion's Reader screen. SPDX-License-Identifier: Apache-2.0
 *
 * Derived from fit3-reader's band/reader.c, Copyright 2026 z4hida1i (https://github.com/z4hida1i/fit3-reader, Apache-2.0), itself built on fit3-toolkit (yksen, Apache-2.0),
 * Fit3-Workbench (gustavollps, Apache-2.0: the Photo colour-picture scheme and the Space-probe calls) and TJpgDec R0.03 (ChaN). Credits: NOTICE.
 * Modified for this project: the files live in READER_DIR (watch/readerdir.h) instead of /user/rd, and the document list is built from the folder (one fixed meta file
 * per slot, watch/readermeta.h) instead of being read from an index.bin the phone maintains.
 *
 * Files (little endian; the formats are in watch/readermeta.h). The phone writes the chunks and then the meta file of a slot; the band writes only state.bin and
 * empties chunks it no longer needs.
 *   READER_DIR/mNN.bin     meta file of slot NN: the Doc record (title, pages, chunk geometry), written last
 *   READER_DIR/state.bin   StateFile: last page, last opened, deleted (small, written only when leaving a document, deleting or cleaning)
 *   READER_DIR/sSSCCC.bin  chunk CCC of slot SS: "RDC1", gen, u16 first page, u16 page count n, n+1 offsets, then the pages
 *     page: u8 type, u8 0, u16 w, u16 h, u16 0, u32 length, u32 crc32(payload), payload
 *     type 1: 4-bit ink coverage (0 paper, 15 ink), two pixels per byte, high nibble left, rows padded to bytes, as one LZ4 block
 *     type 3: the same with 2 bits per pixel (0 paper, 3 ink; x 0 in the top bits): a whole page kept as it looks, at a size that stays sharp when zoomed
 *     type 2: 256 RGB565 colours, 4096-byte RGB444 lookup, baseline JPEG (the Photo app's scheme, Fit3-Workbench)
 * Only firmware calls already used by released apps are made. There is no seek and no unlink: a chunk is emptied by opening it for writing. */
#include "ui.h"
#include "readermeta.h"
#include <stddef.h>
static void *rd_memset(void *d, int c, size_t n) { u8 *p = (u8 *)d; while (n--) { *p++ = (u8)c; __asm__ volatile("" ::: "memory"); } return d; }
#include "third_party/tjpgd/tjpgd.h"
#define memset rd_memset
#include "third_party/tjpgd/tjpgd.c"
#undef memset

#define lv_obj_invalidate(o) F(0x2c2782a8, void, (lv_obj_t *))(o)
#define lv_indev_get_point(i, p) F(0x2c279310, void, (lv_indev_t *, void *))(i, p)
#define keep_screen_on() F(0x2c224f2c, void, (void))()
#define EV_PRESSING 2
#define EV_PRESS_LOST 3
#define EV_RELEASED 8
#define FL_GESTURE_BUBBLE (1u << 15)
/* the look of the Music app (watch/music_app.c): its cyan, card radius, icon format and slowly scrolling titles */
#include "reader_icons.h"
#define C_CYAN 0x05dfu
#define C_POP 0x2104u
#define C_POP_BTN 0x4a69u
#define lv_label_set_long_mode(o, m) F(0x2c28eb48, void, (lv_obj_t *, u32))(o, m)
#define style_prop(o, part, prop) F(0x2c27a5ec, u32, (lv_obj_t *, u32, u32))(o, part, prop)
#define set_style_prop(o, prop, val) F(0x2c27ab0a, void, (lv_obj_t *, u32, u32, u32))(o, prop, val, 0)
#define obj_disp(o) F(0x2c27af54, void *, (lv_obj_t *))(o)
#define disp_dpi(d) F(0x2c289440, u32, (void *))(d)

#define RD_STATE READER_DIR "/state.bin"
#define RD_PAGE_PIX 496000u        /* the largest unpacked page: 1184 x 1672 at 2 bits. The app's peak with it stays under HG_MAP_BUDGET_OPUS (watch/heapguard.h), what the Map may use beside Opus music */
#define RD_PACK_MAX 220000u        /* the largest packed page; it is unpacked while it is read, never held whole */
#define RD_BUF 4096u
#define RD_JHEAD 4608u             /* palette and lookup before a JPEG */
#define RD_JWORK 4096u
#define RD_AWAKE_MS 120000u        /* the screen is kept on this long after the last touch */
#define NONE 0xffffffffu

typedef struct { u32 gen, opened; u16 page; u8 flags, pad; } DocState;
typedef struct { u32 magic, crc, clock, light; DocState st[RD_DOCS]; } StateFile;
#define ST_DELETED 1u
#define ST_CLEANED 2u              /* told to the phone */
#define ST_SWEPT 4u                /* every possible file of the slot was looked at (since 1.1.2; before, only the recorded ones) */
#define MAGIC_STATE 0x31534452u    /* "RDS1" */
#define MAGIC_CHUNK 0x31434452u    /* "RDC1" */
typedef char check_state[sizeof(StateFile) == 256 ? 1 : -1];

enum { M_LIST = 0, M_SHEET, M_READ };
struct Reader;
typedef struct { struct Reader *r; u32 slot; } Row;
typedef struct Reader {
    IndexFile ix; RdMeta probe; StateFile st;
    lv_obj_t *home, *h_kind, *h_title, *h_sub, *h_bar, *h_fill, *h_lib, *h_count, *h_go, *h_go_t, *theme[2];
    lv_obj_t *lib, *box, *sheet, *sheet_t, *info, *sp[4], *use[2], *page, *image, *msg, *bar, *pill, *pos, *pos_fill, *btn[4];
    Icon art[IC_COUNT]; u32 best, in_lib, in_info;
    lv_timer_t *timer; Icon dsc; u16 *frame;
    u8 *pix; u16 *pal; u32 w, h, type;          /* the unpacked page; pal: colours of a type 2 page, at the start of its block */
    u32 slot, want, want_open, cur, loaded, mode, dirty, rebuild, zoom, step, controls;
    u32 t_poll, t_touch, t_tap, clean_slot, clean_chunk, t_hold, hold_clean, freed;
    i32 ox, oy, pt[2], down_x, down_y, last_x, last_y; u32 drift, lp, pressed, row_lp, jump, hold, held;
    char c_msg[TXT_MAX], c_pos[TXT_MAX];
    Row row[RD_DOCS];
} Reader;

/* ---- files ---- */
static int rd_exact(i32 fd, void *p, u32 n) {
    u32 got = 0; while (got < n) { i32 k = f_read(fd, (u8 *)p + got, n - got); if (k <= 0) return 0; got += (u32)k; }
    return 1;
}
static u32 rd_crc(const void *file, u32 size) { return crc32_update(0, (const u8 *)file + 8, size - 8u); }
static void state_save(Reader *r) {
    r->st.magic = MAGIC_STATE; r->st.crc = rd_crc(&r->st, sizeof r->st); blob_save(RD_STATE, &r->st, sizeof r->st); r->dirty = 0;
}
/* a slot's state belongs to one document (gen): a new one starts clean */
static void state_match(Reader *r) {
    u32 i; for (i = 0; i < RD_DOCS; i++) if (r->st.st[i].gen != r->ix.doc[i].gen) { fill8(&r->st.st[i], 0, sizeof(DocState)); r->st.st[i].gen = r->ix.doc[i].gen; }
}
static int doc_live(const Reader *r, u32 i) { return r->ix.doc[i].pages && !(r->st.st[i].flags & ST_DELETED); }
static u32 doc_rank(const Reader *r, u32 i) { u32 a = r->ix.doc[i].added, o = r->st.st[i].opened; return a > o ? a : o; }

/* ---- unpacking ---- */
/* a packed page, read in pieces: the crc covers what was taken, in_end the rest */
typedef struct { i32 fd; u32 left, crc, n, i; u8 b[RD_BUF], lut[RD_JHEAD - 512u]; } PageIn;
static int in_fill(PageIn *s) {
    u32 c = s->left < RD_BUF ? s->left : RD_BUF; if (!c || !rd_exact(s->fd, s->b, c)) return 0;
    s->crc = crc32_update(s->crc, s->b, c); s->left -= c; s->n = c; s->i = 0; return 1;
}
static u32 in_rest(const PageIn *s) { return s->left + s->n - s->i; }
static u32 in_byte(PageIn *s) { return s->i < s->n || in_fill(s) ? s->b[s->i++] : NONE; }     /* NONE: no more, or a read error */
static int in_take(PageIn *s, u8 *d, u32 n) {                         /* d 0: skip */
    while (n) {
        u32 c, k; if (s->i == s->n && !in_fill(s)) return 0;
        c = s->n - s->i; if (c > n) c = n;
        if (d) for (k = 0; k < c; k++) *d++ = s->b[s->i + k];
        s->i += c; n -= c;
    }
    return 1;
}
static int in_end(PageIn *s, u32 crc) { while (s->left) if (!in_fill(s)) return 0; return s->crc == crc; }
/* one LZ4 block into exactly cap bytes; every read and write is bounded */
static int unlz4(PageIn *s, u8 *d, u32 cap) {
    u32 o = 0;
    while (in_rest(s)) {
        u32 t = in_byte(s), l, m, off, b; if (t == NONE) return 0;
        l = t >> 4; m = t & 15u;
        if (l == 15u) do { b = in_byte(s); if (b == NONE) return 0; l += b; } while (b == 255u);
        if (l > in_rest(s) || l > cap - o || !in_take(s, d + o, l)) return 0;
        o += l; if (!in_rest(s)) break;
        off = in_byte(s); b = in_byte(s); if (off == NONE || b == NONE) return 0;
        off |= b << 8; if (!off || off > o) return 0;
        if (m == 15u) do { b = in_byte(s); if (b == NONE) return 0; m += b; } while (b == 255u);
        m += 4u; if (m > cap - o) return 0;
        while (m--) { d[o] = d[o - off]; o++; }
    }
    return o == cap;
}
typedef struct { PageIn *s; u32 w, h; u8 *idx; } JIn;
static size_t j_read(JDEC *jd, uint8_t *dst, size_t len) {
    JIn *in = (JIn *)jd->device; u32 n = (u32)len; if (n > in_rest(in->s)) n = in_rest(in->s);
    return in_take(in->s, dst, n) ? n : 0;
}
static int j_write(JDEC *jd, void *buf, JRECT *q) {
    JIn *in = (JIn *)jd->device; const u16 *p = (const u16 *)buf; u32 x, y;
    if (q->right >= in->w || q->bottom >= in->h || q->left > q->right || q->top > q->bottom) return 0;
    for (y = q->top; y <= q->bottom; y++) for (x = q->left; x <= q->right; x++) {   /* a 2 x 2 dither hides the steps of the coarse lookup; shown 2:1 it averages out */
        u32 c = *p++, t = ((x ^ y) & 1u) * 2u + (y & 1u), r5 = (c >> 11) + (t >> 1), g6 = ((c >> 5) & 63u) + t, b5 = (c & 31u) + (t >> 1);
        if (r5 > 31u) r5 = 31u;
        if (b5 > 31u) b5 = 31u;
        g6 = g6 ? g6 - 1u : 0; if (g6 > 63u) g6 = 63u;
        in->idx[y * in->w + x] = in->s->lut[((r5 >> 1) << 8) | ((g6 >> 2) << 4) | (b5 >> 1)];
    }
    return 1;
}
static void page_free(Reader *r) { if (r->pix) app_free(r->pix); r->pix = 0; r->pal = 0; r->loaded = 0; }
static int jpeg_page(Reader *r, PageIn *s, u32 w, u32 h) {
    JDEC jd; JIn in; int ok; void *work = app_malloc(RD_JWORK); if (!work) return 0;
    in.s = s; in.w = w; in.h = h; in.idx = r->pix + 512; r->pal = (u16 *)(void *)r->pix;
    fill8(r->pix, 0, 512u + w * h);
    ok = in_take(s, r->pix, 512) && in_take(s, s->lut, sizeof s->lut) && jd_prepare(&jd, j_read, work, RD_JWORK, &in) == JDR_OK && jd.width == w && jd.height == h && jd_decomp(&jd, j_write, 0) == JDR_OK;
    app_free(work); return ok;
}
/* reads page `p` of the open document; 0: shown, else what to say */
static const char *page_load(Reader *r, u32 p) {
    const Doc *d = &r->ix.doc[r->slot]; u32 hd[3], off[RD_PPC_MAX + 1], ph[4], n, k, at, left, w, h, len, size; char path[RD_PATH_LEN]; PageIn *s = 0; i32 fd; const char *bad = "Page damaged";
    page_free(r);
    rd_chunk_path(path, r->slot, p / d->ppc); fd = f_open(path, "r"); if (fd < 0) return "Send it again";
    if (!rd_exact(fd, hd, 12) || hd[0] != MAGIC_CHUNK || hd[1] != d->gen) { f_close(fd); return "Send it again"; }
    n = hd[2] >> 16; k = p % d->ppc;
    if (!n || n > RD_PPC_MAX || (hd[2] & 0xffffu) != p - k || k >= n || !rd_exact(fd, off, 4u * (n + 1u))) goto out;
    at = 12u + 4u * (n + 1u); if (off[0] != at || off[k] < at || off[k] > 4000000u) goto out;
    s = (PageIn *)app_malloc(sizeof *s); if (!s) { bad = "Not enough memory"; goto out; }
    for (left = off[k] - at; left;) { u32 c = left < RD_BUF ? left : RD_BUF; if (!rd_exact(fd, s->b, c)) goto out; left -= c; }   /* no seek: read past the pages before */
    if (!rd_exact(fd, ph, 16)) goto out;
    r->type = ph[0] & 0xffffu; w = ph[0] >> 16; h = ph[1] & 0xffffu; len = ph[2];
    if (!w || !h || w > 2000u || h > 2000u || !len || len > RD_PACK_MAX || !r->type || r->type > 3u) goto out;
    size = r->type == 1u ? ((w + 1u) / 2u) * h : r->type == 3u ? ((w + 3u) / 4u) * h : 512u + w * h;
    if (size > RD_PAGE_PIX || (r->type == 2u && len <= RD_JHEAD)) goto out;
    s->fd = fd; s->left = len; s->crc = s->n = s->i = 0;
    r->pix = (u8 *)app_malloc(size); if (!r->pix) { bad = "Not enough memory"; goto out; }
    if (!(r->type == 2u ? jpeg_page(r, s, w, h) : unlz4(s, r->pix, size)) || !in_end(s, ph[3])) goto out;
    r->w = w; r->h = h; r->loaded = 1; bad = 0;
out:
    f_close(fd); if (s) app_free(s);
    if (bad) page_free(r);
    return bad;
}

/* ---- drawing ---- */
/* step: source pixels per screen pixel, 16.16. The whole page fits at zoom 1; zoom z shows it z times as large. */
static u32 z_len(u32 n, u32 step) { return (n << 16) / step; }
static i32 clampo(i32 o, u32 len, u32 fl) { if (len <= fl) return -(i32)((fl - len) / 2u); if (o < 0) return 0; return o > (i32)(len - fl) ? (i32)(len - fl) : o; }
static void view_clamp(Reader *r) { r->ox = clampo(r->ox, z_len(r->w, r->step), SCREEN_W); r->oy = clampo(r->oy, z_len(r->h, r->step), SCREEN_H); }
static u32 fit_step(const Reader *r) { u32 a = (r->w << 16) / SCREEN_W, b = (r->h << 16) / SCREEN_H; if (b > a) a = b; return a < 1024u ? 1024u : a; }
/* the screen point (fx, fy) moves to the middle */
static void view_set(Reader *r, u32 z, i32 fx, i32 fy) {
    u32 a = fit_step(r), old = r->zoom; i32 cx = r->ox + fx, cy = r->oy + fy;
    r->step = a / z; r->zoom = z;
    if (old) { r->ox = cx * (i32)z / (i32)old - SCREEN_W / 2; r->oy = cy * (i32)z / (i32)old - SCREEN_H / 2; }
    view_clamp(r);
    if (z > 1u) lv_obj_clear_flag(r->image, FL_GESTURE_BUBBLE); else lv_obj_add_flag(r->image, FL_GESTURE_BUBBLE);   /* zoomed, a swipe moves the page; else it may be "back" */
}
static u32 ink(const Reader *r, u32 x, u32 y) {
    u32 b; if (r->type == 3u) return ((r->pix[y * ((r->w + 3u) / 4u) + x / 4u] >> (6u - 2u * (x & 3u))) & 3u) * 5u;
    b = r->pix[y * ((r->w + 1u) / 2u) + x / 2u]; return x & 1u ? b & 15u : b >> 4;
}
static u16 grey(const Reader *r, u32 v) { if (r->st.light) v = 255u - v; return (u16)(((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3)); }
/* fine: smooth the enlarged letters (not while a finger is moving the page) */
static void draw(Reader *r, int fine) {
    u32 zw, zh, n, hop, x, y, i, j, bar; u16 bg;
    if (!r->loaded) { fill8(r->frame, 0, SCREEN_W * SCREEN_H * 2u); lv_obj_invalidate(r->image); return; }
    zw = z_len(r->w, r->step); zh = z_len(r->h, r->step); n = (r->step + 0x6000u) >> 16; if (!n) n = 1;
    hop = n > 3u ? 2u : 1u;                                           /* shrunk a lot, every other pixel in a checkerboard is enough and still meets every thin line */
    bg = r->type != 2u ? grey(r, 0) : 0;
    for (y = 0; y < SCREEN_H; y++) {
        u16 *d = r->frame + y * SCREEN_W; i32 zy = r->oy + (i32)y; u32 py, sy, fy;
        if (zy < 0 || zy >= (i32)zh) { for (x = 0; x < SCREEN_W; x++) d[x] = bg; continue; }
        py = (u32)zy * r->step; sy = py >> 16; fy = (py >> 12) & 15u; if (sy >= r->h) sy = r->h - 1u;
        for (x = 0; x < SCREEN_W; x++) {
            i32 zx = r->ox + (i32)x; u32 px, sx, fx;
            if (zx < 0 || zx >= (i32)zw) { d[x] = bg; continue; }
            px = (u32)zx * r->step; sx = px >> 16; fx = (px >> 12) & 15u; if (sx >= r->w) sx = r->w - 1u;
            if (n == 1u) {
                if (r->type == 2u) { d[x] = r->pal[r->pix[512u + sy * r->w + sx]]; continue; }
                if (!fine || r->step == 0x10000u) { d[x] = grey(r, ink(r, sx, sy) * 17u); continue; }
                i = sx + 1u < r->w ? sx + 1u : sx; j = sy + 1u < r->h ? sy + 1u : sy;
                d[x] = grey(r, ((ink(r, sx, sy) * (16u - fx) + ink(r, i, sy) * fx) * (16u - fy) + (ink(r, sx, j) * (16u - fx) + ink(r, i, j) * fx) * fy) * 17u >> 8);
            } else {
                u32 c = 0, s = 0, g = 0, b = 0;
                for (j = sy; j < sy + n && j < r->h; j++) for (i = sx + (hop == 2u ? (j - sy) & 1u : 0); i < sx + n && i < r->w; i += hop, c++) {
                    if (r->type != 2u) s += ink(r, i, j);
                    else { u32 q = r->pal[r->pix[512u + j * r->w + i]]; s += q >> 11; g += (q >> 5) & 63u; b += q & 31u; }
                }
                if (!c) { d[x] = bg; continue; }
                d[x] = r->type != 2u ? grey(r, s * 17u / c) : (u16)(((s / c) << 11) | ((g / c) << 5) | (b / c));
            }
        }
    }
    if (r->zoom == 1u && r->ix.doc[r->slot].pages > 1u) {             /* how far through the document, along the bottom edge */
        bar = SCREEN_W * (r->cur + 1u) / r->ix.doc[r->slot].pages;
        for (y = SCREEN_H - 2u; y < SCREEN_H; y++) for (x = 0; x < bar; x++) r->frame[y * SCREEN_W + x] = C_CYAN;
    }
    lv_obj_invalidate(r->image);
}

/* ---- widgets in the Music app's style ---- */
static u32 part(u32 w, u32 n, u32 of) { u32 v = of ? w * n / of : 0; return v < 6u ? 6u : v > w ? w : v; }
static lv_obj_t *still(lv_obj_t *o) { lv_obj_clear_flag(o, FL_CLICKABLE); return o; }
static lv_obj_t *mk_label(lv_obj_t *p, i32 x, i32 y, i32 w, const void *font, u16 c, u32 align, const char *t) { return still(mk_text(p, x, y, w, font, c, align, t)); }
static lv_obj_t *mk_icon(Reader *r, lv_obj_t *p, i32 x, i32 y, u32 id) { lv_obj_t *o = lv_img_create(p); lv_img_set_src(o, &r->art[id]); lv_obj_set_pos(o, x, y); return still(o); }
/* a title that does not fit scrolls back and forth at half the stock speed; one that fits stays still */
static void slow_scroll(lv_obj_t *l) {
    u32 v = style_prop(l, 0, 101); if (!v) v = disp_dpi(obj_disp(l)) / 4u;
    v /= 2u; set_style_prop(l, 101, v ? v : 1u); lv_label_set_long_mode(l, 2u);
}
static lv_obj_t *mk_button(Reader *r, lv_obj_t *p, i32 x, i32 y, i32 w, i32 h, u16 c, void (*cb)(lv_event_t *)) { lv_obj_t *b = mk_box(p, x, y, w, h, 22, c); lv_obj_add_event_cb(b, cb, 0, r); return b; }
static u32 kind_icon(const Doc *d) { return d->kind == 2u ? IC_PDF : d->kind == 3u ? IC_PICTURE : IC_TEXT; }    /* ReaderPages.kt TEXT 1, PDF 2, IMAGE 3 */
/* "12 / 40" once the document was opened, "40 pages" before */
static void put_pages(const Reader *r, u32 i, char *t) {
    char *o = t; u32 n = r->ix.doc[i].pages;
    if (r->st.st[i].opened && n > 1u) { o = putn(o, r->st.st[i].page + 1u, 1); o = put(o, " / "); putn(o, n, 1); }
    else { o = putn(o, n, 1); put(o, n == 1u ? " page" : " pages"); }
}

/* ---- the reading screen ---- */
static void show_flag(lv_obj_t *o, int on) { if (on) lv_obj_clear_flag(o, FL_HIDDEN); else lv_obj_add_flag(o, FL_HIDDEN); }
static void controls(Reader *r, u32 on) { r->controls = on; show_flag(r->bar, on != 0); show_flag(r->pill, on != 0); }
static void pos_text(Reader *r, u32 p) { char t[TXT_MAX], *o = putn(t, p + 1u, 1); o = put(o, " / "); putn(o, r->ix.doc[r->slot].pages, 1); set_txt(r->pos, r->c_pos, t); lv_obj_set_size(r->pos_fill, (i32)part(208, p + 1u, r->ix.doc[r->slot].pages), 6); }
static void page_show(Reader *r, u32 p) {
    const char *bad;
    bad = page_load(r, p); r->cur = p; r->zoom = 0; r->ox = r->oy = 0;
    if (!bad) view_set(r, 1, 0, 0);
    else lv_obj_add_flag(r->image, FL_GESTURE_BUBBLE);
    draw(r, 1);
    show_flag(r->msg, bad != 0); if (bad) set_txt(r->msg, r->c_msg, bad);
    pos_text(r, p);
    if (r->st.st[r->slot].page != p) { r->st.st[r->slot].page = (u16)p; r->dirty = 1; }
}
static void turn(Reader *r, int dir) {
    u32 n = r->ix.doc[r->slot].pages;
    if (dir > 0 && r->cur + 1u < n) r->want = r->cur + 1u;
    else if (dir < 0 && r->cur) r->want = r->cur - 1u;
    else motor_once(1, 1);                                            /* the first or last page */
}
/* 1, 2, 4, 6, 8; past 4 only while a page pixel covers at most 4 x 4 of the screen */
static void zoom_to(Reader *r, u32 z, i32 fx, i32 fy) {
    if (!r->loaded || z < 1u || z == r->zoom || (z > 4u && (z > 8u || fit_step(r) / z < 0x4000u))) return;
    view_set(r, z, fx, fy); draw(r, 1);
}
static void zoom_by(Reader *r, int dir) {
    u32 z = r->zoom; z = dir > 0 ? (z < 4u ? z * 2u : z + 2u) : z > 4u ? z - 2u : z / 2u;
    zoom_to(r, z, SCREEN_W / 2, SCREEN_H / 2);
}
static void on_image(lv_event_t *e) {
    Reader *r = (Reader *)lv_event_get_user_data(e); u32 c = lv_event_get_code(e), now; i32 dx, dy, ax, ay;
    if (r->mode != M_READ) return;
    if (c == EV_PRESS_LOST) { r->pressed = 0; return; }
    if (c == EV_LONG_PRESSED) {                                       /* dark or light page */
        if (r->pressed && !r->drift && r->loaded && r->type != 2u) { r->lp = 1; r->st.light = !r->st.light; r->dirty = 1; motor_once(1, 1); draw(r, 1); }
        return;
    }
    if (c != EV_PRESSED && c != EV_PRESSING && c != EV_RELEASED) return;
    now = lv_tick_get(); r->t_touch = now;
    if (c != EV_RELEASED) lv_indev_get_point(lv_indev_get_act(), r->pt);
    if (c == EV_PRESSED) { r->down_x = r->last_x = r->pt[0]; r->down_y = r->last_y = r->pt[1]; r->drift = 0; r->lp = 0; r->pressed = 1; return; }
    if (!r->pressed) return;
    dx = r->pt[0] - r->down_x; dy = r->pt[1] - r->down_y; ax = dx < 0 ? -dx : dx; ay = dy < 0 ? -dy : dy;
    if (ax + ay > 14) r->drift = 1;
    if (c == EV_PRESSING) {
        if (r->drift && r->loaded && r->zoom > 1u && (r->pt[0] != r->last_x || r->pt[1] != r->last_y)) { r->ox -= r->pt[0] - r->last_x; r->oy -= r->pt[1] - r->last_y; view_clamp(r); draw(r, 0); }
        r->last_x = r->pt[0]; r->last_y = r->pt[1]; return;
    }
    r->pressed = 0;
    if (r->lp) { r->lp = 0; return; }
    if (r->drift) {
        r->t_tap = 0;
        if (r->zoom > 1u) draw(r, 1);
        else if (ay > 40 && ay > ax) turn(r, dy < 0 ? 1 : -1);        /* swipe up: next page */
        else if (dx < -40) turn(r, 1);                                /* swipe left: next page; swipe right is the band's back */
        return;
    }
    if (r->zoom <= 1u && r->down_x < SCREEN_W / 4) { turn(r, -1); return; }
    if (r->zoom <= 1u && r->down_x >= SCREEN_W * 3 / 4) { turn(r, 1); return; }
    controls(r, !r->controls);                                        /* the second tap of a double tap undoes the first one's toggle */
    if (r->t_tap && now - r->t_tap < 400u) { r->t_tap = 0; zoom_to(r, r->zoom > 1u ? 1u : fit_step(r) > 0x28000u ? 4u : 2u, r->pt[0], r->pt[1]); } else r->t_tap = now | 1u;
}
/* a finger sliding along the page number runs through the whole document; the page is loaded when it lifts */
static void on_pill(lv_event_t *e) {
    Reader *r = (Reader *)lv_event_get_user_data(e); u32 c = lv_event_get_code(e), n, p; i32 x;
    if (r->mode != M_READ) return;
    n = r->ix.doc[r->slot].pages;
    if (c == EV_PRESS_LOST) { if (r->jump != NONE) pos_text(r, r->cur); r->jump = NONE; return; }
    if (c == EV_RELEASED) { if (r->jump != NONE && r->jump != r->cur) r->want = r->jump; r->jump = NONE; return; }
    if (c != EV_PRESSED && c != EV_PRESSING) return;
    r->t_touch = lv_tick_get(); lv_indev_get_point(lv_indev_get_act(), r->pt); x = r->pt[0];
    if (c == EV_PRESSED) { r->down_x = x; r->jump = NONE; return; }
    if (r->jump == NONE && x - r->down_x < 10 && r->down_x - x < 10) return;                /* a tap is not a jump */
    x -= 24; if (x < 0) x = 0;
    if (x > SCREEN_W - 48) x = SCREEN_W - 48;
    p = (u32)x * (n - 1u) / (SCREEN_W - 48u); if (p != r->jump) { r->jump = p; pos_text(r, p); }
}
static void on_btn(lv_event_t *e) {
    Reader *r = (Reader *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e);
    if (r->mode != M_READ) return;
    switch (lv_event_get_code(e)) {                                   /* holding < or > runs through the pages (hold_tick); the page is loaded when the finger lifts */
        case EV_PRESSED: r->hold = r->held = 0; return;
        case EV_LONG_PRESSED: if (t == r->btn[0] || t == r->btn[3]) { r->hold = t == r->btn[0] ? 1u : 2u; r->held = 1; r->jump = r->cur; } return;
        case EV_RELEASED: if (r->hold && r->jump != NONE && r->jump != r->cur) r->want = r->jump;
            if (r->hold) r->jump = NONE;
            r->hold = 0; return;
        case EV_PRESS_LOST: if (r->hold) { r->hold = 0; r->jump = NONE; pos_text(r, r->cur); } return;
        case EV_CLICKED: if (r->held) return;
            break;
        default: return;
    }
    r->t_touch = lv_tick_get(); if (r->t_tap && r->t_touch - r->t_tap < 400u) return;     /* the second tap of a double tap can land on a button that just appeared */
    if (t == r->btn[0]) turn(r, -1); else if (t == r->btn[1]) zoom_by(r, -1); else if (t == r->btn[2]) zoom_by(r, 1); else turn(r, 1);
}
static void hold_tick(Reader *r) {                                    /* slow for the first pages, then through any document in about seven seconds */
    u32 n = r->ix.doc[r->slot].pages, s = ++r->held < 12u ? (r->held & 1u) : n / 100u + 1u;
    if (r->hold == 1u) r->jump = r->jump > s ? r->jump - s : 0; else r->jump = r->jump + s < n ? r->jump + s : n - 1u;
    r->t_touch = lv_tick_get(); pos_text(r, r->jump);
}
/* the screen under the popups: home or the library; hidden while a page is shown, so its scrolling titles draw nothing */
static void view_show(Reader *r) { int on = r->mode != M_READ; show_flag(r->home, on && !r->in_lib); show_flag(r->lib, on && r->in_lib); }
static void read_close(Reader *r) {
    r->mode = M_LIST; r->want = r->jump = NONE; r->pressed = r->hold = 0; lv_obj_add_flag(r->page, FL_HIDDEN); view_show(r); page_free(r);
    if (r->dirty) state_save(r);
    r->rebuild = 1; r->t_poll = lv_tick_get() - 3000u;                /* the phone may have changed the folder meanwhile: scan it before cleaning goes on */
}
static void read_open(Reader *r, u32 slot) {
    DocState *s = &r->st.st[slot];
    if (!doc_live(r, slot)) return;
    if (!r->frame) {
        r->frame = (u16 *)app_malloc(SCREEN_W * SCREEN_H * 2u); if (!r->frame) { motor_once(1, 1); return; }
        fill8(r->frame, 0, SCREEN_W * SCREEN_H * 2u);
        r->dsc.hdr = 4u | (SCREEN_W << 10) | ((u32)SCREEN_H << 21); r->dsc.data_size = SCREEN_W * SCREEN_H * 2u; r->dsc.data = r->frame; r->dsc.pad = 0; lv_img_set_src(r->image, &r->dsc);
    }
    r->slot = slot; r->mode = M_READ; r->t_touch = lv_tick_get(); r->t_tap = 0; r->pressed = 0; r->want = r->jump = NONE;
    s->opened = ++r->st.clock; r->dirty = 1; controls(r, 0); view_show(r); lv_obj_clear_flag(r->page, FL_HIDDEN);
    page_show(r, s->page < r->ix.doc[slot].pages ? s->page : 0);
}

/* ---- home and library ---- */
static void sheet_open(Reader *r, u32 slot) { r->slot = slot; r->mode = M_SHEET; lv_label_set_text(r->sheet_t, r->ix.doc[slot].title); lv_obj_clear_flag(r->sheet, FL_HIDDEN); motor_once(1, 1); }
static void on_row(lv_event_t *e) {
    Row *w = (Row *)lv_event_get_user_data(e); Reader *r = w->r; u32 c = lv_event_get_code(e);
    if (r->mode != M_LIST) return;
    if (c == EV_PRESSED) r->row_lp = 0;
    else if (c == EV_LONG_PRESSED) { r->row_lp = 1; sheet_open(r, w->slot); }
    else if (c == EV_CLICKED && !r->row_lp) r->want_open = w->slot;                       /* opened by the timer, outside the row's own event */
}
static void on_more(lv_event_t *e) { Row *w = (Row *)lv_event_get_user_data(e); if (lv_event_get_code(e) == EV_CLICKED && w->r->mode == M_LIST) sheet_open(w->r, w->slot); }
static void sheet_close(Reader *r) { r->mode = M_LIST; lv_obj_add_flag(r->sheet, FL_HIDDEN); }
static void on_keep(lv_event_t *e) { Reader *r = (Reader *)lv_event_get_user_data(e); if (lv_event_get_code(e) == EV_CLICKED && r->mode == M_SHEET) sheet_close(r); }
static void on_delete(lv_event_t *e) {
    Reader *r = (Reader *)lv_event_get_user_data(e); if (lv_event_get_code(e) != EV_CLICKED || r->mode != M_SHEET) return;
    r->st.st[r->slot].flags = ST_DELETED; state_save(r); r->clean_slot = 0; r->clean_chunk = 0; r->rebuild = 1; sheet_close(r);
}
static void space_show(Reader *r);
static int home_tap(lv_event_t *e, Reader **r) { *r = (Reader *)lv_event_get_user_data(e); return lv_event_get_code(e) == EV_CLICKED && (*r)->mode == M_LIST; }
static void on_go(lv_event_t *e) { Reader *r; if (home_tap(e, &r) && r->best < RD_DOCS) r->want_open = r->best; }
static void on_library(lv_event_t *e) { Reader *r; if (home_tap(e, &r)) { r->in_lib = 1; view_show(r); } }
static void on_lib_back(lv_event_t *e) { Reader *r; if (home_tap(e, &r)) { r->in_lib = 0; view_show(r); } }
static void on_info(lv_event_t *e) { Reader *r; if (home_tap(e, &r)) { r->in_info = 1; space_show(r); lv_obj_clear_flag(r->info, FL_HIDDEN); } }
static void info_close(Reader *r) { r->in_info = 0; lv_obj_add_flag(r->info, FL_HIDDEN); }
static void on_info_close(lv_event_t *e) { Reader *r; if (home_tap(e, &r)) info_close(r); }
static void theme_show(Reader *r) { show_flag(r->theme[0], !r->st.light); show_flag(r->theme[1], r->st.light != 0); }
static void on_theme(lv_event_t *e) { Reader *r; if (home_tap(e, &r)) { r->st.light = !r->st.light; r->dirty = 1; motor_once(1, 1); theme_show(r); } }
/* the document read or received last, as Music shows the current track */
static void home_show(Reader *r, u32 count) {
    char t[40]; u32 i = r->best; const Doc *d = &r->ix.doc[i < RD_DOCS ? i : 0]; int on = i < RD_DOCS, begun = on && r->st.st[i].opened && r->st.st[i].page;
    lv_img_set_src(r->h_kind, &r->art[on ? kind_icon(d) : (u32)IC_LIBRARY]);
    lv_label_set_text(r->h_title, on ? d->title : "No documents");
    if (on) put_pages(r, i, t);
    lv_label_set_text(r->h_sub, on ? t : "Send one from the phone");
    show_flag(r->h_bar, begun); if (begun) lv_obj_set_size(r->h_fill, (i32)part(160, r->st.st[i].page + 1u, d->pages), 6);
    show_flag(r->h_lib, on); show_flag(r->h_go, on); lv_label_set_text(r->h_go_t, begun ? "Continue" : "Read");
    putn(t, count, 1); lv_label_set_text(r->h_count, t); theme_show(r);
}
static void list_build(Reader *r) {
    u32 i, k, best, y = 0, done = 0; lv_obj_t *c, *b; char t[40];
    lv_obj_clean(r->box); lv_obj_scroll_to_y(r->box, 0, 0); r->rebuild = 0; r->best = RD_DOCS;
    for (k = 0; k < RD_DOCS; k++) {
        best = RD_DOCS; for (i = 0; i < RD_DOCS; i++) if (!(done & (1u << i)) && doc_live(r, i) && (best == RD_DOCS || doc_rank(r, i) > doc_rank(r, best))) best = i;
        if (best == RD_DOCS) break;
        if (!k) r->best = best;
        done |= 1u << best; r->row[k].r = r; r->row[k].slot = best;
        c = mk_box(r->box, 0, (i32)y, 256, 72, 18, C_CARD); lv_obj_add_event_cb(c, on_row, 0, &r->row[k]);
        mk_icon(r, c, 12, 20, kind_icon(&r->ix.doc[best]));
        slow_scroll(mk_label(c, 54, 8, 152, FT_SMALL, C_WHITE, ALIGN_LEFT, r->ix.doc[best].title));
        put_pages(r, best, t); mk_label(c, 54, 38, 152, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, t);
        b = mk_box(c, 208, 0, 48, 72, 0, C_CARD); set_bg_opa(b, 0); lv_obj_add_event_cb(b, on_more, 0, &r->row[k]); mk_icon(r, b, 8, 20, IC_MORE);
        y += 78u;
    }
    if (!k) mk_label(r->box, 16, 120, 224, FT_SMALL, C_MUTED, ALIGN_CENTER, "No documents");
    else still(mk_box(r->box, 0, (i32)y, 10, 20, 0, C_BLACK));                            /* room below the last row */
    home_show(r, k); if (r->in_info) space_show(r);
}

/* ---- storage: what Reader's documents take, and everything else on /user. Read-only calls that Fit3-Workbench's Space probe makes, behind its check that this is the firmware they belong to ---- */
#ifndef FW_WORD
#define FW_WORD(a) (*(volatile u32 *)(a))
#endif
#define fs_free(p) F(0x2c29b792, long long, (const char *))(p)
#define fs_total(p) F(0x2c29b858, long long, (const char *))(p)
static int fs_known(void) {
    return FW_WORD(0x2c29b790u) == 0x4601bfa3u && FW_WORD(0x2c29b794u) == 0xf7ff2000u && FW_WORD(0x2c29b858u) == 0x20004601u && FW_WORD(0x2c29b85cu) == 0xbf9ef7ffu
        && (FW_WORD(0x2c2a32d8u) >> 16) == 0xb570u && (FW_WORD(0x2c2a32dcu) & 0xffffu) == 0x4604u;
}
static int space(u32 *avail, u32 *total) {
    long long f, t; if (!fs_known()) return 0;
    f = fs_free("/user"); t = fs_total("/user"); if (f < 0 || t < 1000 || f > t || t > 0xffffffffll) return 0;
    *avail = (u32)f; *total = (u32)t; return 1;
}
static char *put_mb(char *o, u32 n) { n = (n + 50000u) / 100000u; o = putn(o, n / 10u, 1); o = put(o, "."); o = putn(o, n % 10u, 1); return put(o, " MB"); }
/* the storage popup: one bar (documents, then everything else) and its three numbers */
static void space_show(Reader *r) {
    char t[40], *o; u32 i, f = 0, all = 0, docs = 0, a, b; int ok; if (!r->in_info) return;
    for (i = 0; i < RD_DOCS; i++) if (doc_live(r, i)) docs += r->ix.doc[i].bytes;
    put_mb(t, docs); lv_label_set_text(r->sp[0], t);
    ok = space(&f, &all); if (!ok) all = f = 0;
    a = ok ? docs / (all / 208u) : 0; b = ok ? (all - f) / (all / 208u) : 0; if (a > 208u) a = 208u;
    if (b > 208u) b = 208u;
    if (b < a) b = a;
    lv_obj_set_size(r->use[0], (i32)b, 12); lv_obj_set_size(r->use[1], (i32)a, 12); show_flag(r->use[0], b != 0); show_flag(r->use[1], a != 0);
    if (ok) put_mb(t, all - f > docs ? all - f - docs : 0); else put(t, "-");
    lv_label_set_text(r->sp[1], t);
    if (ok) put_mb(t, f); else put(t, "-");
    lv_label_set_text(r->sp[2], t);
    t[0] = 0; if (r->ix.magic && r->clean_slot < RD_DOCS) { o = put(t, "Cleaning up "); o = putn(o, r->clean_slot * 5u, 1); put(o, "%"); }
    else if (r->freed) { o = put(t, "Freed "); put_mb(o, r->freed); }
    lv_label_set_text(r->sp[3], t);
}

/* ---- cleaning: empties the chunk files a document that is gone left behind. Every possible file of a slot is tried once, whatever the index says was used:
 * a transfer that broke may have been forgotten since, and the files outlive removing the app. ---- */
static int meta_same(Reader *r, u32 s);
static void clean_tick(Reader *r) {
    u32 s, n = 0, t0 = lv_tick_get(), was = r->clean_slot; const Doc *d; DocState *t; char path[RD_PATH_LEN]; i32 fd, k; int a; u32 f0, f1, all;
    if (was >= RD_DOCS) return;
    while (r->clean_slot < RD_DOCS) {
        s = r->clean_slot; d = &r->ix.doc[s]; t = &r->st.st[s];
        if ((t->flags & ST_SWEPT) || (d->flags & DOC_BUSY)) { r->clean_slot++; r->clean_chunk = 0; continue; }
        if (!(t->flags & ST_DELETED) && d->pages && r->clean_chunk < d->chunks) r->clean_chunk = d->chunks;
        if (r->clean_chunk >= RD_CHUNKS) { t->flags |= ST_CLEANED | ST_SWEPT; r->dirty = 1; r->clean_slot++; r->clean_chunk = 0; continue; }
        if (n >= 16u || lv_tick_get() - t0 > 15u) break;              /* the rest at the next tick */
        rd_chunk_path(path, s, r->clean_chunk); fd = f_open(path, "r"); n++;
        if (fd >= 0) {
            u8 b; k = f_read(fd, &b, 1); f_close(fd); n += 3u;
            if (k == 1) {                                             /* the phone marks the slot busy in its meta file before it writes chunks: look at that file again right before emptying one */
                if (!meta_same(r, s)) { r->t_hold = t0; r->hold_clean = 1; break; }
                a = space(&f0, &all); fd = f_open(path, "w"); if (fd >= 0) f_close(fd);
                if (a && space(&f1, &all) && f1 > f0) r->freed += f1 - f0;
                r->clean_chunk++; break;
            }
        }
        r->clean_chunk++;
    }
    if (r->clean_slot >= RD_DOCS && r->dirty) state_save(r);          /* once, after the last slot */
    if (r->clean_slot != was) space_show(r);
}
/* ---- the document list: built from the folder's meta files (watch/readermeta.h), no index file ---- */
static int meta_load(void *ctx, unsigned int slot, RdMeta *m) {
    char path[RD_PATH_LEN]; i32 fd; int ok; (void)ctx;
    rd_meta_path(path, slot); fd = f_open(path, "r"); if (fd < 0) return RD_LOAD_NONE;
    ok = rd_exact(fd, m, RD_META_BYTES); f_close(fd); return ok ? RD_LOAD_OK : RD_LOAD_SHORT;
}
/* is the slot's meta file still what the list holds? A file mid-write or invalid is "no": the slot may be about to change */
static int meta_same(Reader *r, u32 s) {
    int k = meta_load(0, s, &r->probe);
    if (k == RD_LOAD_NONE) return rd_doc_empty(&r->ix.doc[s]);
    return k == RD_LOAD_OK && rd_meta_ok(&r->probe) && rd_doc_same(&r->probe.doc, &r->ix.doc[s]);
}
static void index_poll(Reader *r) {
    if (!rd_scan(&r->ix, meta_load, 0)) return;
    state_match(r); if (r->ix.clock > r->st.clock) r->st.clock = r->ix.clock;
    r->clean_slot = r->clean_chunk = 0; r->rebuild = 1;
}
static void on_tick(lv_timer_t *tm) {
    Reader *r = (Reader *)timer_user_data(tm); u32 now = lv_tick_get();
    if (r->mode == M_READ) {
        if (r->hold) hold_tick(r);
        if (r->want != NONE) { u32 p = r->want; r->want = NONE; page_show(r, p); }
        if (now - r->t_touch < RD_AWAKE_MS && now - r->t_poll >= 1000u) { r->t_poll = now; keep_screen_on(); }
        return;
    }
    if (r->mode != M_LIST) return;
    if (r->want_open != NONE) { u32 s = r->want_open; r->want_open = NONE; read_open(r, s); return; }
    if (now - r->t_poll >= 3000u) { r->t_poll = now; index_poll(r); }                     /* something new from the phone? */
    if (r->rebuild) { list_build(r); return; }
    if (r->hold_clean) { if (now - r->t_hold < 3500u) return; r->hold_clean = 0; }        /* a meta file is changing: index_poll comes first */
    if (r->ix.magic) clean_tick(r);
}

/* ---- the app ---- */
static void home_make(Reader *r, lv_obj_t *root) {
    lv_obj_t *b, *h = r->home = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    b = mk_button(r, h, 8, 12, 116, 56, C_CARD, on_theme); r->theme[0] = mk_icon(r, b, 42, 12, IC_DARK); r->theme[1] = mk_icon(r, b, 42, 12, IC_LIGHT);
    b = mk_button(r, h, 132, 12, 116, 56, C_CARD, on_info); mk_icon(r, b, 42, 12, IC_STORAGE);
    b = mk_box(h, 0, 76, SCREEN_W, 152, 0, C_BLACK); lv_obj_add_event_cb(b, on_go, 0, r);
    r->h_kind = mk_icon(r, b, 112, 8, IC_TEXT);
    r->h_title = mk_label(b, 8, 48, 240, FT_BTN, C_WHITE, ALIGN_CENTER, ""); slow_scroll(r->h_title);
    r->h_sub = mk_label(b, 8, 90, 240, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, "");
    r->h_bar = still(mk_box(b, 48, 126, 160, 6, 3, C_LINE)); r->h_fill = still(mk_box(r->h_bar, 0, 0, 6, 6, 3, C_CYAN));
    b = r->h_lib = mk_box(h, 0, 234, 256, 70, 18, C_CARD); lv_obj_add_event_cb(b, on_library, 0, r);
    mk_icon(r, b, 20, 19, IC_LIBRARY); mk_label(b, 63, 23, 110, FT_SMALL, C_WHITE, ALIGN_LEFT, "Library");
    r->h_count = mk_label(b, 170, 23, 48, FT_SMALL, C_MUTED, 3 /* right */, ""); mk_label(b, 225, 23, 22, FT_SMALL, C_MUTED, ALIGN_CENTER, ">");
    b = r->h_go = mk_button(r, h, 0, 316, 256, 72, C_CYAN, on_go); mk_icon(r, b, 40, 20, IC_BOOK);
    r->h_go_t = mk_label(b, 84, 20, 140, FT_BTN, C_WHITE, ALIGN_LEFT, "");
}
static void lib_make(Reader *r, lv_obj_t *root) {
    lv_obj_t *b, *h = r->lib = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    b = mk_box(h, 0, 0, SCREEN_W, 48, 0, C_BLACK); lv_obj_add_event_cb(b, on_lib_back, 0, r);
    mk_label(b, 4, 8, 40, FT_BTN, C_WHITE, ALIGN_CENTER, "<"); mk_label(b, 54, 10, 194, FT_SMALL, C_WHITE, ALIGN_LEFT, "Library");
    r->box = mk_box(h, 0, 48, SCREEN_W, SCREEN_H - 48, 0, C_BLACK); lv_obj_add_flag(r->box, FL_SCROLLABLE); lv_obj_set_scrollbar_mode(r->box, 0);
}
/* a popup as in Music: the screen dims behind a dark rounded card; a tap beside the card closes it */
static lv_obj_t *pop_make(Reader *r, lv_obj_t *root, lv_obj_t **pop, i32 y, i32 h, void (*close)(lv_event_t *)) {
    *pop = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK); set_bg_opa(*pop, 170); lv_obj_add_event_cb(*pop, close, 0, r); lv_obj_add_flag(*pop, FL_HIDDEN);
    return mk_box(*pop, 4, y, 248, h, 22, C_POP);
}
static void pops_make(Reader *r, lv_obj_t *root) {
    static const char *const name[3] = { "Documents", "Other", "Free" }; static const u16 tint[3] = { C_CYAN, C_MUTED, C_LINE };
    lv_obj_t *b, *c = pop_make(r, root, &r->sheet, 116, 158, on_keep); u32 i;
    r->sheet_t = mk_label(c, 14, 24, 220, FT_SMALL, C_WHITE, ALIGN_CENTER, ""); slow_scroll(r->sheet_t);
    b = mk_button(r, c, 10, 82, 110, 60, C_POP_BTN, on_keep); mk_label(b, 0, 17, 110, FT_SMALL, C_WHITE, ALIGN_CENTER, "Cancel");
    b = mk_button(r, c, 128, 82, 110, 60, C_WARN, on_delete); mk_label(b, 0, 17, 110, FT_SMALL, C_WHITE, ALIGN_CENTER, "Delete");
    c = pop_make(r, root, &r->info, 76, 246, on_info_close);
    mk_label(c, 20, 16, 208, FT_SMALL, C_WHITE, ALIGN_LEFT, "Storage");
    b = still(mk_box(c, 20, 58, 208, 12, 6, C_LINE)); r->use[0] = still(mk_box(b, 0, 0, 1, 12, 6, C_MUTED)); r->use[1] = still(mk_box(b, 0, 0, 1, 12, 6, C_CYAN));
    for (i = 0; i < 3u; i++) {
        still(mk_box(c, 20, 93 + (i32)i * 36, 12, 12, 6, tint[i])); mk_label(c, 42, 88 + (i32)i * 36, 108, ROBOTO_MEDIUM(10), C_WHITE, ALIGN_LEFT, name[i]);
        r->sp[i] = mk_label(c, 144, 88 + (i32)i * 36, 84, ROBOTO_MEDIUM(10), C_MUTED, 3 /* right */, "");
    }
    r->sp[3] = mk_label(c, 20, 202, 208, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, "");
}
static void page_make(Reader *r, lv_obj_t *root) {
    static const u8 id[4] = { IC_PREVIOUS, IC_ZOOMOUT, IC_ZOOMIN, IC_NEXT }; lv_obj_t *b; u32 i;
    r->page = mk_box(root, 0, 0, SCREEN_W, SCREEN_H, 0, C_BLACK);
    r->image = lv_img_create(r->page); lv_obj_set_pos(r->image, 0, 0); lv_obj_add_flag(r->image, FL_CLICKABLE | FL_GESTURE_BUBBLE); lv_obj_clear_flag(r->image, FL_SCROLLABLE);
    lv_obj_add_event_cb(r->image, on_image, 0, r);
    r->msg = mk_text(r->page, 0, 185, SCREEN_W, FT_SMALL, C_WHITE, ALIGN_CENTER, "-");
    r->pill = mk_box(r->page, 8, 8, 240, 64, 22, C_CARD); lv_obj_clear_flag(r->pill, FL_GESTURE_BUBBLE | FL_SCROLLABLE); lv_obj_add_event_cb(r->pill, on_pill, 0, r);
    r->pos = mk_label(r->pill, 0, 8, 240, FT_SMALL, C_WHITE, ALIGN_CENTER, "-");
    b = still(mk_box(r->pill, 16, 44, 208, 6, 3, C_LINE)); r->pos_fill = still(mk_box(b, 0, 0, 6, 6, 3, C_CYAN));     /* the same 208 px on_pill maps the finger to */
    r->bar = mk_box(r->page, 0, 330, SCREEN_W, 64, 0, C_BLACK); set_bg_opa(r->bar, 0);
    for (i = 0; i < 4u; i++) { r->btn[i] = mk_button(r, r->bar, 2 + (i32)i * 64, 0, 60, 60, C_CARD, on_btn); mk_icon(r, r->btn[i], 14, 14, id[i]); }
    lv_obj_add_flag(r->page, FL_HIDDEN);
}
static void *create(lv_obj_t *root) {
    Reader *r = (Reader *)app_malloc(sizeof(Reader)); u32 i;
    if (!r) return 0;
    fill8(r, 0, sizeof(Reader)); r->want = r->want_open = r->jump = NONE;
    for (i = 0; i < IC_COUNT; i++) { r->art[i].hdr = 8u | (32u << 10) | (32u << 21); r->art[i].data_size = sizeof reader_icons[0]; r->art[i].data = reader_icons[i]; }      /* LV_IMG_CF_INDEXED_2BIT */
    (void)appdata_ensure(READER_DIR);                                 /* the phone cannot create the folder */
    if (!blob_load(RD_STATE, &r->st, sizeof r->st) || r->st.magic != MAGIC_STATE || rd_crc(&r->st, sizeof r->st) != r->st.crc) fill8(&r->st, 0, sizeof r->st);
    r->t_poll = lv_tick_get(); index_poll(r);
    home_make(r, root); lib_make(r, root); pops_make(r, root); page_make(r, root); view_show(r);
    list_build(r); r->timer = lv_timer_create(on_tick, 60, r); return r;
}
static int back(void *state) {
    Reader *r = (Reader *)state; if (!r) return 0;
    if (r->mode == M_READ) { read_close(r); return 1; }
    if (r->mode == M_SHEET) { sheet_close(r); return 1; }
    if (r->in_info) { info_close(r); return 1; }
    if (r->in_lib) { r->in_lib = 0; view_show(r); return 1; }
    return 0;
}
static void destroy(void *state) {
    Reader *r = (Reader *)state; if (!r) return;
    if (r->timer) lv_timer_del(r->timer);
    if (r->dirty) state_save(r);
    page_free(r); if (r->frame) app_free(r->frame);
    app_free(r);
}
APP_EXPORT(reader, "Reader", 0, create, back, destroy)
