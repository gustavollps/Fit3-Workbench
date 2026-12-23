/* Reply stub (test app): the smallest keyboard for the "Write reply" row (watch/reply_host.c, reply_app.h). Select its slot in /user/kbd.cfg (kbd_config.h) and tap the row:
   one button submits the fixed text "ok" through reply_submit(); the glue sends it with the notification's seq_id and shows "Sent", or the reason it did not.
   Opened from the Hub (no ReplyCtx in the screen) it only says so. No file is read or written. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "tile_app.h"
#include "reply_app.h"

typedef struct { ReplyCtx *ctx; lv_obj_t *l; char c[TXT_MAX]; int last; } ReplyStub;

static void rs_click(lv_event_t *e) {
    ReplyStub *p = (ReplyStub *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    p->last = reply_submit(p->ctx, "ok", 2);
    set_txt(p->l, p->c, p->last == REPLY_OK ? "submitted" : p->last == REPLY_E_LINK ? "no phone link" : p->last == REPLY_E_BUSY ? "busy" : "refused");
}
static void *rs_create(lv_obj_t *root) {
    ReplyStub *p = (ReplyStub *)app_malloc(sizeof(ReplyStub));
    if (!p) return 0;
    fill8(p, 0, sizeof(ReplyStub));
    p->ctx = reply_ctx(root);                                   /* before tile_root: the glue's screen carries the ctx */
    root = tile_root(root);
    mk_text(root, 0, 20, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Reply stub");
    if (!p->ctx) { p->l = mk_text(root, 14, 110, 228, FT_SMALL, C_WHITE, ALIGN_CENTER, "Open from a notification"); return p; }
    p->l = mk_text(root, 14, 100, 228, FT_SMALL, C_WHITE, ALIGN_CENTER, "ready");
    mk_pill(root, 48, 180, 160, "Send ok", 0, rs_click, p);
    return p;
}
static int rs_back(void *state) { (void)state; return 0; }
static void rs_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(reply_stub, "Reply stub", 0, rs_create, rs_back, rs_destroy)
