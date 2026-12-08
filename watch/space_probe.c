/* Space probe (docs/space-probe.md, research docs/fi-space-research.md section 3): hub app "Space probe". READ-ONLY storage screen.
   On open it checks the AZA3 guard words (spaceprobe.h, aligned word loads like watch/mappin.h). Only if they all match it reads the part-type byte 0x2010c9fc
   and calls the firmware's yaffs_freespace / yaffs_totalspace (0x2c29b792 / 0x2c29b858, long long in r0:r1, -1 = no such mount) for "/user" and "/nand".
   Those functions take the yaffs lock and read in-RAM counters only (no NAND I/O, fi-space-research.md). It does NOT call the firmware "remain space" functions
   0x2c29895c / 0x2c29897c (they query the NAND driver), sends no AT^/FI^ command, sends nothing and changes no setting. It also adds up the size of the installed
   band apps (/user/hub/aNN.f3x, read only), and shows: the apps' total, and a usage bar for /user and one for /nand (green, red above 90%).
   It writes ONE small fixed file, /user/space.txt (at most 128 bytes, rewritten whole and only when it changes; the Music engine thread also refreshes it, docs/space-probe.md "Background refresh"), so the companion can show the last read
   (band-storage.md "Storage budget"). On a guard mismatch it shows "unsupported firmware" and calls nothing. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "ui.h"
#include "spaceprobe.h"

#include "spacefile.h"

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

static void *sp_create(lv_obj_t *root) {
    Probe *p = (Probe *)app_malloc(sizeof(Probe)); char t[SP_LINE_MAX]; char tmp[SP_FILE_MAX];
    if (!p) return 0;
    fill8(p, 0, sizeof(Probe));
    p->title = mk_text(root, 0, 6, 256, FT_SMALL, C_WHITE, ALIGN_CENTER, "Storage");
    mk_box(root, 4, 44, 248, 70, 14, C_CARD);
    p->apps_k = mk_text(root, 14, 52, 228, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_LEFT, "Custom apps");
    p->apps_v = mk_text(root, 14, 78, 228, FT_SMALL, C_WHITE, ALIGN_LEFT, "");
    sp_section(p, root, 0, 130, "User");
    sp_section(p, root, 1, 224, "NAND");
    p->msg = mk_text(root, 4, 300, 248, ROBOTO_MEDIUM(10), C_WARN, ALIGN_CENTER, "");
    p->foot = mk_text(root, 4, 330, 248, ROBOTO_MEDIUM(10), C_MUTED, ALIGN_CENTER, "Saved for the companion");
    sp_measure(&p->rep); sp_scan_apps(&p->rep, p->buf); sp_store(p->file, sp_file(&p->rep, p->file), tmp);   /* the file only changes when the numbers do */
    if (!p->rep.guard) {
        lv_obj_set_width(p->fill[0], 0); lv_obj_set_width(p->fill[1], 0);
        set_txt(p->msg, p->c[9], "unsupported firmware"); set_txt(p->apps_v, p->c[0], "-"); set_txt(p->pct[0], p->c[3], "n/a"); set_txt(p->pct[1], p->c[6], "n/a");
        set_txt(p->txt[0], p->c[4], "nothing was called"); set_txt(p->txt[1], p->c[7], "nothing was called");
        return p;
    }
    sp_apps_text(t, t + SP_LINE_MAX - 1, p->rep.apps_bytes, p->rep.apps_count); set_txt(p->apps_v, p->c[0], t);
    sp_show_dev(p, 0, &p->rep.user, p->rep.has_user != 0u);
    if (p->rep.has_user == 0u) { set_txt(p->pct[0], p->c[3], "same device"); set_txt(p->txt[0], p->c[4], "no separate /user"); }
    sp_show_dev(p, 1, &p->rep.nand, 1);
    return p;
}
static int sp_back(void *state) { (void)state; return 0; }
static void sp_destroy(void *state) { if (state) app_free(state); }
APP_EXPORT(space_probe, "Space probe", 0, sp_create, sp_back, sp_destroy)
