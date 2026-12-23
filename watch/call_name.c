/* call_name.c: the name the phone sent, on the stock ringing page, when the call record has no name.
 * A record without a number takes only an app call's name, one with a number only a phone call's (cn_wanted).
 * Included by tile_loader.c (CALL_NAME, watch/build_tile_package.py --call-name), before tile_capability.c, whose 061 hook
 * hands "/user/cn/..." and "/user/cp/..." to cn_receive (the file thread). call_label replaces `bl 0x2c152b54` at 0x2c152d12 in the page builder
 * 0x2c152bd8 (the GUI thread), where r3 still holds the call record; the stock function ignores r3 and returns the label in r0.
 * While such a label exists it has one 250 ms timer and one heap block of 76 bytes; the label's LV_EVENT_DELETE frees both.
 * Contract: docs/band-data-paths.md. */
#include "callname.h"
#define CN_BOX ((CnBox *)CN_ADDR)
#define CN_PERIOD_MS 250u
#define cn_stock_label(parent, w, y) F(0x2c152b54, lv_obj_t *, (lv_obj_t *, int, int))(parent, w, y)
#define CN_REC_NAME 0x1b0                                /* 128 bytes, read by the stock label picker 0x2c152aa0 */
#define CN_REC_NUMBER 0x230                              /* 32 bytes */

typedef struct { lv_obj_t *lab; lv_timer_t *timer; u32 start, kind; char shown[CN_NAME_MAX + 1]; } CnCtx;

static void cn_receive(u32 kind, const char *payload) {
    char name[CN_NAME_MAX + 1];
    int r = cn_decode(payload, name);
    if (r > 0) cn_store(CN_BOX, kind, name, lv_tick_get());
    else if (!r) cn_clear(CN_BOX);                       /* malformed: the mailbox is left as it is */
}
static void cn_apply(CnCtx *c) {
    char name[CN_NAME_MAX + 1]; int i;
    if (!cn_read(CN_BOX, c->kind, c->start, lv_tick_get(), name)) return;
    for (i = 0; name[i] == c->shown[i]; i++) if (!name[i]) return;       /* same text: do not restart the label's scrolling */
    for (i = 0; i <= CN_NAME_MAX; i++) if (!(c->shown[i] = name[i])) break;
    lv_label_set_text(c->lab, name);
}
static void cn_tick(lv_timer_t *t) { cn_apply((CnCtx *)timer_user_data(t)); }
static void cn_on_delete(lv_event_t *e) {
    CnCtx *c = (CnCtx *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_DELETE) return;
    lv_timer_del(c->timer); app_free(c);
}
__attribute__((section(".text.entry.call_label")))
lv_obj_t *call_label(lv_obj_t *parent, int w, int y, const u8 *rec) {
    lv_obj_t *lab = cn_stock_label(parent, w, y);
    CnCtx *c; u32 kind;
    if (!lab || !(kind = cn_wanted((const char *)rec + CN_REC_NAME, 128, (const char *)rec + CN_REC_NUMBER, 32))) return lab;
    c = (CnCtx *)app_malloc(sizeof *c);
    if (!c) return lab;
    c->lab = lab; c->kind = kind; c->start = lv_tick_get(); c->shown[0] = 0;
    cn_apply(c);                                         /* the name may already be there */
    c->timer = lv_timer_create(cn_tick, CN_PERIOD_MS, c);
    if (!c->timer) { app_free(c); return lab; }
    lv_obj_add_event_cb(lab, cn_on_delete, 0, c);
    return lab;
}
