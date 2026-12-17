/* Shortcuts (docs/shortcuts-app.md): a 2 x 4 grid of cells, each an installed app (/user/hub/aNN.f3x) named by /user/shortcuts.cfg (watch/shortcuts_config.h), or a "+" when empty.
   Tap a filled cell: the app opens inside this one. Tap a "+": a picker lists the installed apps that are not in the grid yet; tapping one fills the cell and saves the file. Long press a
   filled cell: it is removed and the file saved.
   Launching: the loader of hub.c (inst_load: read, check, CRC, app_malloc, relocate) is repeated here (sc_load), because the hub's own statics are not callable from an .f3x, and everything it
   needs (f_open/f_read/app_malloc/crc32_update/F3xHeader) is in ui.h. The inner app builds in a container of this app; back/destroy undo it in the order of hub.c close_app / tile_host.c: widgets
   first, then App->destroy, then the code block is freed.
   Order rule (tile_host.c): the glue's sentinel is the screen's LAST child and its DELETE runs destroy() and frees the block. Every container (grid, picker, inner, back strip) is therefore created in
   create() (before the sentinel) and only emptied (lv_obj_clean) later, never created at tap time: a container created then would sit after the sentinel and its widgets would be deleted after the
   code was freed.
   Memory: a filled cell keeps its 64 x 64 icon (2112 bytes, read from the .f3x header) as long as the grid exists: at most 8 blocks, about 17 KB, allocated one by one (a failed allocation only
   leaves that cell without its icon). The picker holds one block per candidate (at most 15) while it is open. Both are freed on every exit path. */
#include "ui.h"
#include "tile_app.h"
#include "shortcuts_config.h"

#define SC_NAME "Shortcuts"                                     /* this app's own name: never offered by the picker, never launched from a cell */
#define FT_TINY ROBOTO_MEDIUM(10)                               /* 20 px: the cell names */
#define C_EMPTY 0x18c3                                          /* an empty cell: a little lighter than the black background, darker than a filled one */
#define CELL_W 120
#define CELL_H 90                                               /* 2 x 4 cells with 4 px gaps: 6 + 4 * 90 + 3 * 4 = 378 px, inside the tile frame (SCREEN_H - TILE_TOP_PAD = 382) and the Hub window (402) */
#define CELL_X0 6
#define CELL_Y0 6
#define CELL_DX (CELL_W + 4)
#define CELL_DY (CELL_H + 4)
#define ROW_H 90                                                /* the picker rows are the Hub's: 254 x 90, radius 26, 10 px apart, icon 64 x 64 at x 12 */
#define ROW_GAP 10
#define MAX_IMAGE 0x20000u
#define MAX_RELOC 0x2000u
enum { M_GRID = 0, M_PICK = 1, M_APP = 2 };

typedef struct { Icon icon; u8 data[F3X_ICON_SIZE]; } ScIcon;
typedef struct {
    lv_obj_t *root, *frame, *pick, *inner, *note, *cell[SC_N], *prow[SC_SLOTS];   /* the host's container, the grid, the picker's scrolling list, the inner app's container, the "open the Hub once" notice, the cells, the picker rows */
    ScIcon *ic[SC_N], *pic[SC_SLOTS];                           /* the icons of the filled cells and of the picker rows (0 = none) */
    const App *ia; void *ist, *blk;                             /* the open inner app, its state and its loaded code block */
    TileSwipe sw;                                               /* tile_app.h: the right swipe in a tile */
    u8 slot[SC_N], pslot[SC_SLOTS], tile, mode, target, lp;      /* the cells' slots; the slot of each picker row; in a tile; M_*; the cell the picker fills; a long press happened since the last press */
} Sc;

