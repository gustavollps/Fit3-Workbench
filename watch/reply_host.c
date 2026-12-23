/* reply_host.c: a "Write reply" row on the stock Reply page that opens a keyboard .f3x app (the slot named by /user/kbd.cfg, kbd_config.h) in a window of our own; the app hands the text
 * back through a ReplyCtx (reply_app.h) and the glue sends it with the notification's seq_id through the firmware reply sender, the function the stock reply rows end in.
 *
 * Not compiled alone: watch/tile_loader.c includes the toolkit's hub.c first (inst_load, slot_path, read_all, app_malloc and friends are its statics). The row part is the toolkit's
 * src/watch/kbd.c (reply_page, reply_refresh, kb_add_row, kb_row_click, the window record) without its built-in keyboard: the keyboard is an installed app.
 *
 *   reply_page / reply_refresh  watch/build_tile_package.py points the two places that build the stock page (0x2c1d0f92 tail call, 0x2c1d2598 call; toolkit build_package.py
 *                               reply_hook) at them: the stock builder runs, then rh_add_row adds our row on top.
 *   the row                     fetches the notice the page is about (the same lookup as the stock rows), allocates one ReplyHost block holding the ReplyCtx and the seq_id, and opens
 *                               window RH_ID with that block as the wm_open argument.
 *   the window                  rh_create adopts the block, checks /user/kbd.cfg (bounded read) and the slot's header CRC, inst_load()s the slot, puts &host->ctx in the screen's user_data
 *                               and calls app->create(screen). A hidden SENTINEL child created LAST (as tile_host.c) tears down on DELETE: destroy, the code block, the host.
 *   back                        a right swipe goes to app->back(state) first; not consumed -> the window is left without sending (wm_open(3, -1, 0, BACK_ANIM)).
 *   submit                      reply_text_ok, phone link, send_reply(seq, copy of the text), "Sent" and leave after 700 ms; on an error the reason stays 1.5 s and the app may retry.
 *
 * Heap: while the window is open the glue holds one ReplyHost block (sizeof, about 160 bytes) plus the keyboard image; the 0x600-byte notice record is freed inside the click. */
#include "kbd_config.h"
#include "reply_app.h"
#ifndef RH_ID
#define RH_ID 0x9c                                               /* a window id nobody uses (its record is all zeros in the flash; the toolkit's kbd.c used the same) */
#endif
#define rh_notice_screen()        (*(lv_obj_t **)0x201160a0)     /* the screen of the Reply page (cleaned and rebuilt by 0x2c1d0b94) */
#define rh_reply_count()          (*(u32 *)0x2011609c)           /* stored quick replies on the page */
#define rh_notice_key()           (*(u32 *)0x201160a8)           /* the notice the page is about: group key and index, stored by 0x2c1d09d0 */
#define rh_notice_index()         (*(u32 *)0x201160a4)
#define rh_phone_linked()         F(0x2c0e6ef4, u32, (void))()
#define rh_fetch_notice(buf, a, b, flag) F(0x2c0ed1f8, void, (void *, u32, u32, u32, void *))(buf, 1, a, b, flag)
#define rh_send_reply(seq, text, n) F(0x2c112f58, u32, (u32, const char *, u32))(seq, text, n)
#define rh_stock_reply_page()     F(0x2c1d0b94, void, (void))()  /* the refresh variant (event 0x42) */
#define rh_stock_reply_main(a, b, c) F(0x2c1d09d0, void, (u32, u32, u32))(a, b, c)   /* (screen, index - 1, notice id); stores them in 0x201160a0/a4/a8 */
#define rh_current_window()       F(0x2c224d90, u32, (void))()
#define RH_WM_BUSY                (*(const volatile u8 *)0x200fd42eu)   /* wm state 0x200fd404 +0x2a: the drag handler returns while it is set (docs/tiles.md); a transition, by inference */
#define RH_REC_SIZE 0x600
#define RH_REC_SEQ 0x124
#define RH_SENT_MS 700u
#define RH_ERROR_MS 1500u

