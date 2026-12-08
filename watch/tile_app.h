/* tile_app.h: what a hosted app does to fit a stock tile (watch/tile_host.c, docs/tiles-feasibility.md "Page indicator", "Swipe back in a tile"). Include after ui.h.
 *
 * Right after a swipe the carousel shows its page dots over the top of a tile (firmware 0x2c227218: top-mid, y 2..13). In a tile the app therefore builds inside a transparent frame
 * TILE_TOP_PAD px down instead of on the screen itself. The app does it, not the firmware glue, so a change ships with the app (band-install) and needs no reflash. The glue marks a tile
 * screen with TILE_HOST_MARK in its user_data; the Hub's window never carries it, so tile_root returns the root unchanged there.
 *
 * Call it in create() after the app's own allocation succeeded (a create that returns 0 must leave nothing on the screen). The frame is a child of the screen, so it is deleted with it, and
 * before the glue's sentinel (created after create() returns): the app's widgets still go before its code block. Not clickable (a tap beside the controls still reaches the screen, i.e.
 * tile_event_cb), GESTURE_BUBBLE as created (swipes reach the carousel), not scrollable: the frame is SCREEN_H - TILE_TOP_PAD (382) px tall, so an app lays out its tile variant to end
 * above that (in_tile() before tile_root(), or in_tile(frame) after it). */
#ifndef TILE_APP_H
#define TILE_APP_H
#include "tile_config.h"
H int in_tile(lv_obj_t *root) { return *(u32 *)((u8 *)root + 0x10) == TILE_HOST_MARK; }       /* lv_obj_t.user_data */
H lv_obj_t *tile_root(lv_obj_t *root) {
    lv_obj_t *f;
    if (!in_tile(root) || !(f = lv_obj_create(root))) return root;
    lv_obj_set_size(f, SCREEN_W, SCREEN_H - TILE_TOP_PAD); lv_obj_set_pos(f, 0, TILE_TOP_PAD);
    lv_obj_clear_flag(f, FL_SCROLLABLE | FL_CLICKABLE); lv_obj_set_scrollbar_mode(f, 0);
    set_bg_opa(f, 0); set_border_width(f, 0); set_radius(f, 0); set_pad_all(f, 0);
    *(u32 *)((u8 *)f + 0x10) = TILE_HOST_MARK;                   /* the frame is a tile root too */
    return f;
}

/* ---- swipe back in a tile (docs/tiles-feasibility.md, "Swipe back in a tile")
 * In the Hub a right swipe calls the app's back(); in a tile the window manager owns the swipe: its drag handler (0x2c2261f8, run from LVGL's pointer processing 0x2c279464 BEFORE the
 * gesture code) starts the slide to the neighbour after 30 px, long before LVGL's 50 px gesture, so the app never sees it. The firmware's own exception: the drag handler is skipped while an
 * LVGL object is being drag-scrolled, unless the window manager's hand-off mask (wm +0xe8, 0x2c225164/70/84) has that scroll direction; LVGL picks a scroll object after 10 px.
 * tile_swipe_back() uses exactly that: the frame becomes scrollable to the LEFT only (a finger moving right), without elastic or momentum, with 1 px of content beyond its right edge so it
 * qualifies, and never actually moves. A rightward drag that starts on any clickable app widget chains up to the frame and gives it LV_EVENT_SCROLL_BEGIN after 10 px:
 *   back(state) returns 1 -> the app went back; the press is ended (lv_indev_wait_release), the window manager never runs for it.
 *   back(state) returns 0 -> the hand-off mask gets LEFT|RIGHT, so on the next input read the drag handler runs as before and slides to the neighbour (from the drag accumulated since the press).
 * Left, up and down drags never select the frame and behave as before. A drag that starts on bare background (no clickable app object under the finger) reaches the screen, not the frame,
 * and slides as before. Hand-off bits this helper set are cleared again on the next drag and when the frame is deleted.
 * Call once in create(), right after tile_root(), with the frame it returned; a no-op outside a tile. `sw` must live as long as the frame (put it in the app's state: the frame is deleted,
 * and its DELETE runs, before the glue calls destroy()). */
#define FL_SCROLL_ELASTIC (1u << 5)
#define FL_SCROLL_MOMENTUM (1u << 6)
#define EV_SCROLL_BEGIN 9
#define lv_event_get_param(e)       F(0x2c27d990, void *, (lv_event_t *))(e)
#define lv_obj_set_scroll_dir(o, d) F(0x2c27b610, void, (lv_obj_t *, u32))(o, d)              /* 1 = LV_DIR_LEFT */
#define lv_indev_wait_release(i)    F(0x2c27938e, void, (lv_indev_t *))(i)
#define wm_handoff_get()            F(0x2c225164, u32, (void))()                             /* wm +0xe8: scroll directions the window manager may take over */
#define wm_handoff_set(m)           F(0x2c225170, void, (u32))(m)                            /* |= m */
#define wm_handoff_clear(m)         F(0x2c225184, void, (u32))(m)                            /* &= ~m */
typedef struct { int (*back)(void *); void *st; u32 handed; } TileSwipe;
H void tile_swipe_cb(lv_event_t *e) {
    TileSwipe *t = (TileSwipe *)lv_event_get_user_data(e); u32 c = lv_event_get_code(e);
    if (c != EV_SCROLL_BEGIN && c != EV_DELETE) return;
    if (t->handed) { wm_handoff_clear(t->handed); t->handed = 0; }
    if (c != EV_SCROLL_BEGIN || lv_event_get_param(e)) return;                     /* a scroll animation carries a parameter, a finger drag does not */
    if (t->back(t->st)) { lv_indev_wait_release(lv_indev_get_act()); return; }      /* went back inside the app: the rest of this press does nothing */
    t->handed = 3u & ~wm_handoff_get(); wm_handoff_set(3u);                        /* nothing to go back to: the window manager slides as before */
}
H void tile_swipe_back(lv_obj_t *frame, TileSwipe *sw, int (*back)(void *), void *state) {
    lv_obj_t *p;
    if (!in_tile(frame) || !(p = lv_obj_create(frame))) return;
    sw->back = back; sw->st = state; sw->handed = 0;
    lv_obj_set_size(p, 1, 1); lv_obj_set_pos(p, SCREEN_W, 0); lv_obj_clear_flag(p, FL_CLICKABLE | FL_SCROLLABLE);
    set_bg_opa(p, 0); set_border_width(p, 0);                                       /* outside the screen: never drawn, only makes the frame's scroll_right 1 */
    lv_obj_add_flag(frame, FL_SCROLLABLE); lv_obj_clear_flag(frame, FL_SCROLL_ELASTIC | FL_SCROLL_MOMENTUM);
    lv_obj_set_scroll_dir(frame, 1);
    lv_obj_add_event_cb(frame, tile_swipe_cb, 0, sw);
}
#endif
