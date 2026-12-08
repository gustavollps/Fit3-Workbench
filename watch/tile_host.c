/* tile_host.c: stock TILES that host installed .f3x apps (docs/tiles-feasibility.md): World Clock (tile id 0x12), Together (0xd), Stress (0x10), Steps (0xc) and Food (0xa), each with its own create
 * entry tile_create_<name>. One implementation, parametrised by the tile's index; the slot it hosts is read from /user/tiles.cfg each time the tile is built (tile_config.h), default World Clock -> slot 0,
 * Together -> slot 6, the others none.
 *
 * Not compiled alone: watch/tile_loader.c includes the toolkit's hub.c first (inst_load, app_malloc and friends are its statics) and then this file, so the code lands in the same loader
 * image in the free flash. The descriptors are patched to point `create` at the entry functions below (watch/build_tile_package.py, TILE_PATCHES).
 *
 * The stock tile framework (0x2c17ee70) makes a full-screen black LVGL screen, adds its tile_event_cb to it and calls create(screen). We do what hub.c does to run an installed app:
 * inst_load() the .f3x of the slot named by the cfg, app->create(screen). Nothing stays in static data (freestanding): the app, its state and its loaded block live in one TileHost block from app_malloc.
 *
 * Teardown. A tile screen is deleted when the window is left (the delete-screen window flag), but the framework can also lv_obj_clean() it and build another tile in the same screen
 * (0x2c17e6ac), which sends no DELETE to the screen itself. So the DELETE handler sits on a hidden, zero-size, non-clickable SENTINEL child created LAST: both paths delete it, and after
 * the app's own widgets, so the app's widget callbacks never run from a freed code block. It calls app->destroy(state), frees the block, frees the host.
 *
 * Taps: the app's buttons do not set EVENT_BUBBLE, so a tap on a button never reaches tile_event_cb (which would open desc.window; the descriptors say 0xffff = nothing). A gesture bubbles
 * (LV_OBJ_FLAG_GESTURE_BUBBLE is on by default for children), so the carousel's swipes still reach the screen. The window manager owns the swipe: an app's back() is never called in a tile.
 * An app that has screens inside itself (To-do) learns it is in a tile from the marker TILE_HOST_MARK in the screen's user_data (the Hub's window stores its Win pointer there) and offers a
 * visible back control of its own. */
#include "tile_config.h"
typedef struct { const App *app; void *st; void *blk; } TileHost;

static void tile_on_sentinel(lv_event_t *e) {
    TileHost *h;
    if (lv_event_get_code(e) != EV_DELETE) return;
    h = (TileHost *)lv_event_get_user_data(e);
    if (h->app) h->app->destroy(h->st);                          /* timers and state first ... */
    if (h->blk) app_free(h->blk);                                /* ... the code block only after destroy has returned (as hub.c close_app) */
    app_free(h);
}

/* the slot this tile hosts: TILE_NONE, or 0..15. Bounded read of /user/tiles.cfg (13 bytes, one extra byte read to see a longer file); anything wrong at all -> the defaults. */
static int tile_cfg_slot(int idx, int def) {
    u8 b[16]; i32 fd = f_open(TILE_CFG_PATH, "r"); int i, ok = 0;
    if (fd < 0) return def;
    if (read_all(fd, b, 13) && f_read(fd, b + 13, 1) <= 0 && (b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24) == TILE_CFG_MAGIC
        && crc32_update(0, b, 9) == (b[9] | b[10] << 8 | b[11] << 16 | (u32)b[12] << 24)) {
        ok = 1; for (i = 0; i < TILE_N; i++) if (b[4 + i] > 15 && b[4 + i] != TILE_NONE && (!TILE_ORIGINAL_SUPPORTED || i == 0 || b[4 + i] != TILE_ORIGINAL)) ok = 0;
    }
    f_close(fd);
    return ok ? (int)b[4 + idx] : def;
}

