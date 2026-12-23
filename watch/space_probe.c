/* Space probe (docs/space-probe.md, research docs/fi-space-research.md section 3): hub app "Space probe". storage screen.
   On open it checks the AZA3 guard words (spaceprobe.h, aligned word loads like watch/mappin.h). Only if they all match it reads the part-type byte 0x2010c9fc
   and calls the firmware's yaffs_freespace / yaffs_totalspace (0x2c29b792 / 0x2c29b858, long long in r0:r1, -1 = no such mount) for "/user" and "/nand".
   Those functions take the yaffs lock and read in-RAM counters only (no NAND I/O, fi-space-research.md). It does NOT call the firmware "remain space" functions
   0x2c29895c / 0x2c29897c (they query the NAND driver), sends no AT^/FI^ command, sends nothing and changes no setting. It also adds up the size of the installed
   band apps (/user/hub/aNN.f3x, read only), and shows: the apps' total, and a usage bar for /user and one for /nand (green, red above 90%).
   It writes ONE small fixed file, /user/space.txt (at most 128 bytes, rewritten whole and only when it changes; the Music engine thread also refreshes it, docs/space-probe.md "Background refresh"), so the companion can show the last read
   (band-storage.md "Storage budget"). On request of the companion it also deletes one file under /user (fs_unlink, stmfile.h stm_del_ok), creates /user/uploads (mkdir_p, own guard)
   and renames one file under /user to a path that does not exist (fs_rename, own guard); it also hashes (SHA-256) one file on request, sliced over many ticks (stmhash.h);
   a request already in /user/stm.req when the app opens is never executed (sp_create). On a guard mismatch it shows "unsupported firmware" and calls nothing. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include <string.h>
#include "ui.h"
/* The band has no libc: the SHA-256 job's memset/memcpy are these byte loops (volatile stops the compiler turning them back into calls). */
static void sp_fill(void *d, int v, unsigned n) { volatile unsigned char *p = (volatile unsigned char *)d; while (n--) *p++ = (unsigned char)v; }
static void sp_copy(void *d, const void *s, unsigned n) { volatile unsigned char *p = (volatile unsigned char *)d; const unsigned char *q = (const unsigned char *)s; while (n--) *p++ = *q++; }
#define memset(d, v, n) sp_fill((d), (v), (unsigned)(n))
#define memcpy(d, s, n) sp_copy((d), (s), (unsigned)(n))
#include "spaceprobe.h"

#include "spacefile.h"
#include "fsprobe.h"

#define stm_opendir(p) F(FP_OPENDIR, i32, (const char *))(p)
#define stm_closedir(h) F(FP_CLOSEDIR, i32, (i32))(h)
#define stm_readdir(h, e) F(FP_READDIR, i32, (i32, const u8 **))(h, e)
#define stm_stat(p, b) F(FP_STAT, i32, (const char *, void *))(p, b)
#define stm_dirsize(p) F(FP_DIRSIZE, fp_u64, (const char *))(p)
#define stm_unlink(p) F(FP_UNLINK, i32, (const char *))(p)
#define stm_mkdir_p(p) F(STM_MK_ADDR, i32, (const char *))(p)
#define stm_rename(a, b) F(STM_RENAME_ADDR, i32, (const char *, const char *))(a, b)
#define STM_UNLINK(p) stm_unlink(p)
#define STM_RENAME(a, b) stm_rename(a, b)
#define STM_MKDIR_P(p) stm_mkdir_p(p)
#define STM_OPENDIR(p) stm_opendir(p)
#define STM_READDIR(h, e) stm_readdir(h, e)
#define STM_CLOSEDIR(h) stm_closedir(h)
#define STM_STAT(p, b) stm_stat(p, b)
#define STM_DIRSIZE(p) stm_dirsize(p)
#include "stmfile.h"
#define STM_FOPEN(p) f_open(p, "r")
#define STM_FREAD(fd, b, n) f_read(fd, b, n)
#define STM_FCLOSE(fd) f_close(fd)
#define STM_NOW() lv_tick_get()
#include "stmhash.h"
#define STM_POLL_MS 400
#define STM_HASH_TICK_MS 10
#define keep_screen_on()           F(0x2c224f2c, void, (void))()
#define screen_off_disable(on)     F(0x2c224d60, void, (int))(on)   /* 1: the firmware never blanks the screen; the poll timer would otherwise stop with it (as in level.c) */

#define ALIGN_RIGHT 3     /* LVGL text align: auto 0, left 1, center 2, right 3 */
#define C_OK   0x4ea9     /* green, like the companion's usage bars */
#define C_FULL 0xf269     /* red */
#define BAR_X 8
#define BAR_W 240
#define BAR_H 16

