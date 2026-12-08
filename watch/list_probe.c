/* List probe (diagnostic): hub app "ListProbe". READ-ONLY.
   Reads the stock firmware's swipe-up app list order: KV record 0x520 (16 bytes; R[0] count, R[1+key] = 0-based position of key 1..14, 0xff = hidden)
   with the firmware's own KV read function FUN_2c0ea3c8(id, buf, 0x10, 0) (the one every stock reader uses; it copies the cached record into our buffer).
   It does NOT call FUN_2c0e3d9c / FUN_2c0e3c6c (they write the normalized record back), FUN_2c0e3c0c (the writer) or any KV write. The order shown is computed
   here from the raw bytes (keys by position, ties by key number), without the stock capability tweaks of FUN_2c0e3c6c (keys 10 and 11 defaults/hiding).
   Writes /user/applist.txt (text, below), shows it on screen. Read it with `scripts/band-install read /user/applist.txt`.

   File:  LP1\nraw=<32 hex digits>\ncount=<R[0]>\norder=<keys by position, comma separated>\nhidden=<keys with 0xff or >= 15>\nEND\n */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"

#define LP_PATH "/user/applist.txt"
#define LP_KV 0x520u
#define LP_LEN 16u
#define kv_read(id, buf, n) F(0x2c0ea3c8, void, (u32, void *, u32, u32))(id, buf, n, 0)

typedef struct {
    lv_obj_t *l[6];
    char c[6][TXT_MAX];
    u8 raw[LP_LEN];
    char out[160];
    unsigned saved, bytes;
} Probe;

static char *lp_hex(char *b, u8 v) { static const char d[] = "0123456789abcdef"; *b++ = d[v >> 4]; *b++ = d[v & 15]; *b = 0; return b; }
static char *lp_list(char *b, const u8 *r, int hidden) {
    unsigned pos, key, n = 0;
    if (!hidden) {
        for (pos = 0; pos < 15; ++pos)
            for (key = 1; key <= 14; ++key)
                if (r[1 + key] == pos) { if (n++) b = put(b, ","); b = putn(b, key, 1); }
    } else {
        for (key = 1; key <= 14; ++key)
            if (r[1 + key] >= 15) { if (n++) b = put(b, ","); b = putn(b, key, 1); }
    }
    if (!n) b = put(b, "-");
    return b;
}
static unsigned lp_save(const char *buf, unsigned n) {
    i32 fd = f_open(LP_PATH, "w");
    if (fd < 0) return 0;
    if (f_write(fd, buf, n) != (i32)n) { f_close(fd); return 0; }
    f_close(fd); return 1;
}
static void lp_show(Probe *p) {
    char b[TXT_MAX], *q; unsigned i;
    q = b; for (i = 0; i < 8; ++i) q = lp_hex(q, p->raw[i]);
    set_txt(p->l[1], p->c[1], b);
    q = b; for (i = 8; i < 16; ++i) q = lp_hex(q, p->raw[i]);
    set_txt(p->l[2], p->c[2], b);
    q = put(b, "count "); putn(q, p->raw[0], 1); set_txt(p->l[3], p->c[3], b);
    q = put(b, "o "); lp_list(q, p->raw, 0); set_txt(p->l[4], p->c[4], b);
    set_txt(p->l[5], p->c[5], p->saved ? "saved" : "NOT SAVED");
}
static void *lp_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); unsigned i; char *q;
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "ListProbe");
    for (i = 1; i < 6; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 40, 240, FT_SMALL, C_WHITE, ALIGN_LEFT, "-");
    kv_read(LP_KV, p->raw, LP_LEN);
    q = put(p->out, "LP1\nraw=");
    for (i = 0; i < LP_LEN; ++i) q = lp_hex(q, p->raw[i]);
    q = put(q, "\ncount="); q = putn(q, p->raw[0], 1);
    q = put(q, "\norder="); q = lp_list(q, p->raw, 0);
    q = put(q, "\nhidden="); q = lp_list(q, p->raw, 1);
    q = put(q, "\nEND\n");
    p->bytes = (unsigned)(q - p->out);
    p->saved = lp_save(p->out, p->bytes);
    lp_show(p);
    return p;
}
static int lp_back(void *state) { (void)state; return 0; }
static void lp_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(list_probe, "ListProbe", 0, lp_create, lp_back, lp_destroy)
