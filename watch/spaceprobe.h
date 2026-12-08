#ifndef FIT3_SPACEPROBE_H
#define FIT3_SPACEPROBE_H
/* Space probe (app watch/space_probe.c, docs/space-probe.md, research docs/fi-space-research.md section 3): READ-ONLY band free space.
   This header holds the AZA3 guard and the text of the screen; it is host-tested (tests/spaceprobe_test.c). Freestanding: no libc, no globals, no libgcc.
   Thumb rule: no 64-bit division or modulo and no variable 64-bit shift anywhere here (they would need __aeabi_uldivmod / __aeabi_llsr, which the .f3x has not got).
   64-bit values are printed by repeated subtraction of powers of ten, MiB by constant shifts (>> 20) with one decimal from the remainder, and the percentage
   by halving both values (constant >> 1) until they fit a 32-bit hardware divide. */

typedef unsigned int sp_u32;
typedef unsigned long long sp_u64;
typedef long long sp_i64;
#define SP_FN static __attribute__((unused))

/* firmware addresses (R390XXU0AZA3 main image; fi-space-research.md section 3) */
#define SP_FS_FREE      0x2c29b792u   /* yaffs_freespace(const char *path): long long bytes, -1 = no such mount */
#define SP_FS_TOTAL     0x2c29b858u   /* yaffs_totalspace(const char *path): long long bytes, -1 = no such mount */
#define SP_HAS_USER     0x2010c9fcu   /* byte: 1 = 256 MB part with a separate /user device, 0 = single /nand device */

#define SP_LINES    12u
#define SP_LINE_MAX 48u               /* the app shows at most TXT_MAX-1 = 27 characters; the normal lines fit (tested) */

typedef sp_u32 (*SpRead)(sp_u32 aligned_addr);

/* Guard (same idea as watch/mappin.h: aligned word reads only). The stock AZA3 bytes of the two entry stubs and of yaffs_get_n_free_chunks' prologue:
   0x2c29b790/94 = 0x4601bfa3/0xf7ff2000 (fs_free: mov r1,r0; movs r0,#0; b.w), 0x2c29b858/5c = 0x20004601/0xbf9ef7ff (fs_total, same shape),
   halfwords 0x2c2a32da = 0xb570 (push {r4-r6,lr}) and 0x2c2a32dc = 0x4604 (mov r4,r0), i.e. the unaligned word 0x4604b570 read as two aligned words.
   Returns 1 only when every word matches; then and only then may the app call the firmware. */
SP_FN int sp_guard(SpRead rd) {
    if (rd(0x2c29b790u) != 0x4601bfa3u || rd(0x2c29b794u) != 0xf7ff2000u) return 0;
    if (rd(0x2c29b858u) != 0x20004601u || rd(0x2c29b85cu) != 0xbf9ef7ffu) return 0;
    if ((rd(0x2c2a32d8u) >> 16) != 0xb570u || (rd(0x2c2a32dcu) & 0xffffu) != 0x4604u) return 0;
    return 1;
}

typedef struct { sp_i64 free, total; } SpDev;
/* has_user: the raw byte at SP_HAS_USER; apps_bytes/apps_count: what the installed band apps (/user/hub/aNN.f3x, not removed ones) take up */
typedef struct { int guard; sp_u32 has_user; SpDev user, nand; sp_u32 apps_bytes, apps_count; } SpReport;

SP_FN int sp_valid(const SpDev *d) { return d->free >= 0 && d->total >= 0; }

/* Devices that count in the sum. /user counts only on a separate-/user part (byte != 0): on a single-device part it is either n/a or the same device. */
SP_FN unsigned sp_sum(const SpReport *r, sp_u64 *free, sp_u64 *total) {
    unsigned n = 0; *free = 0; *total = 0;
    if (r->has_user != 0u && sp_valid(&r->user)) { *free += (sp_u64)r->user.free; *total += (sp_u64)r->user.total; n++; }
    if (sp_valid(&r->nand)) { *free += (sp_u64)r->nand.free; *total += (sp_u64)r->nand.total; n++; }
    return n;
}

