#ifndef FIT3_APPDATA_H
#define FIT3_APPDATA_H
/* App data folders (docs/band-storage.md "App data folders"): each of our band apps keeps its own files in APPDATA_DIR/<app>. This header is generic and is never edited
   when an app is added: each app defines its own folder as APPDATA_DIR "/<app>" in its own header (Music: watch/musicdir.h MUSIC_DIR); this one holds only the root,
   the guards and appdata_ensure. The file service (PC and companion) cannot create folders, so the band app creates its folder itself, before its first write, with
   the firmware's mkdir_p (creates every missing directory of the path).
   Files the firmware itself reads (tiles.cfg, hub.ord, /user/hub, kbd.cfg, /user/sync/..., /user/ota) are not app data and stay where they are.

   Pure part (constants, guards): C99, no libc, host-tested in watch/tests/appdata_test.c.
   appdata_ensure is compiled when the includer defines AD_OPENDIR(path), AD_CLOSEDIR(h), AD_MKDIR_P(path) and AD_GUARD(), or includes ui.h first (the F macro): the band
   definitions below are then used. Every folder path must stay within the Storage manager's STM_PATH_MAX (59 characters, watch/stmfile.h) so it can be browsed. */

#define APPDATA_DIR "/user/appdata"

#define APPDATA_MKDIR_ADDR 0x2c1435e0u      /* mkdir_p(path) -> 0 ok, else error */
#define APPDATA_OPENDIR_ADDR 0x2c143428u    /* fs_opendir(path) -> handle >= 0, or a negative code (watch/fsprobe.h FP_OPENDIR) */
#define APPDATA_CLOSEDIR_ADDR 0x2c143530u   /* fs_closedir(handle) (watch/fsprobe.h FP_CLOSEDIR) */

#define APPDATA_EXISTS 0                    /* appdata_ensure results */
#define APPDATA_CREATED 1
#define APPDATA_NO_GUARD (-1)               /* a guard word did not match: nothing was called */
#define APPDATA_MK_FAIL (-2)                /* mkdir_p ran but the folder still does not open */

typedef unsigned int (*AppdataRead)(unsigned int aligned_addr);

/* Guard of mkdir_p alone (first two words of the stock AZA3 main image, read 2026-12-21 from build/watch-emulator-private/capability-stock-main.bin at 0x2c1435e0 - 0x2c080000).
   Shared with the Storage manager (watch/stmfile.h stm_mk_guard). */
static __attribute__((unused)) int appdata_mk_guard(AppdataRead rd) { return rd(APPDATA_MKDIR_ADDR) == 0x4b24b5f0u && rd(APPDATA_MKDIR_ADDR + 4u) == 0x681bb0a3u; }
/* Guard of everything appdata_ensure calls: mkdir_p, fs_opendir and fs_closedir (the latter two words as in watch/fsprobe.h fp_guard). */
static __attribute__((unused)) int appdata_guard(AppdataRead rd) {
    return appdata_mk_guard(rd) && rd(APPDATA_OPENDIR_ADDR) == 0x47f3e92du && rd(APPDATA_OPENDIR_ADDR + 4u) == 0xf7ff4607u &&
           rd(APPDATA_CLOSEDIR_ADDR) == 0xe92d23b4u && rd(APPDATA_CLOSEDIR_ADDR + 4u) == 0xfb9043f7u;
}

#if !defined(AD_OPENDIR) && defined(F)
#define AD_OPENDIR(p) F(APPDATA_OPENDIR_ADDR, int, (const char *))(p)
#define AD_CLOSEDIR(h) F(APPDATA_CLOSEDIR_ADDR, int, (int))(h)
#define AD_MKDIR_P(p) F(APPDATA_MKDIR_ADDR, int, (const char *))(p)
static __attribute__((unused)) unsigned int appdata_rd_word(unsigned int a) { return *(volatile unsigned int *)a; }
#define AD_GUARD() appdata_guard(appdata_rd_word)
#endif

#ifdef AD_OPENDIR
/* Makes sure the folder [dir] exists: fs_opendir first (no write when it already exists), mkdir_p only when it does not open, then opens it again to confirm.
   Returns APPDATA_EXISTS, APPDATA_CREATED, APPDATA_NO_GUARD or APPDATA_MK_FAIL. Cheap enough to call once per app start; never call it from a timer. */
static __attribute__((unused)) int appdata_ensure(const char *dir) {
    int h;
    if (!AD_GUARD()) return APPDATA_NO_GUARD;
    h = AD_OPENDIR(dir);
    if (h >= 0) { AD_CLOSEDIR(h); return APPDATA_EXISTS; }
    AD_MKDIR_P(dir);
    h = AD_OPENDIR(dir);
    if (h < 0) return APPDATA_MK_FAIL;
    AD_CLOSEDIR(h);
    return APPDATA_CREATED;
}
#endif
#endif
