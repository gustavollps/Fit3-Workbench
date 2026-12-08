/* Notice probe (experiment, docs/band-data-paths.md section 10): sends the companion's safe PING quick reply with a
   chosen seq_id, to find out how long Wearable honours an id (after a repost, after the phone cancelled the notice).
   Never sends anything but "PING"; the PING notice is the companion's separate non-actuating test (nt_is_probe).

   NEW   rescans the band's store and replies to the newest PING notice
   MEM   replies with the id remembered earlier (taken at open when none is saved, and by SAVE), even if the
         band no longer lists that notice
   OLD   replies to the oldest PING notice still listed
   SAVE  remembers the newest id now (kept in /user/probe.seq, 4 bytes)
   The phone side logs every receipt (SafePing probe, scripts/probe-notice). */
/* the shared headers carry helpers this probe does not use */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "tile_app.h"
#include "control.h"
#include "transport.h"

#define PR_MAX 8
#define PR_SEQ_PATH "/user/probe.seq"
#define PR_GUARD_MS 800u

typedef struct { hc_u32 seq[PR_MAX]; hc_u32 n; } PrList;
static void pr_visit(void *v, const hc_u8 *rec) {
    PrList *l = (PrList *)v;
    if (nt_is_ours(rec) && nt_is_probe(rec) && l->n < PR_MAX) l->seq[l->n++] = nt_seq(rec);
}

typedef struct {
    Transport tr;
    lv_obj_t *l[6], *btn[4];
    char c[6][TXT_MAX];
    hc_u32 mem, newest, oldest, found, sent, t0;
    NtScan scan;
} Probe;

static void pr_scan(Probe *p) {
    PrList list; NtStore st; hc_u32 i;
    list.n = 0; transport_store(&st);
    nt_scan(&st, p->tr.rec, &p->scan, pr_visit, &list);
    p->found = list.n;
    if (!list.n) { p->newest = p->oldest = 0; return; }
    p->newest = p->oldest = list.seq[0];
    for (i = 1; i < list.n; ++i) {
        if (nt_after(list.seq[i], p->newest)) p->newest = list.seq[i];
        if (nt_after(p->oldest, list.seq[i])) p->oldest = list.seq[i];
    }
}
static void pr_show(Probe *p, const char *result) {
    char b[TXT_MAX], *q;
    q = put(b, "new "); q = p->found ? putn(q, p->newest, 1) : put(q, "-"); q = put(q, " n"); putn(q, p->found, 1); set_txt(p->l[1], p->c[1], b);
    q = put(b, "mem "); if (p->mem) putn(q, p->mem, 1); else put(q, "-"); set_txt(p->l[2], p->c[2], b);
    q = put(b, "old "); if (p->found) putn(q, p->oldest, 1); else put(q, "-"); set_txt(p->l[3], p->c[3], b);
    nt_diag(&p->scan, b); set_txt(p->l[4], p->c[4], b);
    set_txt(p->l[5], p->c[5], result);
}
static void pr_send(Probe *p, const char *which, hc_u32 seq) {
    char b[TXT_MAX], *q;
    if (!seq) { pr_show(p, "no id"); return; }
    if (!nt_fw_linked()) { pr_show(p, "No phone"); return; }
    nt_fw_send(seq, "PING", 4);
    ++p->sent;
    q = put(b, "#"); q = putn(q, p->sent, 1); q = put(q, " "); q = put(q, which); q = put(q, " "); putn(q, seq, 1);
    pr_show(p, b);
}
static void pr_click(lv_event_t *e) {
    Probe *p = (Probe *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e);
    if (lv_event_get_code(e) != EV_CLICKED || lv_tick_get() - p->t0 < PR_GUARD_MS) return;   /* the hub icon tap lands here */
    pr_scan(p);
    if (t == p->btn[0]) pr_send(p, "NEW", p->newest);
    else if (t == p->btn[1]) pr_send(p, "MEM", p->mem);
    else if (t == p->btn[2]) pr_send(p, "OLD", p->oldest);
    else if (t == p->btn[3]) { p->mem = p->newest; if (p->mem) blob_save(PR_SEQ_PATH, &p->mem, 4); pr_show(p, p->mem ? "saved" : "nothing to save"); }
}
static void *pr_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); hc_u32 i;
    static const char *const names[4] = {"NEW", "MEM", "OLD", "SAVE"};
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe)); root = tile_root(root);
    if (!transport_open(&p->tr)) { app_free(p); return 0; }
    p->t0 = lv_tick_get();
    mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Notice probe");
    for (i = 1; i < 6; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 34, 240, FT_SMALL, i == 5 ? C_SERVE : C_WHITE, ALIGN_LEFT, "-");
    for (i = 0; i < 4; ++i) p->btn[i] = mk_pill(root, 8 + (i32)(i % 2) * 124, 210 + (i32)(i / 2) * 62, 116, names[i], 0, pr_click, p);
    if (!blob_load(PR_SEQ_PATH, &p->mem, 4)) p->mem = 0;
    pr_scan(p);
    if (!p->mem && p->found) { p->mem = p->newest; blob_save(PR_SEQ_PATH, &p->mem, 4); }
    pr_show(p, "ready");
    return p;
}
static int pr_back(void *state) { (void)state; return 0; }
static void pr_destroy(void *state) { Probe *p = (Probe *)state; if (!p) return; transport_close(&p->tr); app_free(p); }
APP_EXPORT(notice_probe, "Notice probe", 0, pr_create, pr_back, pr_destroy)