typedef struct {
    lv_obj_t *title, *apps_k, *apps_v, *msg, *foot;
    lv_obj_t *name[2], *pct[2], *fill[2], *txt[2];
    char c[11][TXT_MAX];
    SpReport rep;
    char file[SP_FILE_MAX];
    u8 buf[512];
    lv_timer_t *timer, *htimer;   /* htimer: runs only while a HASH job does */
    fp_u32 hshown;
    int held;                /* screen_off_disable(1) taken; released in sp_destroy */
    int fw_ok;               /* both guards matched: the walker may call the firmware */
    fp_u32 last_seq, bad_seq;
    int mk_ok;               /* the mkdir_p guard matched: MKUP may call it */
    int mv_ok;               /* the fs_rename guard matched: MOVE may call it */
    unsigned bad_n, served;
    u8 req[STM_REQ2_SIZE + 4];
    StmWork work;
    StmHash hash;
} Probe;

static void sp_section(Probe *p, lv_obj_t *root, unsigned k, i32 y, const char *name) {
    mk_box(root, BAR_X, y + 30, BAR_W, BAR_H, 8, C_CARD);
    p->fill[k] = mk_box(root, BAR_X, y + 30, 0, BAR_H, 8, C_OK);
    p->name[k] = mk_text(root, BAR_X, y, 120, ROBOTO_MEDIUM(10), C_WHITE, ALIGN_LEFT, name);
    p->pct[k] = mk_text(root, 120, y, 128, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_RIGHT, "");
    p->txt[k] = mk_text(root, BAR_X, y + 54, 244, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, "");
}
static void sp_show_dev(Probe *p, unsigned k, const SpDev *d, int on) {
    char t[SP_LINE_MAX]; sp_u32 m = on ? sp_used_permille(d) : 0u; i32 w = (i32)(m * BAR_W / 1000u); u16 col = m > SP_FULL_PERMILLE ? C_FULL : C_OK;
    if (w > 0 && w < BAR_H) w = BAR_H;      /* a rounded bar needs at least its height */
    lv_obj_set_width(p->fill[k], w); set_bg_color(p->fill[k], col); set_text_color(p->pct[k], m > SP_FULL_PERMILLE ? C_FULL : C_MUTED);
    sp_used_text(t, t + SP_LINE_MAX - 1, d); set_txt(p->pct[k], p->c[3 + 3 * k], t);
    sp_free_text(t, t + SP_LINE_MAX - 1, d); set_txt(p->txt[k], p->c[4 + 3 * k], t);
}

static fp_u32 stm_rd_word(fp_u32 a) { return *(volatile fp_u32 *)a; }
static void stm_say(Probe *p, const StmReq *r, unsigned status) {
    char t[SP_LINE_MAX]; char *o = t; const char *q = r->op == STM_OP_SIZE ? "SIZE " : r->op == STM_OP_DELETE ? "DEL " : r->op == STM_OP_MKUP ? "MKDIR" : r->op == STM_OP_MKDIR ? "MKD " : r->op == STM_OP_MOVE ? "MOVE " : r->op == STM_OP_HASH ? "HASH " : "LIST ";
    while (*q) *o++ = *q++;
    if (r->op != STM_OP_MKUP) for (q = r->path; *q && o < t + SP_LINE_MAX - 6; ++q) *o++ = *q;
    if (status != STM_OK) { *o++ = ' '; *o++ = '!'; *o++ = (char)('0' + (status % 10u)); }
    *o = 0; set_txt(p->msg, p->c[9], t);
}
static void stm_put(Probe *p, unsigned n) {
    i32 fd = f_open(STM_RES_PATH, "w");
    if (fd < 0) return;
    f_write(fd, p->work.out, n); f_close(fd); ++p->served;
}
static void hash_tick(lv_timer_t *t) {
    Probe *p = (Probe *)timer_user_data(t); unsigned n; char tx[SP_LINE_MAX];
    keep_screen_on();
    n = stm_hash_step(&p->hash, &p->work);
    if (n) {
        set_txt(p->msg, p->c[9], p->work.out[8] == STM_OK ? "HASH ok" : "HASH failed");
        stm_put(p, n);
        lv_timer_del(p->htimer); p->htimer = 0;
    } else if (STM_NOW() - p->hshown >= 1000u) {
        p->hshown = STM_NOW();
        put(putn(put(tx, "HASH "), stm_hash_pct(&p->hash), 1), "%");
        set_txt(p->msg, p->c[9], tx);
    }
}
/* Polls the request file. The companion writes it in one go, so a read that fails the CRC may be a half-written file: it is answered BAD_REQ only when the same bad seq shows up on two polls in a row.
   The size comes from the magic (STQ1 76 bytes, STQ2 136); bytes past it are ignored, so a shorter request written over a longer one still parses if the file is not truncated. */
