/* reply_app.h: what a keyboard app needs to send a typed reply from the stock Reply page (watch/reply_host.c). No dependency on ui.h, so the host test includes it alone.
 *
 * The glue opens the keyboard .f3x selected by /user/kbd.cfg (kbd_config.h) in its own window and, before calling create(root), stores a pointer to a ReplyCtx in the screen's
 * user_data (+0x10, as tile_app.h's TILE_HOST_MARK). The app finds it with reply_ctx(root) in create(); 0 means it was opened from the Hub, a tile or anything else.
 * reply_submit(ctx, text, len) hands the text to the glue, which checks it (1..max_len bytes, well-formed UTF-8, no NUL byte) and the phone link, sends it with the notification's own
 * seq_id (the app never sees it) through the firmware reply sender, shows "Sent" or the reason, and leaves the window after a successful send. The ctx stays valid until the app's
 * destroy() returns; after a successful send further submits are refused (REPLY_E_BUSY). */
#ifndef REPLY_APP_H
#define REPLY_APP_H
#define REPLY_CTX_MAGIC 0x3152424bu             /* "KBR1" little endian */
#define REPLY_ABI 1                             /* the layout of ReplyCtx; the app accepts exactly this version */
#define REPLY_MAX_LEN 100                       /* bytes of UTF-8: the stock reply buffer is about 100 (toolkit kbd.c KB_MAX) */
#define REPLY_OK 0
#define REPLY_E_TEXT (-1)                       /* empty, too long, not UTF-8 or a NUL byte */
#define REPLY_E_LINK (-2)                       /* phone not connected: nothing was sent, the app may submit again */
#define REPLY_E_BUSY (-3)                       /* already sent, or a message is on screen */
#define REPLY_E_NOCTX (-4)                      /* not opened from the Reply page */

typedef struct ReplyCtx ReplyCtx;
struct ReplyCtx {
    unsigned magic;                             /* REPLY_CTX_MAGIC */
    unsigned short abi, max_len;                /* REPLY_ABI, REPLY_MAX_LEN */
    int (*submit)(ReplyCtx *ctx, const char *text, unsigned len);
};

static __attribute__((unused)) int reply_ctx_ok(const ReplyCtx *c) { return c && c->magic == REPLY_CTX_MAGIC && c->abi == REPLY_ABI && c->submit; }
/* the ReplyCtx of the screen `root` (the object create() got), or 0. Only an aligned RAM address is read (a tile stores the plain marker TILE_HOST_MARK there, the Hub its Win block) */
static __attribute__((unused)) ReplyCtx *reply_ctx(void *root) {
    __UINTPTR_TYPE__ p = *(__UINTPTR_TYPE__ *)((unsigned char *)root + 0x10);
    if (p < 0x20000000u || p >= 0x40000000u || (p & 3)) return 0;
    return reply_ctx_ok((const ReplyCtx *)p) ? (ReplyCtx *)p : 0;
}
static __attribute__((unused)) int reply_submit(ReplyCtx *c, const char *text, unsigned len) { return reply_ctx_ok(c) ? c->submit(c, text, len) : REPLY_E_NOCTX; }

/* 1 when `s` (n bytes) may be sent: 1..max bytes of well-formed UTF-8 (no overlong form, no surrogate, at most U+10FFFF) without a NUL byte. The glue applies it; an app may too. */
static __attribute__((unused)) int reply_text_ok(const char *s, unsigned n, unsigned max) {
    const unsigned char *p = (const unsigned char *)s; unsigned i = 0, k, c, need;
    if (!s || !n || n > max) return 0;
    while (i < n) {
        c = p[i];
        if (c == 0) return 0;
        if (c < 0x80) { i++; continue; }
        if (c >= 0xc2 && c <= 0xdf) need = 1; else if (c >= 0xe0 && c <= 0xef) need = 2; else if (c >= 0xf0 && c <= 0xf4) need = 3; else return 0;
        if (n - i - 1 < need) return 0;
        c &= 0x3f >> need;
        for (k = 1; k <= need; k++) { if ((p[i + k] & 0xc0) != 0x80) return 0; c = c << 6 | (p[i + k] & 0x3f); }
        if ((need == 2 && (c < 0x800 || (c >= 0xd800 && c <= 0xdfff))) || (need == 3 && (c < 0x10000 || c > 0x10ffff))) return 0;
        i += need + 1;
    }
    return 1;
}
#endif
