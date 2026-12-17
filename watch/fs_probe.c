/* FS probe (docs/fs-probe.md): hub app "FS probe", test kind. Validates fs_opendir / fs_readdir / fs_closedir / fs_stat / fs_dir_size / fs_unlink on the band.
   Checks the AZA3 guard words first (fsprobe.h); on a mismatch it shows "unsupported firmware" and calls nothing.
   Phase A is read-only: lists /user/hub, stats its entries, compares fs_dir_size with its own sum, checks the closed-handle codes.
   Phase B writes ONE scratch file /user/fsprobe.tmp (16 bytes), checks it appears in a /user listing, unlinks it and checks it is gone (twice).
   That path is the only one ever passed to fs_unlink. Result file /user/fsprobe.txt (at most FP_FILE_MAX bytes, rewritten whole, three times per run).
   No AT^/FI^ command, no fs_remove_tree. Read it with `scripts/band-install read /user/fsprobe.txt`. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "fsprobe.h"

#define fp_opendir(p) F(FP_OPENDIR, i32, (const char *))(p)
#define fp_closedir(h) F(FP_CLOSEDIR, i32, (i32))(h)
#define fp_readdir(h, e) F(FP_READDIR, i32, (i32, const u8 **))(h, e)
#define fp_unlink(p) F(FP_UNLINK, i32, (const char *))(p)
#define fp_stat(p, b) F(FP_STAT, i32, (const char *, void *))(p, b)
#define fp_dirsize(p) F(FP_DIRSIZE, fp_u64, (const char *))(p)

typedef struct {
    lv_obj_t *l[6];
    char c[6][TXT_MAX];
    FpRun run;
    char names[FP_NAMES_MAX * (FP_NAME_MAX + 2) + 4];
    char ents[2 * (FP_ENT_BYTES * 2 + 1) + 2];
    char file[FP_FILE_MAX];
    u32 st[40];
    u8 buf[32];
    unsigned saved;
} Probe;

static fp_u32 fp_rd_word(fp_u32 a) { return *(volatile fp_u32 *)a; }
static int fp_same(const u8 *n, const char *s) { while (*s) if (*n++ != (u8)*s++) return 0; return *n == 0; }
static int fp_is_dots(const u8 *n) { return fp_same(n, ".") || fp_same(n, ".."); }

static unsigned fp_save(Probe *p, int phase_b) {
    unsigned n = fp_file(p->file, FP_FILE_MAX, &p->run, p->names, p->ents, phase_b); i32 fd;
    if (n == 0u) return 0;
    fd = f_open(FP_FILE_PATH, "w");
    if (fd < 0) return 0;
    if (f_write(fd, p->file, n) != (i32)n) { f_close(fd); return 0; }
    f_close(fd); return 1;
}

/* One readdir pass over [dir]. With [want] set: returns 1 when an entry has that name. With [rec] set: also fills the Phase A record. */
static int fp_scan(Probe *p, const char *dir, const char *want, int rec) {
    FpRun *r = &p->run; i32 h = fp_opendir(dir); int found = 0; unsigned n = 0, stored = 0; FpBuf nb, eb;
    if (rec) { r->od = h; fp_init(&nb, p->names, sizeof p->names); fp_init(&eb, p->ents, sizeof p->ents); }
    if (h < 0) return 0;
    for (; n < FP_SCAN_MAX; ++n) {
        const u8 *e = 0, *raw; i32 k = fp_readdir(h, &e);
        if (k != 0 || !e) { if (rec) { r->rd_end = k; r->rd_end_ent = e != 0; } break; }
        raw = e; e += 0xb;
        if (want && fp_same(e, want)) found = 1;
        if (!rec) continue;
        r->rd_n++;
        if (stored < FP_NAMES_MAX) { if (stored) fp_ch(&nb, ','); fp_name(&nb, e); stored++; }
        if (r->rd_n <= 2) { unsigned i; if (r->rd_n > 1) fp_ch(&eb, ','); for (i = 0; i < FP_ENT_BYTES; ++i) fp_hex(&eb, raw[i], 2); }
        if (!fp_is_dots(e)) {
            char path[32]; char *o = put(path, FP_DIR "/"); unsigned i;
            for (i = 0; e[i] && i < 12u; ++i) *o++ = (char)e[i];
            *o = 0;
            fill8(p->st, 0, sizeof p->st);
            if ((fp_stat(path, p->st) & 0xff) == 0) {
                r->own_files++; r->own_lo += p->st[0x20 / 4];
                if (r->own_files == 1u) { r->st_first_ret = 0; r->st_first_mode = p->st[8 / 4]; }
            }
        }
    }
    if (rec) { fp_end(&nb); fp_end(&eb); r->cd = fp_closedir(h); r->cd_again = fp_closedir(h); { const u8 *e = 0; r->rd_stale = fp_readdir(h, &e); } }
    else fp_closedir(h);
    return found;
}

