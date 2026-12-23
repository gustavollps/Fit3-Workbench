/* Reserved seq probe (experiment, docs/ble-reserved-seq-probe.md): sends one short ASCII text through the firmware reply sender
   0x2c112f58(seq_id, text, len) with a RESERVED seq_id that no notice owns, to see whether a phone app listening on the band's
   BLE notify characteristic receives it (upstream claim, not verified here).

   Send FE   seq_id 0xFFFFFFFE, text "F3P:<nn>:FE"
   Send FD   seq_id 0xFFFFFFFD, text "F3P:<nn>:FD"
   <nn> is a counter 00..99 kept in the app's own memory (it restarts at 00 whenever the app opens); one tap = one call.
   The link check 0x2c0e6ef4 must be non-zero, else nothing is sent. No file is read or written, nothing polls, no worker stays. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "tile_app.h"
#include "control.h"
#include "transport.h"

#define SQ_GUARD_MS 800u          /* the opening tap lands on a button; also the minimum gap between two sends */
#define SQ_SEQ_FE 0xFFFFFFFEu
#define SQ_SEQ_FD 0xFFFFFFFDu

typedef struct {
    lv_obj_t *l[3], *btn[2];
    char c[3][TXT_MAX];
    hc_u32 n, t0;                 /* sends so far (the counter is n % 100), tick of the last accepted tap */
} SeqProbe;

static void sq_show(SeqProbe *p, const char *last, const char *result) {
    set_txt(p->l[1], p->c[1], last);
    set_txt(p->l[2], p->c[2], result);
}
static void sq_send(SeqProbe *p, hc_u32 seq, const char *tag) {
    char text[TXT_MAX], shown[TXT_MAX], *q;
    if (!nt_fw_linked()) { set_txt(p->l[2], p->c[2], "Phone not connected"); return; }
    q = put(text, "F3P:"); q = putn(q, p->n % 100u, 2); q = put(q, ":"); put(q, tag);
    nt_fw_send(seq, text, nt_len(text));
    ++p->n;
    q = put(shown, "last: "); put(q, text);
    sq_show(p, shown, "sent");
}
static void sq_click(lv_event_t *e) {
    SeqProbe *p = (SeqProbe *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e); hc_u32 now = lv_tick_get();
    if (lv_event_get_code(e) != EV_CLICKED || now - p->t0 < SQ_GUARD_MS) return;
    p->t0 = now;
    if (t == p->btn[0]) sq_send(p, SQ_SEQ_FE, "FE");
    else if (t == p->btn[1]) sq_send(p, SQ_SEQ_FD, "FD");
}
static void *sq_create(lv_obj_t *root) {
    SeqProbe *p = (SeqProbe *)app_malloc(sizeof(SeqProbe)); hc_u32 i;
    static const char *const names[2] = {"Send FE", "Send FD"};
    if (!p) return 0;
    fill8(p, 0, sizeof(SeqProbe)); root = tile_root(root);
    p->t0 = lv_tick_get();
    mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Reserved seq probe");
    for (i = 1; i < 3; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 34, 240, FT_SMALL, i == 2 ? C_SERVE : C_WHITE, ALIGN_LEFT, "-");
    for (i = 0; i < 2; ++i) p->btn[i] = mk_pill(root, 8 + (i32)i * 124, 210, 116, names[i], 0, sq_click, p);
    sq_show(p, "last: -", "ready");
    return p;
}
static int sq_back(void *state) { (void)state; return 0; }
static void sq_destroy(void *state) { SeqProbe *p = (SeqProbe *)state; if (!p) return; app_free(p); }
APP_EXPORT(seq_probe, "Reserved seq probe", 0, sq_create, sq_back, sq_destroy)