static int sc_read(i32 fd, void *p, u32 n) { u32 got = 0; while (got < n) { i32 r = f_read(fd, (u8 *)p + got, n - got); if (r <= 0) return 0; got += (u32)r; } return 1; }
static char *sc_path(char *b, int slot) { char *e = put(b, "/user/hub/a"); e = putn(e, (u32)slot, 2); return put(e, ".f3x"); }
static int sc_hdr_ok(const F3xHeader *h) {
    return h->magic == F3X_MAGIC && h->version == 1 && h->fw_id == F3X_FW && h->flags == 0 && h->image_size >= 16 && h->image_size <= MAX_IMAGE && (h->image_size & 3) == 0
        && h->reloc_len <= MAX_RELOC && (h->app_off & 3) == 0 && h->app_off + sizeof(App) <= h->image_size && h->name[0] && h->name[23] == 0;
}
static int sc_same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
/* The header of the file in `slot`: 0 = missing or damaged header; else the 24-byte name is in `name` and, when `ic` is given and the icon could be read, 2 (ic filled); otherwise 1.
   (Only the header is checked here; the CRC is checked when the app is launched.) */
static int sc_peek(int slot, char *name, ScIcon *ic) {
    char path[32]; F3xHeader h; i32 fd; int ok;
    sc_path(path, slot); fd = f_open(path, "r"); if (fd < 0) return 0;
    ok = sc_read(fd, &h, sizeof h) && sc_hdr_ok(&h);
    if (ok) {
        mcopy(name, h.name, 24); ok = 1;
        if (ic && sc_read(fd, ic->data, F3X_ICON_SIZE)) { ic->icon.hdr = ICON_HDR_I4(64, 64); ic->icon.data_size = F3X_ICON_SIZE; ic->icon.data = ic->data; ic->icon.pad = 0; ok = 2; }
    }
    f_close(fd); return ok;
}
/* hub.c inst_load, unchanged in substance: the block (free it after destroy) and the App in *app, or 0 */
static void *sc_load(int slot, const App **app) {
    char path[32]; F3xHeader h; u8 chunk[128]; u32 crc = 0, delta, pos = 0, left, i; void *blk = 0; u8 *img, *rel; i32 fd;
    sc_path(path, slot); fd = f_open(path, "r"); if (fd < 0) return 0;
    if (!sc_read(fd, &h, sizeof h) || !sc_hdr_ok(&h)) goto fail;
    for (left = F3X_ICON_SIZE; left;) { u32 n = left < sizeof chunk ? left : (u32)sizeof chunk; if (!sc_read(fd, chunk, n)) goto fail; crc = crc32_update(crc, chunk, n); left -= n; }
    blk = app_malloc(h.image_size + h.reloc_len); if (!blk || ((u32)blk & 7)) goto fail;
    img = (u8 *)blk; rel = img + h.image_size;
    if (!sc_read(fd, img, h.image_size) || !sc_read(fd, rel, h.reloc_len)) goto fail;
    crc = crc32_update(crc, img, h.image_size + h.reloc_len); if (crc != h.crc) goto fail;
    delta = (u32)img - F3X_LINK_BASE;
    for (i = 0; i < h.reloc_len;) {
        u32 v = 0, sh = 0; for (;;) { u8 b; if (i >= h.reloc_len || sh > 28) goto fail; b = rel[i++]; v |= (u32)(b & 0x7f) << sh; sh += 7; if (!(b & 0x80)) break; }
        pos += v * 4; if (pos + 4 > h.image_size) goto fail;
        *(u32 *)(img + pos) += delta;
    }
    f_close(fd); *app = (const App *)(img + h.app_off); return blk;
fail:
    f_close(fd); if (blk) app_free(blk); return 0;
}