static void stm_tick(lv_timer_t *t) {
    Probe *p = (Probe *)timer_user_data(t); i32 fd, k; StmReq r; unsigned n;
    keep_screen_on();
    fd = f_open(STM_REQ_PATH, "r");
    if (fd < 0) return;
    k = f_read(fd, p->req, STM_REQ2_SIZE + 2); f_close(fd);
    n = k >= 4 ? stm_req_size(p->req) : 0u;
    if (n == 0u || k < (i32)n) { p->bad_n = 0; return; }
    if (stm_req_parse(p->req, n, &r)) {
        p->bad_n = 0;
        if (r.seq == p->last_seq) return;
        p->last_seq = r.seq;
        if (p->hash.live) n = stm_busy_reply(&r, &p->work);            /* a HASH job runs: nothing else is executed meanwhile */
        else if (r.op == STM_OP_HASH) {
            n = stm_hash_begin(&p->hash, &r, p->fw_ok, &p->work);
            if (n == 0u) { p->hshown = STM_NOW(); p->htimer = lv_timer_create(hash_tick, STM_HASH_TICK_MS, p); stm_say(p, &r, STM_OK); return; }
        } else n = stm_answer(&r, p->fw_ok, p->mk_ok, p->mv_ok, &p->work);
        stm_put(p, n); stm_say(p, &r, p->work.out[8]);
    } else if (p->req[0] == 'S' && p->req[1] == 'T' && p->req[2] == 'Q') {
        fp_u32 seq = stm_rd32(p->req + 4);
        if (seq == 0u || seq == p->last_seq) return;
        if (seq == p->bad_seq && ++p->bad_n >= 1u) { p->last_seq = seq; n = stm_answer_bad(seq, &p->work); stm_put(p, n); }
        else { p->bad_seq = seq; p->bad_n = 0; }
    }
}

static void *sp_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); char t[SP_LINE_MAX]; char tmp[SP_FILE_MAX];
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    p->title = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Storage manager");
    mk_box(root, 4, 44, 248, 70, 14, C_CARD);
    p->apps_k = mk_text(root, 14, 52, 228, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, "Custom apps");
    p->apps_v = mk_text(root, 14, 78, 228, FT_SMALL, C_WHITE, ALIGN_LEFT, "");
    sp_section(p, root, 0, 130, "User");
    sp_section(p, root, 1, 224, "NAND");
    p->msg = mk_text(root, 4, 300, 248, ROBOTO_MEDIUM(10), C_WARN, ALIGN_CENTER, "");
    p->foot = mk_text(root, 4, 330, 248, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, "");
    p->fw_ok = 0;
    sp_measure(&p->rep); sp_scan_apps(&p->rep, p->buf); sp_store(p->file, sp_file(&p->rep, p->file), tmp);   /* the file only changes when the numbers do */
    if (!p->rep.guard) {
        lv_obj_set_width(p->fill[0], 0); lv_obj_set_width(p->fill[1], 0);
        set_txt(p->msg, p->c[9], "unsupported firmware"); set_txt(p->apps_v, p->c[0], "-"); set_txt(p->pct[0], p->c[3], "n/a"); set_txt(p->pct[1], p->c[6], "n/a");
        set_txt(p->txt[0], p->c[4], "nothing was called"); set_txt(p->txt[1], p->c[7], "nothing was called");
        return p;
    }
    p->fw_ok = p->rep.guard && fp_guard(stm_rd_word);
    p->mk_ok = p->fw_ok && stm_mk_guard(stm_rd_word);
    p->mv_ok = p->fw_ok && stm_mv_guard(stm_rd_word);
    if (p->fw_ok) {   /* a request left in the file by an earlier session is never executed: only a seq written after this point is new */
        i32 fd = f_open(STM_REQ_PATH, "r");
        if (fd >= 0) { i32 k = f_read(fd, p->req, STM_REQ2_SIZE + 2); f_close(fd); if (k >= 8 && p->req[0] == 'S' && p->req[1] == 'T' && p->req[2] == 'Q') p->last_seq = stm_rd32(p->req + 4); }
    }
    if (p->fw_ok) { p->timer = lv_timer_create(stm_tick, STM_POLL_MS, p); p->held = 1; screen_off_disable(1); }
    set_txt(p->foot, p->c[10], p->fw_ok ? "Ready for the companion" : "Browse needs newer firmware");
    sp_apps_text(t, t + SP_LINE_MAX - 1, p->rep.apps_bytes, p->rep.apps_count); set_txt(p->apps_v, p->c[0], t);
    sp_show_dev(p, 0, &p->rep.user, p->rep.has_user != 0u);
    if (p->rep.has_user == 0u) { set_txt(p->pct[0], p->c[3], "same device"); set_txt(p->txt[0], p->c[4], "no separate /user"); }
    sp_show_dev(p, 1, &p->rep.nand, 1);
    return p;
}
static int sp_back(void *state) { (void)state; return 0; }
static void sp_destroy(void *state) { Probe *p = (Probe *)state; if (!p) return; if (p->held) { p->held = 0; screen_off_disable(0); } if (p->htimer) lv_timer_del(p->htimer); stm_hash_cancel(&p->hash); if (p->timer) lv_timer_del(p->timer); app_free(p); }
APP_EXPORT(space_probe, "Storage manager", 0, sp_create, sp_back, sp_destroy)