SP_FN char *sp_put(char *o, const char *e, const char *s) { while (*s && o < e) *o++ = *s++; *o = 0; return o; }
/* unsigned decimal without division: powers of ten built by multiplication, digits by subtraction */
SP_FN char *sp_dec(char *o, const char *e, sp_u64 v) {
    sp_u64 p[20]; unsigned n = 1, i;
    p[0] = 1u;
    while (n < 20u && p[n - 1] <= 1000000000000000000ull && p[n - 1] * 10u <= v) { p[n] = p[n - 1] * 10u; n++; }
    for (i = n; i-- > 0;) {
        char d = '0';
        while (v >= p[i]) { v -= p[i]; d++; }
        if (o < e) *o++ = d;
    }
    *o = 0; return o;
}
/* bytes as MiB with one decimal, truncated: integer part v >> 20, tenth from the low 20 bits */
SP_FN char *sp_mib(char *o, const char *e, sp_u64 v) {
    o = sp_dec(o, e, v >> 20);
    o = sp_put(o, e, ".");
    return sp_dec(o, e, (sp_u64)((((sp_u32)(v & 0xfffffu)) * 10u) >> 20));
}
/* used / total in tenths of a percent (0..1000), truncated; total 0 gives 0 (the caller shows "-") */
SP_FN sp_u32 sp_permille(sp_u64 used, sp_u64 total) {
    if (!total) return 0;
    if (used > total) used = total;
    while (total >= 0x200000u) { total >>= 1; used >>= 1; }   /* both < 2^21: used * 1000 < 2^31 */
    if (!total) return 0;
    return ((sp_u32)used * 1000u) / (sp_u32)total;
}
SP_FN char *sp_pct(char *o, const char *e, sp_u64 used, sp_u64 total) {
    sp_u32 m;
    if (!total) return sp_put(o, e, "-");
    m = sp_permille(used, total);
    o = sp_dec(o, e, m / 10u); o = sp_put(o, e, "."); o = sp_dec(o, e, m % 10u);
    return sp_put(o, e, "%");
}
SP_FN char *sp_bytes(char *o, const char *e, sp_i64 v) {
    if (v < 0) return sp_put(o, e, "n/a");
    o = sp_dec(o, e, (sp_u64)v); return sp_put(o, e, " B");
}
/* three lines for one device (or a sum): "<tag> free N B", "<tag> total N B", "F/T MiB used P%" (free/total MiB; "<tag> MiB n/a" when either is -1) */
SP_FN void sp_dev_lines(char l[][SP_LINE_MAX], const char *tag, sp_i64 free, sp_i64 total) {
    char *o; const char *e;
    o = l[0]; e = o + SP_LINE_MAX - 1; o = sp_put(o, e, tag); o = sp_put(o, e, " free "); sp_bytes(o, e, free);
    o = l[1]; e = o + SP_LINE_MAX - 1; o = sp_put(o, e, tag); o = sp_put(o, e, " total "); sp_bytes(o, e, total);
    o = l[2]; e = o + SP_LINE_MAX - 1;
    if (free < 0 || total < 0) { o = sp_put(o, e, tag); sp_put(o, e, " MiB n/a"); return; }
    o = sp_mib(o, e, (sp_u64)free); o = sp_put(o, e, "/"); o = sp_mib(o, e, (sp_u64)total); o = sp_put(o, e, " MiB used ");
    sp_pct(o, e, (sp_u64)free <= (sp_u64)total ? (sp_u64)total - (sp_u64)free : 0u, (sp_u64)total);
}
/* The screen below the title: SP_LINES lines; returns how many are used. */
SP_FN unsigned sp_lines(const SpReport *r, char l[SP_LINES][SP_LINE_MAX]) {
    unsigned i, n; sp_u64 f, t; char *o; const char *e;
    for (i = 0; i < SP_LINES; ++i) l[i][0] = 0;
    if (!r->guard) { sp_put(l[0], l[0] + SP_LINE_MAX - 1, "unsupported firmware"); sp_put(l[1], l[1] + SP_LINE_MAX - 1, "nothing called"); return 2; }
    o = l[0]; e = o + SP_LINE_MAX - 1;
    if (r->has_user == 1u) sp_put(o, e, "part 256MB: /user + /nand");
    else if (r->has_user == 0u) sp_put(o, e, "part: single /nand device");
    else { o = sp_put(o, e, "part: unknown byte "); sp_dec(o, e, r->has_user); }
    if (r->has_user == 0u && !sp_valid(&r->user)) { sp_put(l[1], l[1] + SP_LINE_MAX - 1, "/user n/a (same device)"); l[2][0] = l[3][0] = 0; }
    else sp_dev_lines(&l[1], "/user", r->user.free, r->user.total);
    sp_dev_lines(&l[4], "/nand", r->nand.free, r->nand.total);
    n = sp_sum(r, &f, &t);
    o = l[7]; e = o + SP_LINE_MAX - 1;
    o = sp_put(o, e, "sum of "); o = sp_dec(o, e, n); sp_put(o, e, n == 1u ? " device" : " devices");
    if (!n) return 8;
    sp_dev_lines(&l[8], "sum", (sp_i64)f, (sp_i64)t);
    if (r->has_user == 0u && sp_valid(&r->user)) sp_put(l[11], l[11] + SP_LINE_MAX - 1, "/user not counted");
    return 12;
}