/* ---- the file (watch/shortcuts_config.h): anything but a valid one reads as eight empty cells ---- */
static u32 sc_le(const u8 *b) { return b[0] | (u32)b[1] << 8 | (u32)b[2] << 16 | (u32)b[3] << 24; }
static void sc_cfg_read(u8 *slot) {
    u8 b[SC_CFG_SIZE + 1]; i32 fd = f_open(SC_CFG_PATH, "r"); int i, ok = 0;
    for (i = 0; i < SC_N; i++) slot[i] = SC_NONE;
    if (fd < 0) return;
    if (sc_read(fd, b, SC_CFG_SIZE) && f_read(fd, b + SC_CFG_SIZE, 1) <= 0 && sc_le(b) == SC_CFG_MAGIC && crc32_update(0, b, SC_CFG_BODY) == sc_le(b + SC_CFG_BODY)) {
        ok = 1; for (i = 0; i < SC_N; i++) if (b[4 + i] >= SC_SLOTS && b[4 + i] != SC_NONE) ok = 0;
    }
    f_close(fd);
    if (ok) for (i = 0; i < SC_N; i++) slot[i] = b[4 + i];
}
static void sc_cfg_write(const u8 *slot) {                      /* the same rule as todo_app.c save_marks: one blob_save of the whole file */
    u8 b[SC_CFG_SIZE]; u32 c; int i;
    b[0] = (u8)SC_CFG_MAGIC; b[1] = (u8)(SC_CFG_MAGIC >> 8); b[2] = (u8)(SC_CFG_MAGIC >> 16); b[3] = (u8)(SC_CFG_MAGIC >> 24);
    for (i = 0; i < SC_N; i++) b[4 + i] = slot[i];
    c = crc32_update(0, b, SC_CFG_BODY); b[12] = (u8)c; b[13] = (u8)(c >> 8); b[14] = (u8)(c >> 16); b[15] = (u8)(c >> 24);
    blob_save(SC_CFG_PATH, b, SC_CFG_SIZE);
}

/* ---- text ---- */
/* the width of `text` as LVGL lays it out (glyph advances through the font's own lookup, as home_controls.c); an unknown glyph counts 10 px */
static int sc_width(const char *text, const void *font) {
    typedef int (*Glyph)(const void *, void *, u32, u32);
    Glyph glyph = *(Glyph const *)font; int w = 0;
    while (*text) {
        u32 desc[5]; unsigned c = (u8)*text++, next = (u8)*text;
        w += glyph(font, desc, c, next) ? *(u16 *)((u8 *)desc + 4) : 10;
    }
    return w;
}
/* `name` (24 bytes) into `out` (at least 27), cut with ".." until it is at most maxw px wide */
static void sc_fit(char *out, const char *name, const void *font, int maxw) {
    int n = 0;
    while (n < 23 && name[n]) { out[n] = name[n]; n++; }
    out[n] = 0;
    if (sc_width(out, font) <= maxw) return;
    while (n > 1) {
        n--; while (n > 1 && ((u8)name[n] & 0xc0) == 0x80) n--;                   /* not inside a UTF-8 sequence */
        out[n] = '.'; out[n + 1] = '.'; out[n + 2] = 0;
        if (sc_width(out, font) <= maxw) return;
    }
}

