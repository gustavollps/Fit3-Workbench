#ifndef FIT3_SPACEFILE_H
#define FIT3_SPACEFILE_H
/* spacefile.h: measure the band's free space and keep /user/space.txt current (docs/space-probe.md). Include after ui.h and spaceprobe.h.
   Used by the Space probe, so the file is refreshed whenever it opens, and by the resident Music engine thread (music_app.c eng_space, docs/space-probe.md "Background refresh"). Calls the firmware only when the AZA3 guard words match (spaceprobe.h),
   reads in-RAM counters only (no NAND I/O), sends nothing, and rewrites the file ONLY when its content would change (NAND wear; the file is one fixed 128-byte path). */
#define sp_fs_free(p)  F(SP_FS_FREE, sp_i64, (const char *))(p)
#define sp_fs_total(p) F(SP_FS_TOTAL, sp_i64, (const char *))(p)

H sp_u32 sp_rd_word(sp_u32 a) { return *(volatile sp_u32 *)a; }

/* Fills [r] (guard, part byte, both devices); with a failed guard nothing is called and every size stays -1. */
H void sp_measure(SpReport *r) {
    r->guard = sp_guard(sp_rd_word);
    r->has_user = 0; r->user.free = r->user.total = r->nand.free = r->nand.total = -1;
    if (!r->guard) return;
    r->has_user = *(volatile u8 *)SP_HAS_USER;
    r->user.free = sp_fs_free("/user"); r->user.total = sp_fs_total("/user");
    r->nand.free = sp_fs_free("/nand"); r->nand.total = sp_fs_total("/nand");
}

/* Adds up the installed band apps: /user/hub/a00.f3x .. a15.f3x by their file size (a removed slot is the 8-byte tombstone "F3X-GONE" and does not count). Read-only; [buf] is 512 bytes of scratch. */
H void sp_scan_apps(SpReport *r, u8 *buf) {
    unsigned s;
    r->apps_bytes = 0; r->apps_count = 0;
    for (s = 0; s < 16u; ++s) {
        char path[20]; char *o = put(path, "/user/hub/a"); i32 fd; sp_u32 size = 0; int gone = 0;
        o = putn(o, s, 2); put(o, ".f3x");
        fd = f_open(path, "r");
        if (fd < 0) continue;
        for (;;) {
            i32 k = f_read(fd, buf, 512);
            if (k <= 0) break;
            if (size == 0u && k >= 8) { static const char t[8] = {'F','3','X','-','G','O','N','E'}; unsigned i; gone = 1; for (i = 0; i < 8u; ++i) if (buf[i] != (u8)t[i]) gone = 0; }
            size += (sp_u32)k;
        }
        f_close(fd);
        if (size == 0u || (gone && size == 8u)) continue;
        r->apps_bytes += size; r->apps_count++;
    }
}

/* Writes [n] bytes of [buf] to SP_FILE_PATH unless the file already holds exactly them; [tmp] is SP_FILE_MAX bytes of scratch. A failure only means the companion has nothing new to read. */
H void sp_store(const char *buf, unsigned n, char *tmp) {
    i32 fd; unsigned got = 0, i;
    if (!n || n > SP_FILE_MAX) return;
    fd = f_open(SP_FILE_PATH, "r");
    if (fd >= 0) {
        while (got < SP_FILE_MAX) { i32 k = f_read(fd, tmp + got, SP_FILE_MAX - got); if (k <= 0) break; got += (unsigned)k; }
        f_close(fd);
        if (got == n) { for (i = 0; i < n && tmp[i] == buf[i]; ++i) {} if (i == n) return; }
    }
    fd = f_open(SP_FILE_PATH, "w");
    if (fd < 0) return;
    f_write(fd, buf, n);
    f_close(fd);
}

#endif