/* The result file /user/space.txt (the companion's Band storage section reads it; docs/space-probe.md): one fixed path, rewritten whole, at most SP_FILE_MAX bytes.
   "SP1 <part>\nuser <free> <total>\nnand <free> <total>\n", part = the raw byte at SP_HAS_USER, sizes in bytes as decimals, -1 where the device does not exist.
   There is no apps line: the Space probe screen and the background refresh (watch/music_app.c) must write byte-identical files for the same numbers (the companion adds the
   apps up from the file listing, and an apps total would make the two writers rewrite each other's file). The file has no clock (no RTC is known, docs/tick-test.md).
   sp_file returns the length (0 = nothing to save: the guard failed, so nothing was measured). */
#define SP_FILE_PATH "/user/space.txt"
#define SP_FILE_MAX  128u
SP_FN char *sp_i(char *o, const char *e, sp_i64 v) { if (v < 0) return sp_put(o, e, "-1"); return sp_dec(o, e, (sp_u64)v); }
SP_FN unsigned sp_file(const SpReport *r, char *out) {
    char *o = out; const char *e = out + SP_FILE_MAX - 1;
    if (!r->guard) return 0;
    o = sp_put(o, e, "SP1 "); o = sp_dec(o, e, r->has_user); o = sp_put(o, e, "\n");
    o = sp_put(o, e, "user "); o = sp_i(o, e, r->user.free); o = sp_put(o, e, " "); o = sp_i(o, e, r->user.total); o = sp_put(o, e, "\n");
    o = sp_put(o, e, "nand "); o = sp_i(o, e, r->nand.free); o = sp_put(o, e, " "); o = sp_i(o, e, r->nand.total); o = sp_put(o, e, "\n");
    return (unsigned)(o - out);
}