/* ---- the grid ---- */
static void sc_ic_free(ScIcon **p) { if (*p) { app_free(*p); *p = 0; } }
/* (re)draws the content of cell i from t->slot[i]: a plus, the app's icon and name, or (the slot is set but its file is missing or damaged) a dimmed note with the slot number */
static void sc_cell_fill(Sc *t, int i) {
    lv_obj_t *c = t->cell[i], *o; char nm[24], fit[28], note[12]; int slot = t->slot[i], got = 0;
    lv_obj_clean(c); sc_ic_free(&t->ic[i]);                      /* the icon's widget first, then its data */
    if (slot == SC_NONE) {
        set_bg_color(c, C_EMPTY);
        o = mk_box(c, CELL_W / 2 - 16, CELL_H / 2 - 2, 32, 4, 0, C_MUTED); lv_obj_clear_flag(o, FL_CLICKABLE);
        o = mk_box(c, CELL_W / 2 - 2, CELL_H / 2 - 16, 4, 32, 0, C_MUTED); lv_obj_clear_flag(o, FL_CLICKABLE);
        return;
    }
    t->ic[i] = (ScIcon *)app_malloc(sizeof(ScIcon));
    got = sc_peek(slot, nm, t->ic[i]);
    if (got != 2) sc_ic_free(&t->ic[i]);
    if (!got) {
        char *e = put(note, "Slot "); putn(e, (u32)slot, 1);
        set_bg_color(c, C_EMPTY);
        mk_text(c, 0, 18, CELL_W, FT_SMALL, C_MUTED, ALIGN_CENTER, note);
        mk_text(c, 0, 48, CELL_W, FT_TINY, C_LINE, ALIGN_CENTER, "not installed");
        return;
    }
    set_bg_color(c, C_CARD);
    if (t->ic[i]) { o = lv_img_create(c); lv_img_set_src(o, &t->ic[i]->icon); lv_obj_set_pos(o, (CELL_W - 64) / 2, 2); }
    sc_fit(fit, nm, FT_TINY, CELL_W - 8);
    mk_text(c, 4, t->ic[i] ? 65 : 33, CELL_W - 8, FT_TINY, C_WHITE, ALIGN_CENTER, fit);
}
/* writes cell `cell` := v into the file (read, change, validate by CRC, write the whole 16 bytes, read back) and shows what the file now says. 1 when the file holds v */
static int sc_set(Sc *t, int cell, u8 v) {
    u8 cur[SC_N], chk[SC_N]; int i;
    sc_cfg_read(cur); cur[cell] = v; sc_cfg_write(cur); sc_cfg_read(chk);
    for (i = 0; i < SC_N; i++) if (chk[i] != t->slot[i]) { t->slot[i] = chk[i]; sc_cell_fill(t, i); }
    return chk[cell] == v;
}
static void sc_show(Sc *t, int mode) {
    t->mode = (u8)mode;
    if (mode == M_GRID) lv_obj_clear_flag(t->frame, FL_HIDDEN); else lv_obj_add_flag(t->frame, FL_HIDDEN);
    if (mode == M_PICK) lv_obj_clear_flag(t->pick, FL_HIDDEN); else lv_obj_add_flag(t->pick, FL_HIDDEN);
    if (mode == M_APP) lv_obj_clear_flag(t->inner, FL_HIDDEN); else lv_obj_add_flag(t->inner, FL_HIDDEN);
}

/* ---- the picker ---- */
static void sc_pick_close(Sc *t) {
    int k;
    lv_obj_clean(t->pick); fill8(t->prow, 0, sizeof t->prow);   /* the rows first ... */
    for (k = 0; k < SC_SLOTS; k++) sc_ic_free(&t->pic[k]);     /* ... then their icon data */
    sc_show(t, M_GRID);
}
static void sc_pick_tap(lv_event_t *e) {
    Sc *t = (Sc *)lv_event_get_user_data(e); lv_obj_t *o = lv_event_get_target(e); int k;
    if (lv_event_get_code(e) != EV_CLICKED) return;
    for (k = 0; k < SC_SLOTS; k++) if (t->prow[k] == o) { u8 slot = t->pslot[k]; motor_once(1, 1); sc_set(t, t->target, slot); sc_pick_close(t); return; }
}
static void sc_pick_open(Sc *t, int cell) {
    int s, k = 0, g, in_grid; char nm[24];
    t->target = (u8)cell;
    lv_obj_clean(t->pick); fill8(t->prow, 0, sizeof t->prow);
    for (s = 0; s < SC_SLOTS; s++) {
        lv_obj_t *r, *l; int got;
        for (g = 0, in_grid = 0; g < SC_N; g++) if (t->slot[g] == s) in_grid = 1;
        if (in_grid) continue;
        t->pic[k] = (ScIcon *)app_malloc(sizeof(ScIcon));
        got = sc_peek(s, nm, t->pic[k]);
        if (got != 2) sc_ic_free(&t->pic[k]);
        if (!got || sc_same(nm, SC_NAME)) { sc_ic_free(&t->pic[k]); continue; }
        t->pslot[k] = (u8)s;
        r = t->prow[k] = mk_box(t->pick, 1, 6 + k * (ROW_H + ROW_GAP), 254, ROW_H, 26, C_CARD);
        lv_obj_add_event_cb(r, sc_pick_tap, 0, t);
        if (t->pic[k]) {
            lv_obj_t *im = lv_img_create(r); lv_img_set_src(im, &t->pic[k]->icon); lv_obj_set_pos(im, 12, (ROW_H - 64) / 2);
            l = mk_text(r, 0, 0, 152, FT_BTN, C_WHITE, ALIGN_LEFT, nm); lv_obj_update_layout(l); lv_obj_align_to(l, im, ALIGN_OUT_RIGHT_MID, 8, 0);
        } else mk_text(r, 12, 30, 230, FT_BTN, C_WHITE, ALIGN_LEFT, nm);
        k++;
    }
    if (!k) mk_text(t->pick, 14, 110, 228, FT_BTN, C_WHITE, ALIGN_CENTER, "No other apps installed");
    lv_obj_scroll_to_y(t->pick, 0, 0);
    sc_show(t, M_PICK);
}

