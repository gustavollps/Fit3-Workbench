#ifndef FIT3_FSPROBE_H
#define FIT3_FSPROBE_H
/* FS probe (app watch/fs_probe.c, docs/fs-probe.md): validates the firmware's directory and delete calls on the band.
   This header holds the AZA3 guard, the bounded text writer, the verdict logic and the result-file layout; it is host-tested (tests/fsprobe_test.c).
   Freestanding: no libc, no globals, no libgcc. The firmware calls themselves are in fs_probe.c. */

typedef unsigned int fp_u32;
typedef unsigned long long fp_u64;
#define FP_FN static __attribute__((unused))

/* firmware addresses (R390XXU0AZA3 main image; .research/fit3-toolkit/docs/symbols.csv, decompiles in local/re/stock/decomp) */
#define FP_OPENDIR  0x2c143428u   /* fs_opendir(path) -> handle (gen*0xb4 + slot) or a negative code; 5 directory slots */
#define FP_CLOSEDIR 0x2c143530u   /* fs_closedir(handle) -> 0, -9 stale handle, -19 bad slot */
#define FP_READDIR  0x2c143680u   /* fs_readdir(handle, &entry) -> 0, entry != 0; -4 and entry 0 at the end; -9 stale; entry name at +0xb */
#define FP_UNLINK   0x2c1430a4u   /* fs_unlink(path): returns 0 whatever the file system answered (-19 only for NULL), so success is checked by reopening */
#define FP_STAT     0x2c1432a8u   /* fs_stat(path, buf): low byte 0 = ok; buf+8 mode, buf+0x20/+0x24 size lo/hi */
#define FP_DIRSIZE  0x2c143b68u   /* fs_dir_size(path) -> u64 in r0:r1: the sum of the stat sizes of the entries of one directory (not recursive) */

#define FP_DIR      "/user/hub"           /* the hub slot directory: a00.f3x .. a15.f3x, read only */
#define FP_ROOT     "/user"               /* scanned to find the scratch file */
#define FP_TMP      "/user/fsprobe.tmp"   /* the ONLY path this app ever writes or unlinks */
#define FP_NONE     "/user/fsprobe.none"  /* never created: the missing-path checks */
#define FP_TMP_DATA "fsprobe-scratch\n"
#define FP_TMP_LEN  16u
#define FP_FILE_PATH "/user/fsprobe.txt"  /* result file, rewritten whole (docs/band-storage.md storage budget) */
#define FP_FILE_MAX 1024u
#define FP_NAMES_MAX 20u                  /* directory entries kept in the result file */
#define FP_NAME_MAX 12u                   /* characters of one name kept */
#define FP_SCAN_MAX 256u                  /* hard stop of a readdir loop */
#define FP_ENT_BYTES 11u                  /* entry bytes before the name, dumped for the first entries */
#define FP_MODE_TYPE 0xf000u
#define FP_MODE_REG  0x8000u
#define FP_MODE_DIR  0x4000u

typedef fp_u32 (*FpRead)(fp_u32 aligned_addr);

/* Guard: the first two words of every function we call (aligned word loads, like watch/spaceprobe.h). Any mismatch: nothing is called. */
FP_FN int fp_guard(FpRead rd) {
    static const fp_u32 g[][3] = {
        {FP_OPENDIR, 0x47f3e92du, 0xf7ff4607u}, {FP_CLOSEDIR, 0xe92d23b4u, 0xfb9043f7u}, {FP_READDIR, 0xb57323b4u, 0xf5f3fb90u},
        {FP_UNLINK, 0x4604b510u, 0xf7ffb140u},  {FP_STAT, 0xe9cdb513u, 0xf7ff1000u},    {FP_DIRSIZE, 0x47f0e92du, 0xb0be4606u}};
    unsigned i;
    for (i = 0; i < sizeof g / sizeof g[0]; ++i)
        if (rd(g[i][0]) != g[i][1] || rd(g[i][0] + 4u) != g[i][2]) return 0;
    return 1;
}