/* ---- background refresh (the resident Music engine thread, watch/music_app.c; docs/space-probe.md "Background refresh"). Pure policy, host-tested. ---- */
#define SP_BG_FIRST_MS    60000u      /* first measurement this long after the resident thread started */
#define SP_BG_INTERVAL_MS 300000u     /* at most one measurement per 5 minutes */
#define SP_BG_DELTA_BYTES 65536u      /* rewrite the file only when a device's free bytes moved by at least this much (a 64 KiB step is 32 chunks of 2 KiB) or anything else changed */
/* Is a measurement due? now/armed are lv_tick_get values (wrapping u32: the difference is what counts); armed = the thread start or the last measurement, `measured` = at least one done. */
SP_FN int sp_bg_due(sp_u32 now, sp_u32 armed, int measured) { return (sp_u32)(now - armed) >= (measured ? SP_BG_INTERVAL_MS : SP_BG_FIRST_MS); }
SP_FN sp_u64 sp_absdiff(sp_i64 a, sp_i64 b) { return a >= b ? (sp_u64)a - (sp_u64)b : (sp_u64)b - (sp_u64)a; }
/* Did one device change enough to be rewritten? Existence changes and a changed total always count; free counts from SP_BG_DELTA_BYTES. */
SP_FN int sp_dev_moved(const SpDev *a, const SpDev *b) {
    if (sp_valid(a) != sp_valid(b)) return 1;
    if (!sp_valid(a)) return 0;
    return a->total != b->total || sp_absdiff(a->free, b->free) >= SP_BG_DELTA_BYTES;
}
/* Should `now` replace the figures last written (`last`)? Both must have passed the guard; a failed guard is never stored. */
SP_FN int sp_bg_changed(const SpReport *last, const SpReport *now) {
    return now->guard && (!last->guard || last->has_user != now->has_user || sp_dev_moved(&last->user, &now->user) || sp_dev_moved(&last->nand, &now->nand));
}

/* The polished screen (watch/space_probe.c): short texts, each at most 27 characters (TXT_MAX - 1). */
/* "12.3 KB" / "1.2 MiB" / "512 B", truncated like the companion (BandSpace.size) */
SP_FN char *sp_size(char *o, const char *e, sp_u64 v) {
    if (v >= 1048576u) { o = sp_dec(o, e, v >> 20); o = sp_put(o, e, "."); o = sp_dec(o, e, (sp_u64)((((sp_u32)(v & 0xfffffu)) * 10u) >> 20)); return sp_put(o, e, " MiB"); }
    if (v >= 1024u) { o = sp_dec(o, e, v >> 10); o = sp_put(o, e, "."); o = sp_dec(o, e, (sp_u64)((((sp_u32)(v & 0x3ffu)) * 10u) >> 10)); return sp_put(o, e, " KB"); }
    o = sp_dec(o, e, v); return sp_put(o, e, " B");
}
/* "12.3 KB, 4 apps" */
SP_FN void sp_apps_text(char *o, const char *e, sp_u32 bytes, sp_u32 count) {
    o = sp_size(o, e, bytes); o = sp_put(o, e, ", "); o = sp_dec(o, e, count); sp_put(o, e, count == 1u ? " app" : " apps");
}
/* "99.4 of 122.0 MiB free" */
SP_FN void sp_free_text(char *o, const char *e, const SpDev *d) {
    if (!sp_valid(d)) { sp_put(o, e, "not on this band"); return; }
    o = sp_mib(o, e, (sp_u64)d->free); o = sp_put(o, e, " of "); o = sp_mib(o, e, (sp_u64)d->total); sp_put(o, e, " MiB free");
}
SP_FN sp_u64 sp_used(const SpDev *d) { return (sp_u64)d->free <= (sp_u64)d->total ? (sp_u64)d->total - (sp_u64)d->free : 0u; }
/* "92.0% used", "n/a" without the device */
SP_FN void sp_used_text(char *o, const char *e, const SpDev *d) {
    if (!sp_valid(d) || d->total == 0) { sp_put(o, e, "n/a"); return; }
    o = sp_pct(o, e, sp_used(d), (sp_u64)d->total); sp_put(o, e, " used");
}
/* used share in tenths of a percent for the bar (0 without the device) */
SP_FN sp_u32 sp_used_permille(const SpDev *d) { return (!sp_valid(d) || d->total == 0) ? 0u : sp_permille(sp_used(d), (sp_u64)d->total); }
#define SP_FULL_PERMILLE 900u        /* red above 90.0% used, like the companion (BandSpace.FULL) */
#endif