/* ---- launching ---- */
static void sc_close(Sc *t) {
    if (!t->ia) return;
    lv_obj_clean(t->inner);                                     /* its widgets first (their callbacks still have their code) ... */
    t->ia->destroy(t->ist);                                     /* ... then its own cleanup ... */
    app_free(t->blk);                                           /* ... the code block last */
    t->ia = 0; t->ist = 0; t->blk = 0;
    sc_show(t, M_GRID);
}
static void sc_open(Sc *t, int slot) {
    const App *a = 0; void *blk, *st; char nm[24];
    if (t->ia || !sc_peek(slot, nm, 0) || sc_same(nm, SC_NAME)) return;      /* not an app inside itself: it would nest without end */
    blk = sc_load(slot, &a); if (!blk) return;
    sc_show(t, M_APP);
    st = a->create(t->inner);
    if (!st) { lv_obj_clean(t->inner); app_free(blk); sc_show(t, M_GRID); return; }
    t->ia = a; t->ist = st; t->blk = blk;
}
/* In a tile an app opens in the Hub's own app window (hub.c HOST_MODE: window HOST_ID, param 0x100 + slot), full screen with the stock slide, no back strip and no carousel swipe over it (a map can be dragged).
   The record of that window is filled by hub.c host_register once per boot (the Hub's window, or tile_host.c); until then its create pointer (word 7) is 0 and a tap only shows a notice (an app is never opened inside the tile). */