/* Bounded text writer: never writes past [cap]; [over] is set if anything was cut. */
typedef struct { char *b; unsigned n, cap; int over; } FpBuf;
FP_FN void fp_init(FpBuf *f, char *b, unsigned cap) { f->b = b; f->n = 0; f->cap = cap; f->over = 0; }
FP_FN void fp_ch(FpBuf *f, char c) { if (f->n + 1u < f->cap) f->b[f->n++] = c; else f->over = 1; }
FP_FN void fp_s(FpBuf *f, const char *s) { while (*s) fp_ch(f, *s++); }
FP_FN void fp_u(FpBuf *f, fp_u32 v) {
    char t[10]; unsigned k = 0;
    do { t[k++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (k) fp_ch(f, t[--k]);
}
FP_FN void fp_i(FpBuf *f, int v) { if (v < 0) { fp_ch(f, '-'); fp_u(f, 0u - (fp_u32)v); } else fp_u(f, (fp_u32)v); }
FP_FN void fp_hex(FpBuf *f, fp_u32 v, unsigned digits) {
    static const char d[] = "0123456789abcdef"; unsigned k;
    for (k = digits; k; --k) fp_ch(f, d[(v >> (4u * (k - 1u))) & 15u]);
}
FP_FN void fp_u64s(FpBuf *f, fp_u32 lo, fp_u32 hi) { if (hi) { fp_s(f, "0x"); fp_hex(f, hi, 8); fp_hex(f, lo, 8); } else fp_u(f, lo); }
FP_FN unsigned fp_end(FpBuf *f) { if (f->n < f->cap) f->b[f->n] = 0; return f->n; }

/* One name of a directory entry: printable ASCII only, cut at FP_NAME_MAX, '?' for anything else. */
FP_FN void fp_name(FpBuf *f, const unsigned char *s) {
    unsigned i;
    for (i = 0; i < FP_NAME_MAX && s[i]; ++i) fp_ch(f, s[i] >= 0x20 && s[i] < 0x7f && s[i] != ',' && s[i] != ' ' ? (char)s[i] : '?');
    if (i == FP_NAME_MAX && s[i]) fp_ch(f, '~');
}

typedef struct {
    int done, created, wrote, size;     /* file created, bytes written, size read back */
    int st_ret; fp_u32 st_size, st_mode;
    int in_before;                      /* FP_TMP seen in a readdir scan of FP_ROOT while it exists */
    int ul_ret;
    int open_after, st_after, in_after;
} FpCycle;

/* What one run recorded (all raw return values; the verdicts below judge them). */
typedef struct {
    int guard;
    int od, od_missing;                 /* opendir FP_DIR; opendir FP_NONE (not closed: the firmware counts a slot only on success) */
    int rd_n, rd_end, rd_end_ent;       /* entries read with 0; return at the end; entry pointer at the end */
    int cd, cd_again, rd_stale;         /* closedir; closedir again; readdir after the close */
    int st_first_ret; fp_u32 st_first_mode;   /* stat of the first regular entry of FP_DIR (own scan) */
    int st_none;                        /* stat FP_NONE: must fail */
    fp_u32 own_lo, own_files;           /* sum of the stat sizes of the entries other than "." and "..", our own loop */
    fp_u32 ds_lo, ds_hi; int ds_done;   /* fs_dir_size FP_DIR */
    int ul_none;                        /* unlink FP_TMP when it should not exist (return value only) */
    int pre_exists;                     /* FP_TMP was already there before the first cycle */
    FpCycle c[2];
} FpRun;

/* Verdicts: 'P' pass, 'F' fail, '?' not decided (a step did not run or the answer is ambiguous). */
FP_FN char fp_v_dir(const FpRun *r) {
    if (!r->guard) return '?';
    if (r->od < 0 || r->rd_n < 1) return 'F';
    return (r->rd_end == -4 && r->rd_end_ent == 0 && r->cd == 0 && r->cd_again == -9 && r->rd_stale == -9 && r->od_missing < 0) ? 'P' : '?';
}
FP_FN char fp_v_stat(const FpRun *r) {
    if (!r->guard || !r->c[0].done) return '?';
    if ((r->c[0].st_ret & 0xff) == 0 && (r->c[0].st_mode & FP_MODE_TYPE) == FP_MODE_REG && r->c[0].st_size == FP_TMP_LEN)
        return (r->st_none & 0xff) != 0 ? 'P' : '?';
    return r->c[0].created ? 'F' : '?';
}
FP_FN char fp_v_dirsize(const FpRun *r) {
    if (!r->guard || !r->ds_done || r->own_files == 0) return '?';
    return (r->ds_hi == 0 && r->ds_lo == r->own_lo) ? 'P' : 'F';
}
FP_FN char fp_v_unlink(const FpRun *r) {
    unsigned i; int ran = 0;
    if (!r->guard) return '?';
    for (i = 0; i < 2; ++i) {
        if (!r->c[i].done || !r->c[i].created) continue;
        ran = 1;
        if (!r->c[i].in_before) return '?';
        if (r->c[i].open_after >= 0 || (r->c[i].st_after & 0xff) == 0 || r->c[i].in_after) return 'F';
    }
    return ran ? 'P' : '?';
}

/* Result file text (also the screen's source of truth). Ends with END when nothing was cut. */
FP_FN unsigned fp_file(char *out, unsigned cap, const FpRun *r, const char *names, const char *ents, int phase_b_started) {
    FpBuf f; unsigned i; fp_init(&f, out, cap);
    fp_s(&f, "FP1 g="); fp_u(&f, (fp_u32)r->guard);
    fp_s(&f, "\nV dir="); fp_ch(&f, fp_v_dir(r)); fp_s(&f, " stat="); fp_ch(&f, fp_v_stat(r));
    fp_s(&f, " dsize="); fp_ch(&f, fp_v_dirsize(r)); fp_s(&f, " unlink="); fp_ch(&f, fp_v_unlink(r));
    fp_s(&f, "\nod="); fp_i(&f, r->od); fp_s(&f, " none="); fp_i(&f, r->od_missing);
    fp_s(&f, " n="); fp_i(&f, r->rd_n); fp_s(&f, " end="); fp_i(&f, r->rd_end); fp_s(&f, "/"); fp_i(&f, r->rd_end_ent);
    fp_s(&f, " cd="); fp_i(&f, r->cd); fp_s(&f, " cd2="); fp_i(&f, r->cd_again); fp_s(&f, " stale="); fp_i(&f, r->rd_stale);
    fp_s(&f, "\nnames="); fp_s(&f, names);
    fp_s(&f, "\nent="); fp_s(&f, ents);
    fp_s(&f, "\nst0="); fp_i(&f, r->st_first_ret); fp_s(&f, " m="); fp_hex(&f, r->st_first_mode, 8); fp_s(&f, " none="); fp_i(&f, r->st_none);
    fp_s(&f, "\nds="); if (r->ds_done) fp_u64s(&f, r->ds_lo, r->ds_hi); else fp_s(&f, "-");
    fp_s(&f, " own="); fp_u(&f, r->own_lo); fp_s(&f, " files="); fp_u(&f, r->own_files);
    fp_s(&f, "\nul0="); fp_i(&f, r->ul_none); fp_s(&f, " pre="); fp_i(&f, r->pre_exists);
    if (phase_b_started) {
        for (i = 0; i < 2; ++i) {
            const FpCycle *c = &r->c[i];
            fp_s(&f, "\nc"); fp_u(&f, i + 1u);
            if (!c->done) { fp_s(&f, " started"); continue; }
            fp_s(&f, " mk="); fp_i(&f, c->created); fp_s(&f, "/"); fp_i(&f, c->wrote); fp_s(&f, " rd="); fp_i(&f, c->size);
            fp_s(&f, " st="); fp_i(&f, c->st_ret); fp_s(&f, "/"); fp_u(&f, c->st_size); fp_s(&f, "/"); fp_hex(&f, c->st_mode, 8);
            fp_s(&f, " in="); fp_i(&f, c->in_before); fp_s(&f, " ul="); fp_i(&f, c->ul_ret);
            fp_s(&f, " after="); fp_i(&f, c->open_after); fp_s(&f, "/"); fp_i(&f, c->st_after); fp_s(&f, "/"); fp_i(&f, c->in_after);
        }
    }
    fp_s(&f, "\nEND\n");
    return f.over ? 0u : fp_end(&f);
}
#endif