static int fp_exists(void) { i32 fd = f_open(FP_TMP, "r"); if (fd < 0) return 0; f_close(fd); return 1; }

static void fp_cycle(Probe *p, unsigned i) {
    FpRun *r = &p->run; FpCycle *c = &r->c[i]; i32 fd; i32 k; fp_u32 sz = 0;
    fd = f_open(FP_TMP, "w"); c->created = fd >= 0;
    if (fd >= 0) { c->wrote = f_write(fd, FP_TMP_DATA, FP_TMP_LEN); f_close(fd); }
    fd = f_open(FP_TMP, "r");
    if (fd >= 0) { while ((k = f_read(fd, p->buf, sizeof p->buf)) > 0) sz += (fp_u32)k; f_close(fd); c->size = (int)sz; } else c->size = -1;
    fill8(p->st, 0, sizeof p->st);
    c->st_ret = fp_stat(FP_TMP, p->st); c->st_mode = p->st[8 / 4]; c->st_size = p->st[0x20 / 4];
    c->in_before = fp_scan(p, FP_ROOT, "fsprobe.tmp", 0);
    c->ul_ret = fp_unlink(FP_TMP);
    fd = f_open(FP_TMP, "r"); c->open_after = fd; if (fd >= 0) f_close(fd);
    fill8(p->st, 0, sizeof p->st);
    c->st_after = fp_stat(FP_TMP, p->st);
    c->in_after = fp_scan(p, FP_ROOT, "fsprobe.tmp", 0);
    c->done = 1;
}

static void fp_show(Probe *p) {
    const FpRun *r = &p->run; char b[TXT_MAX], *q;
    if (!r->guard) { set_txt(p->l[1], p->c[1], "unsupported firmware"); set_txt(p->l[2], p->c[2], "nothing was called"); return; }
    q = put(b, "dir "); *q++ = fp_v_dir(r); q = put(q, " stat "); *q++ = fp_v_stat(r); *q = 0; set_txt(p->l[1], p->c[1], b);
    q = put(b, "dsize "); *q++ = fp_v_dirsize(r); q = put(q, " unlink "); *q++ = fp_v_unlink(r); *q = 0; set_txt(p->l[2], p->c[2], b);
    q = put(b, "n "); q = putn(q, (u32)r->rd_n, 1); q = put(q, " own "); putn(q, r->own_lo, 1); set_txt(p->l[3], p->c[3], b);
    q = put(b, "ds "); putn(q, r->ds_lo, 1); set_txt(p->l[4], p->c[4], b);
    set_txt(p->l[5], p->c[5], p->saved ? "file saved" : "NOT SAVED");
}

static void *fp_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); FpRun *r; unsigned i;
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    p->l[0] = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "FS probe");
    for (i = 1; i < 6; ++i) p->l[i] = mk_text(root, 8, 6 + (i32)i * 40, 240, FT_SMALL, C_WHITE, ALIGN_LEFT, "-");
    r = &p->run;
    r->guard = fp_guard(fp_rd_word);
    if (r->guard) {
        fp_u64 ds; i32 h; fill8(p->st, 0, sizeof p->st);
        fp_scan(p, FP_DIR, 0, 1);
        h = fp_opendir(FP_NONE); r->od_missing = h; if (h >= 0) fp_closedir(h);
        r->st_none = fp_stat(FP_NONE, p->st);
        ds = fp_dirsize(FP_DIR); r->ds_lo = (fp_u32)ds; r->ds_hi = (fp_u32)(ds >> 32); r->ds_done = 1;
        r->pre_exists = fp_exists();
        r->ul_none = r->pre_exists ? -99 : fp_unlink(FP_TMP);
        fp_save(p, 0);
        fp_save(p, 1);   /* marks "phase B begin": c1 started, so a reset mid-cycle leaves a trace */
        fp_cycle(p, 0); fp_save(p, 1);
        fp_cycle(p, 1);
        p->saved = fp_save(p, 1);
    }
    fp_show(p);
    return p;
}
static int fp_back(void *state) { (void)state; return 0; }
static void fp_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(fs_probe, "FS probe", 0, fp_create, fp_back, fp_destroy)