#define SC_HOST_ID 0x10
#define SC_HUB_WIN 0x2b                                         /* the replaced World clock window = the Hub's "Applications" window */
#define SC_HOST_REC ((const u32 *)(0x200fb4e4u + SC_HOST_ID * 0x30u))
static int sc_host_open(Sc *t, int slot) {
    char nm[24]; int op = 2;
    if (!t->tile || !sc_peek(slot, nm, 0) || sc_same(nm, SC_NAME)) return 0;
    if (!SC_HOST_REC[7]) { wm_open(2, SC_HUB_WIN, 0, 0xf); op = 0; }          /* the Hub's own window registers the app window when it is created (hub.c world_create); a non-Samsung phone cannot open it from the app list */
    if (!SC_HOST_REC[7]) return 0;
    wm_open(op, SC_HOST_ID, 0x100 + slot, 0xf);                   /* op 0 (switch) replaces the Hub's list just pushed; op 2 (push) when the record was there already */
    return 1;
}
static void sc_cell(lv_event_t *e) {
    Sc *t = (Sc *)lv_event_get_user_data(e); lv_obj_t *o = lv_event_get_target(e); u32 code = lv_event_get_code(e); int i;
    for (i = 0; i < SC_N && t->cell[i] != o; i++) { }
    if (i == SC_N) return;
    if (code == EV_PRESSED) { t->lp = 0; if (t->note) lv_obj_add_flag(t->note, FL_HIDDEN); return; }
    if (code == EV_LONG_PRESSED) {                              /* the cell is emptied in place (its widget stays: it is the object being pressed) */
        t->lp = 1;                                              /* also on an empty cell: its release must not open the picker */
        if (t->slot[i] != SC_NONE) { motor_once(1, 1); sc_set(t, i, SC_NONE); }
        return;
    }
    if (code != EV_CLICKED) return;
    if (t->lp) { t->lp = 0; return; }                           /* the release of a long press is a click too */
    if (t->slot[i] == SC_NONE) sc_pick_open(t, i);
    else {
        motor_once(1, 1);
        if (!t->tile) sc_open(t, t->slot[i]);
        else if (!sc_host_open(t, t->slot[i]) && t->note) lv_obj_clear_flag(t->note, FL_HIDDEN);   /* never inside the tile: a map there would lose its drags to the carousel */
    }
}
/* what leaves the current screen: the inner app, or the picker. 1 when there was something to leave */
static int sc_leave(Sc *t) {
    if (t->mode == M_APP) { sc_close(t); return 1; }
    if (t->mode == M_PICK) { sc_pick_close(t); return 1; }
    return 0;
}
static int sc_back(void *state);
static void *sc_create(lv_obj_t *root) {
    Sc *t = (Sc *)app_malloc(sizeof(Sc)); int i; lv_obj_t *base; i32 h;
    if (!t) return 0;
    fill8(t, 0, sizeof(Sc));
    t->tile = (u8)in_tile(root); t->root = root;
    base = tile_root(root); h = SCREEN_H - (t->tile ? TILE_TOP_PAD : 0);
    t->frame = mk_box(base, 0, 0, SCREEN_W, h, 0, C_BLACK);     /* the grid's container: hidden while the picker or an inner app shows (in the Hub the root itself must stay visible, the inner app is its child) */
    t->pick = mk_box(base, 0, 0, SCREEN_W, h, 0, C_BLACK);      /* the picker's list: scrolls, hidden until a "+" is tapped */
    lv_obj_add_flag(t->pick, FL_SCROLLABLE); lv_obj_set_scrollbar_mode(t->pick, 0); lv_obj_add_flag(t->pick, FL_HIDDEN);
    sc_cfg_read(t->slot);
    for (i = 0; i < SC_N; i++) {
        t->cell[i] = mk_box(t->frame, CELL_X0 + (i & 1) * CELL_DX, CELL_Y0 + (i >> 1) * CELL_DY, CELL_W, CELL_H, 26, C_EMPTY);
        lv_obj_add_event_cb(t->cell[i], sc_cell, 0, t);
        sc_cell_fill(t, i);
    }
    if (t->tile) {
        t->note = mk_box(t->frame, 12, 150, SCREEN_W - 24, 78, 16, C_BTN); lv_obj_add_flag(t->note, FL_HIDDEN);
        mk_text(t->note, 6, 12, SCREEN_W - 36, FT_BTN, C_WHITE, ALIGN_CENTER, "Cannot open the app window");
    }
    t->inner = mk_root(root); lv_obj_add_flag(t->inner, FL_HIDDEN);   /* created here, before the glue's sentinel; the inner app sees the same host kind as this app */
    if (t->tile) {
        *(u32 *)((u8 *)t->inner + 0x10) = TILE_HOST_MARK;
        tile_swipe_back(root, &t->sw, sc_back, t);              /* a right swipe goes back (inner app, then picker) and never slides to the neighbouring tile there; on the grid it still slides */
        lv_obj_set_scrollbar_mode(root, 0);                     /* the screen became scrollable (left only): no scrollbar */
    }
    return t;
}
static int sc_back(void *state) {
    Sc *t = (Sc *)state;
    if (!t) return 0;
    if (t->mode == M_APP && t->ia->back(t->ist)) return 1;      /* the inner app used the gesture */
    return sc_leave(t);
}
static void sc_destroy(void *state) {
    Sc *t = (Sc *)state; int i;
    if (!t) return;
    if (t->ia) { t->ia->destroy(t->ist); app_free(t->blk); }    /* the host deleted the widgets already (hub.c close_app, the tile sentinel) */
    for (i = 0; i < SC_N; i++) sc_ic_free(&t->ic[i]);
    for (i = 0; i < SC_SLOTS; i++) sc_ic_free(&t->pic[i]);
    app_free(t);
}
APP_EXPORT(shortcuts, "Shortcuts", 0, sc_create, sc_back, sc_destroy)