/* desc.create(screen) of a hosting tile; the return value is ignored by the framework. */
static void tile_host(lv_obj_t *scr, int slot, const char *name) {
    TileHost *h; const App *a = 0; void *blk, *st; lv_obj_t *sen; char msg[48], *p;
    lv_obj_clear_flag(scr, FL_SCROLLABLE); set_bg_color(scr, C_BLACK); set_bg_opa(scr, 255);   /* as hub.c; the framework only sets the colour */
    *(u32 *)((u8 *)scr + 0x10) = TILE_HOST_MARK;                 /* lv_obj_t.user_data: "this is a tile, not the Hub's window" (stock tile code does not use it) */
    p = put(msg, name);
    if (slot == TILE_NONE) { put(p, "\nno app assigned"); mk_text(scr, 14, 150, 228, FT_BTN, C_WHITE, ALIGN_CENTER, msg); return; }
    h = (TileHost *)app_malloc(sizeof(TileHost)); if (!h) return;
    fill8(h, 0, sizeof(TileHost));
    blk = inst_load(slot, &a);
    st = blk ? a->create(scr) : 0;
    if (!st) {                                                   /* slot empty or damaged: say so; a tap does nothing (window 0xffff) */
        if (blk) app_free(blk);
        p = put(p, "\nslot "); p = putn(p, (u32)slot, 1); put(p, " empty\nor damaged");
        mk_text(scr, 14, 150, 228, FT_BTN, C_WHITE, ALIGN_CENTER, msg);
        app_free(h); return;
    }
    h->app = a; h->st = st; h->blk = blk;
    sen = lv_obj_create(scr);                                    /* created last: deleted last */
    lv_obj_set_size(sen, 0, 0); lv_obj_clear_flag(sen, FL_CLICKABLE); lv_obj_add_flag(sen, FL_HIDDEN);
    lv_obj_add_event_cb(sen, tile_on_sentinel, 0, h);
}

/* the create entries of the five descriptors: Thumb address | 1 goes to the descriptor (watch/build_tile_package.py). The index is the position in the cfg file. */
/* Experimental original dispatch. This is unreachable while
 * TILE_ORIGINAL_SUPPORTED is 0: the framework resolves live windows through a
 * mutable position list and descriptors are shared by tile ID. Reordering can
 * therefore route callbacks to the wrong instance or create a singleton twice.
 * Do not enable until per-window ownership and stock lifecycle are verified. */
typedef struct { u32 create, enter, event, unused, leave; short window; unsigned short pad; u32 param; } TileDesc;
static void tile_dispatch(lv_obj_t *scr, int idx, int def, const char *name,
                          u32 desc_addr, u32 stock_create, u32 stock_event,
                          u32 stock_leave, short stock_window, u32 stock_param) {
    int slot = tile_cfg_slot(idx, def);
    volatile TileDesc *d = (volatile TileDesc *)desc_addr;
    if (slot == TILE_ORIGINAL) {
        d->event = stock_event; d->leave = stock_leave;
        d->window = stock_window; d->param = stock_param;
        ((void (*)(lv_obj_t *))stock_create)(scr);
    } else {
        d->event = 0; d->leave = 0; d->window = -1; d->param = 0;
        tile_host(scr, slot, name);
    }
}
__attribute__((section(".text.entry.tile_world"))) void tile_create_world(lv_obj_t *scr) { tile_host(scr, tile_cfg_slot(0, TILE_DEF_WORLD), "World Clock"); }
__attribute__((section(".text.entry.tile_together"))) void tile_create_together(lv_obj_t *scr) { tile_dispatch(scr, 1, TILE_DEF_TOGETHER, "Together", 0x200fa574, 0x0c1f1bf5, 0, 0x0c1f28a5, 0x28, 2); }
__attribute__((section(".text.entry.tile_stress"))) void tile_create_stress(lv_obj_t *scr) { tile_dispatch(scr, 2, TILE_DEF_STRESS, "Stress", 0x200fa53c, 0x0c1ca2f5, 0x0c1ca3e1, 0x0c1ca3b1, 0x13, 0); }
__attribute__((section(".text.entry.tile_steps"))) void tile_create_steps(lv_obj_t *scr) { tile_dispatch(scr, 3, TILE_DEF_STEPS, "Steps", 0x200fa520, 0x0c1849ad, 0, 0x0c18440d, 0x32, 0); }
__attribute__((section(".text.entry.tile_food"))) void tile_create_food(lv_obj_t *scr) { tile_dispatch(scr, 4, TILE_DEF_FOOD, "Food", 0x200fa478, 0x0c1ed851, 0, 0x0c1ed939, 0x27, 0); }