typedef struct {
    ReplyCtx ctx;                                                /* first: the screen's user_data points here, and submit gets it back */
    u32 seq, adopted;                                            /* the notification's seq_id; set by rh_create (a block is adopted once) */
    const App *app; void *st, *blk;
    lv_obj_t *scr, *over; lv_timer_t *timer; u32 over_t;
    u8 leaving, sent, pad[2];
    char text[REPLY_MAX_LEN + 4];                                /* the sent text, copied: the app's buffer may change or go away before the queue reads it */
} ReplyHost;

static int rh_submit(ReplyCtx *c, const char *text, unsigned len);
static ReplyHost *rh_host(lv_obj_t *scr) { return (ReplyHost *)reply_ctx(scr); }
static void rh_leave(ReplyHost *h) {
    if (h) { if (h->leaving) return; h->leaving = 1; }
    wm_open(3, -1, 0, BACK_ANIM);
}
static void rh_teardown(ReplyHost *h) {
    if (h->timer) lv_timer_del(h->timer);
    if (h->app) h->app->destroy(h->st);                          /* the app's timers and state first ... */
    if (h->blk) app_free(h->blk);                                /* ... its code only after destroy has returned */
    if (h->scr) *(u32 *)((u8 *)h->scr + 0x10) = 0;
    h->ctx.magic = 0; app_free(h);                               /* a stale wm_open argument can never be adopted again */
}
static void rh_on_sentinel(lv_event_t *e) { if (lv_event_get_code(e) == EV_DELETE) rh_teardown((ReplyHost *)lv_event_get_user_data(e)); }
static void rh_tick(lv_timer_t *t) {
    ReplyHost *h = (ReplyHost *)timer_user_data(t);
    if (!h->over || lv_tick_get() - h->over_t <= (h->sent ? RH_SENT_MS : RH_ERROR_MS)) return;
    if (h->sent) { rh_leave(h); return; }                        /* the message stays while the window slides away */
    lv_obj_del(h->over); h->over = 0;
}
static void rh_note(ReplyHost *h, const char *msg) {
    h->over = mk_root(h->scr);                                   /* opaque and clickable: covers the keyboard while the message shows */
    mk_text(h->over, 14, 150, 228, FT_NAME, C_WHITE, ALIGN_CENTER, msg);
    h->over_t = lv_tick_get();
    if (!h->timer) h->timer = lv_timer_create(rh_tick, 100, h);
}
static int rh_submit(ReplyCtx *c, const char *text, unsigned len) {
    ReplyHost *h = (ReplyHost *)c; unsigned i;
    if (h->leaving || h->sent || h->over) return REPLY_E_BUSY;
    if (!reply_text_ok(text, len, REPLY_MAX_LEN)) { motor_once(4, 1); rh_note(h, "Cannot send\nthis text"); return REPLY_E_TEXT; }
    if (!rh_phone_linked()) { motor_once(4, 1); rh_note(h, "Phone not\nconnected"); return REPLY_E_LINK; }
    for (i = 0; i < len; i++) h->text[i] = text[i];
    h->text[len] = 0;
    rh_send_reply(h->seq, h->text, len); motor_once(1, 1);
    h->sent = 1; rh_note(h, "Sent");
    return REPLY_OK;
}
static void rh_on_screen(lv_event_t *e) {
    lv_obj_t *scr = (lv_obj_t *)lv_event_get_user_data(e); ReplyHost *h;
    if (lv_event_get_code(e) != EV_GESTURE || lv_indev_get_gesture_dir(lv_indev_get_act()) != 2) return;
    h = rh_host(scr);
    if (h && !h->leaving && !h->over && h->app && h->app->back(h->st)) { ui_gesture_consume(); return; }   /* the app used it (an overlay of its own closed) */
    rh_leave(h);                                                 /* nothing sent */
    ui_gesture_consume();
}
/* the bounded read of /user/kbd.cfg: the slot, or -1 (missing, short, long or invalid) */
static int rh_cfg_slot(u32 *hcrc) {
    u8 b[KBD_CFG_SIZE + 1]; i32 fd = f_open(KBD_CFG_PATH, "r"); int slot = -1;
    if (fd < 0) return -1;
    if (read_all(fd, b, KBD_CFG_SIZE) && f_read(fd, b + KBD_CFG_SIZE, 1) <= 0) slot = kbd_cfg_parse(b, KBD_CFG_SIZE, crc32_update(0, b, 12), hcrc);
    f_close(fd);
    return slot;
}
/* 1 when the slot's file exists and its header carries the CRC the selection recorded */
static int rh_slot_matches(int slot, u32 hcrc) {
    char path[32]; F3xHeader hd; i32 fd; int ok;
    slot_path(path, slot);
    if ((fd = f_open(path, "r")) < 0) return 0;
    ok = read_all(fd, &hd, sizeof hd) && hd.magic == F3X_MAGIC && hd.crc == hcrc;
    f_close(fd);
    return ok;
}
static lv_obj_t *rh_create(u32 param) {
    lv_obj_t *scr = lv_obj_create(0), *sen; ReplyHost *h = (ReplyHost *)param; const App *a = 0; const char *msg = 0; int slot; u32 hcrc = 0;
    lv_obj_clear_flag(scr, FL_SCROLLABLE); set_bg_color(scr, C_BLACK); set_bg_opa(scr, 255);
    lv_obj_add_event_cb(scr, rh_on_screen, 0, scr);
    /* the block comes from app_malloc (the band's heap is in PSRAM, docs/band-hardware.md): any aligned RAM address is read and the magic decides, as kbd.c */
    if (param < 0x20000000u || param >= 0x40000000u || (param & 3) || h->ctx.magic != REPLY_CTX_MAGIC || h->adopted) {
        mk_text(scr, 14, 150, 228, FT_BTN, C_WHITE, ALIGN_CENTER, "Open this from\na notification");
        return scr;
    }
    h->adopted = 1; h->scr = scr;
    *(ReplyHost **)((u8 *)scr + 0x10) = h;                       /* lv_obj_t.user_data: reply_ctx() in the app's create, and the back gesture on every path */
    if ((slot = rh_cfg_slot(&hcrc)) < 0) msg = "No keyboard\nselected";
    else if (!rh_slot_matches(slot, hcrc)) msg = "Keyboard changed:\nselect it in\nthe companion";
    else if ((h->blk = inst_load(slot, &a)) && (h->st = a->create(scr))) h->app = a;
    else { if (h->blk) app_free(h->blk); h->blk = 0; msg = "Keyboard cannot\nopen"; }
    if (msg) mk_text(scr, 14, 140, 228, FT_BTN, C_WHITE, ALIGN_CENTER, msg);
    sen = lv_obj_create(scr);                                    /* created last: deleted last, after the app's widgets */
    lv_obj_set_size(sen, 0, 0); lv_obj_clear_flag(sen, FL_CLICKABLE); lv_obj_add_flag(sen, FL_HIDDEN);
    lv_obj_add_event_cb(sen, rh_on_sentinel, 0, h);
    return scr;
}
/* (0, 0) entered: remember the id; (0, 8) key policy 0x2c4 as every window of ours; everything else 0 (docs/details.md section 2, toolkit hub.c world_event) */
static u32 rh_event(u32 cls, u32 kind, void *data) {
    (void)data; cls &= 0xff; kind &= 0xff;
    if (cls == 0 && kind == 0) { wm_set_current(RH_ID); return 0; }
    if (cls == 0 && kind == 8) return 0x2c4;
    return 0;
}
static void rh_nop(void) { }
/* the window record in the RAM table, filled on the first tap (flags 0xd3: layer 3, the screen is deleted when the window is left); kept until the band restarts */
static void rh_register(void) {
    u32 *r = (u32 *)(0x200fb4e4u + RH_ID * 0x30u);
    if (r[7] == (u32)rh_create) return;
    r[2] = 0x0a; r[3] = 2; r[7] = (u32)rh_create; r[8] = 0; r[9] = (u32)rh_event; r[10] = (u32)rh_nop; r[11] = (u32)rh_nop;
    r[0] = 0x01d30000u | RH_ID;
}

