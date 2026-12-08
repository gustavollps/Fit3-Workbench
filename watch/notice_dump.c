/* Notice dump (diagnostic, docs/notice-probe.md): scans the band's LIVE notice store, the one nt_scan reads for the Home controls and
   Map apps, and writes a compact text report to /user/noticedump.txt (read it with `scripts/band-install read /user/noticedump.txt`).
   The report format and the face-pin predicate are in noticedump.h (host-tested). Read only on the store side: it sends nothing.

   Opening the app scans once and writes the file. The screen shows the counts, whether the file was written, and one short line per
   record, 6 per page: tap Next for the next page, Scan to scan and write again.
   Files are written with the firmware's file API (f_open "w", f_write, f_close), the way map_probe writes /user/mapprobe.txt;
   the file is written in 1 KiB chunks and closed, and a failed open or short write shows "NOT SAVED" on the screen. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "tile_app.h"
#include "control.h"
#include "transport.h"
#include "noticedump.h"

#define ND_PATH "/user/noticedump.txt"
#define ND_PAGE 6u
#define ND_CHUNK 1024u

typedef struct {
    Transport tr;
    lv_obj_t *l[3], *row[ND_PAGE];
    char c[3][TXT_MAX], cr[ND_PAGE][TXT_MAX];
    NdDump d; NtScan sc;
    char lines[ND_LINES][ND_LINE_MAX];
    char buf[ND_BUF];
    unsigned page, saved, bytes;
} Dump;

static unsigned nd_save(const char *buf, unsigned n) {
    i32 fd = f_open(ND_PATH, "w"); unsigned off = 0;
    if (fd < 0) return 0;
    while (off < n) {
        unsigned k = n - off > ND_CHUNK ? ND_CHUNK : n - off;
        i32 r = f_write(fd, buf + off, k);
        if (r != (i32)k) { f_close(fd); return 0; }
        off += k;
    }
    f_close(fd);
    return 1;
}
static void nd_show(Dump *p) {
    char b[TXT_MAX], *q; unsigned i, pages = (p->d.nlines + ND_PAGE - 1u) / ND_PAGE;
    if (!pages) pages = 1;
    if (p->page >= pages) p->page = 0;
    q = put(b, "g"); q = putn(q, p->d.started ? p->d.g + 1u : 0u, 1); q = put(q, " n"); q = putn(q, p->d.recs, 1);
    q = put(q, " ours"); q = putn(q, p->sc.ours, 1); q = put(q, " pin"); putn(q, p->d.pins, 1);
    set_txt(p->l[1], p->c[1], b);
    if (!p->saved) put(b, "NOT SAVED");
    else if (p->d.dropped) { q = put(b, "saved, "); q = putn(q, p->d.dropped, 1); put(q, " cut"); }
    else { q = put(b, "saved "); q = putn(q, p->bytes, 1); put(q, " B"); }
    set_txt(p->l[2], p->c[2], b);
    for (i = 0; i < ND_PAGE; ++i) {
        unsigned k = p->page * ND_PAGE + i;
        set_txt(p->row[i], p->cr[i], k < p->d.nlines ? p->lines[k] : (k == 0 ? "(no notices)" : ""));
    }
}
static void nd_run(Dump *p) {
    NtStore st; unsigned n;
    nd_init(&p->d, p->buf, ND_BUF); p->d.lines = p->lines;
    transport_store(&st);
    nt_scan(&st, p->tr.rec, &p->sc, nd_visit, &p->d);
    n = nd_finish(&p->d, &p->sc);
    p->bytes = n; p->saved = nd_save(p->buf, n);
    p->page = 0;
}
static void nd_click(lv_event_t *e) {
    Dump *p = (Dump *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    ++p->page; nd_show(p);
}
static void nd_scan_click(lv_event_t *e) {
    Dump *p = (Dump *)lv_event_get_user_data(e);
    if (lv_event_get_code(e) != EV_CLICKED) return;
    nd_run(p); nd_show(p);
}
static void *nd_create(lv_obj_t *root) {
    Dump *p = (Dump *)app_malloc(sizeof(Dump)); unsigned i;
    if (!p) return 0;
    fill8(p, 0, sizeof(Dump)); root = tile_root(root);
    if (!transport_open(&p->tr)) { app_free(p); return 0; }
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Notice dump");
    for (i = 1; i < 3; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 30, 240, FT_SMALL, i == 2 ? C_SERVE : C_WHITE, ALIGN_LEFT, "-");
    for (i = 0; i < ND_PAGE; ++i) p->row[i] = mk_text(root, 6, 100 + (i32)i * 24, 250, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, "");
    mk_pill(root, 8, 262, 116, "Scan", 0, nd_scan_click, p);
    mk_pill(root, 132, 262, 116, "Next", 0, nd_click, p);
    nd_run(p); nd_show(p);
    return p;
}
static int nd_back(void *state) { (void)state; return 0; }
static void nd_destroy(void *state) { Dump *p = (Dump *)state; if (!p) return; transport_close(&p->tr); app_free(p); }
APP_EXPORT(notice_dump, "Notice dump", 0, nd_create, nd_back, nd_destroy)
