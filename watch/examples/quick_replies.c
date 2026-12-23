/* Quick replies: an example keyboard for the "Write reply" row, written for docs/keyboard-app-guide.md. Not in the catalogue and not bundled in the companion.
 * Four fixed phrases; tapping one sends it as the notification's reply through reply_submit() (watch/reply_app.h). Opened from the Hub it only says how to use it.
 * Build: scripts/dev python3 -I watch/f3x_builder.py watch/examples/quick_replies.c build/examples/quick_replies.f3x (then --check on the output).
 * SPDX-License-Identifier: Apache-2.0 */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "../reply_app.h"

#define QR_GUARD_MS 800u                    /* the tap that opened the window can release on a button (watch/README.md, Conventions) */
static const char *const QR_TEXT[] = { "OK", "On my way", "Call you later", "Thanks!" };
#define QR_N (sizeof QR_TEXT / sizeof QR_TEXT[0])

typedef struct { ReplyCtx *ctx; lv_obj_t *status; char status_c[TXT_MAX]; u32 t0; u8 pick[QR_N]; } QuickReplies;

static void qr_click(lv_event_t *e) {
    u8 *pick = (u8 *)lv_event_get_user_data(e);
    QuickReplies *q = (QuickReplies *)(pick - *pick - __builtin_offsetof(QuickReplies, pick));  /* user data: the button's index byte in the state */
    const char *t = QR_TEXT[*pick]; u32 n = 0; int r;
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - q->t0 < QR_GUARD_MS) return;
    while (t[n]) n++;
    r = reply_submit(q->ctx, t, n);                                     /* the glue checks the text and the link, sends, shows "Sent" and closes the window */
    set_txt(q->status, q->status_c, r == REPLY_OK ? "Sending..." : r == REPLY_E_LINK ? "No phone link, try again" : r == REPLY_E_BUSY ? "Already sent" : "Not sent");
}
static void *qr_create(lv_obj_t *root) {
    QuickReplies *q = (QuickReplies *)app_malloc(sizeof(QuickReplies)); u32 i;
    if (!q) return 0;
    fill8(q, 0, sizeof(QuickReplies));
    q->ctx = reply_ctx(root);                                           /* the screen create() got carries the ctx in its user data; 0 from the Hub */
    q->t0 = lv_tick_get();
    mk_text(root, 0, 16, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Quick replies");
    if (!q->ctx) { mk_text(root, 14, 110, 228, FT_SMALL, C_MUTED, ALIGN_CENTER, "Open from a notification"); return q; }
    for (i = 0; i < QR_N; i++) { q->pick[i] = (u8)i; mk_pill(root, 28, 56 + 60 * (i32)i, 200, QR_TEXT[i], 0, qr_click, &q->pick[i]); }
    q->status = mk_text(root, 14, 300, 228, FT_SMALL, C_MUTED, ALIGN_CENTER, "");
    return q;
}
static int qr_back(void *state) { (void)state; return 0; }             /* nothing to close: a right swipe leaves without sending */
static void qr_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(quick_replies, "Quick replies", 0, qr_create, qr_back, qr_destroy)