/* ---- the row on the Reply page (toolkit kbd.c kb_add_row) ---- */
static lv_obj_t *rh_kid(lv_obj_t *o, u32 i) {
    u8 *spec = *(u8 **)((u8 *)o + 8); if (!spec || i >= *(u32 *)(spec + 4)) return 0;
    return (*(lv_obj_t ***)spec)[i];
}
static u32 rh_nkids(lv_obj_t *o) { u8 *spec = *(u8 **)((u8 *)o + 8); return spec ? *(u32 *)(spec + 4) : 0; }
static i32 rh_lh(const void *font) { return *(const i32 *)((const u8 *)font + 8); }     /* lv_font_t.line_height */
static void rh_row_click(lv_event_t *e) {
    u8 *rec; ReplyHost *h; u8 flag = 0;
    if (lv_event_get_code(e) != EV_CLICKED || RH_WM_BUSY || rh_current_window() == RH_ID) return;   /* a second tap while the window opens */
    if (!(rec = (u8 *)app_malloc(RH_REC_SIZE))) return;
    if (!(h = (ReplyHost *)app_malloc(sizeof(ReplyHost)))) { app_free(rec); return; }
    fill8(rec, 0, RH_REC_SIZE);
    rh_fetch_notice(rec, rh_notice_key(), rh_notice_index(), &flag);   /* the same lookup as the stock reply rows (0x2c1d0770) */
    fill8(h, 0, sizeof(ReplyHost));
    h->ctx.magic = REPLY_CTX_MAGIC; h->ctx.abi = REPLY_ABI; h->ctx.max_len = REPLY_MAX_LEN; h->ctx.submit = rh_submit;
    h->seq = *(u32 *)(rec + RH_REC_SEQ);
    app_free(rec);
    if (!h->seq) { app_free(h); return; }   /* the record was zeroed first: seq 0 means the lookup found no notice (dismissed meanwhile); nothing to reply to */
    rh_register(); motor_once(1, 1);
    wm_open(2, RH_ID, (i32)(u32)h, 0xf);
}
/* our row above the stock ones (their positions are fixed once, so they are moved down by hand); the font of app_get_font(0) and, with stored replies, the height of the first stock row */
static void rh_add_row(void) {
    lv_obj_t *scr = rh_notice_screen(), *cont, *row; const void *font; i32 *cc, *f0, RH; u32 n, i;
    const i32 GAP = 10, TOP = 20;
    if (!scr || !(cont = rh_kid(scr, 0))) return;
    lv_obj_update_layout(cont);
    font = F(0x2c213a90, const void *, (u32))(0);
    cc = (i32 *)((u8 *)cont + 0x14); f0 = rh_nkids(cont) ? (i32 *)((u8 *)rh_kid(cont, 0) + 0x14) : 0;
    RH = rh_reply_count() > 0 && f0 ? f0[3] - f0[1] + 1 : rh_lh(font) + 24;
    row = mk_box(cont, 0, TOP, 254, RH, 26, C_BTN);
    mk_text(row, 0, (RH - rh_lh(font)) / 2, 254, font, C_WHITE, ALIGN_CENTER, "Write reply");
    lv_obj_add_event_cb(row, rh_row_click, 0, 0);
    n = rh_nkids(cont) - 1;                                      /* the stock children (ours is the last) */
    if (rh_reply_count() > 0) {
        for (i = 0; i < n; i++) { lv_obj_t *c = rh_kid(cont, i); i32 *b = (i32 *)((u8 *)c + 0x14); lv_obj_set_pos(c, b[0] - cc[0], b[1] - cc[1] + RH + GAP); }
    } else if (n && f0) {                                        /* "no replies": our row goes below the text */
        lv_obj_set_pos(row, 0, f0[3] - cc[1] + 24);
    }
}
/* the two hooks: the page of the reply icon (reached by a tail call: same arguments, same caller) and its refresh when the phone sends new replies. Both rebuild the page, both get the row */
__attribute__((section(".text.entry.reply"))) void reply_page(u32 screen, u32 index, u32 id) {
    rh_stock_reply_main(screen, index, id);
    rh_add_row();
}
__attribute__((section(".text.entry.reply2"))) void reply_refresh(void) {
    rh_stock_reply_page();
    rh_add_row();
}
