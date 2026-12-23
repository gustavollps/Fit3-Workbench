#ifndef FIT3_STMFILE_H
#define FIT3_STMFILE_H
/* Storage manager protocol and directory walker (app watch/space_probe.c, docs/storage-manager.md). Seven operations: LIST one directory, SIZE of one tree (both read only), HASH the SHA-256 of one file (read only, runs over many ticks: watch/stmhash.h),
   DELETE one regular file under /user (stm_del_ok), MKUP create the one folder STM_UPLOAD_DIR (idempotent), MKDIR create a folder below it or an app data folder,
   MOVE rename one regular file to a path that does not exist yet (both stm_del_ok; fs_rename behind its own guard, stm_mv_guard).
   The companion writes ONE fixed request file STM_REQ_PATH over the file service; the open band app polls it, runs the request and rewrites ONE fixed result
   file STM_RES_PATH, which the companion reads. Both files are CRC-32 protected (a read that overlaps the other side's write fails the check and is ignored).
   Only paths under /user and /nand are accepted, with no "." or ".." segment (stm_path_ok). The only changes the app ever makes: one fs_unlink of a file that passed stm_del_ok,
   mkdir_p of STM_UPLOAD_DIR, a folder below it or an app data folder (stm_mkdir_ok), and one fs_rename of a file that passed stm_mv_ok; it writes no file content, and sends no AT^/FI^ command.
   Freestanding: no libc, no globals, no libgcc. The host test (tests/stmfile_test.c) defines the eight STM_* firmware macros as an in-memory model.
   Include after fsprobe.h and define STM_OPENDIR(path), STM_READDIR(h, &entry), STM_CLOSEDIR(h), STM_STAT(path, buf), STM_DIRSIZE(path), STM_UNLINK(path), STM_MKDIR_P(path),
   STM_RENAME(old, new) first.
   Layouts (all little endian):
     request, STM_REQ_SIZE = 76 bytes (ops 1..5): "STQ1" (4) | seq u32 (4) | op u8 (8) | flags u8 = 0 (9) | offset u16 (10) | path, NUL padded, 60 bytes (12) | CRC-32 of bytes 0..71 (72)
     request, STM_REQ2_SIZE = 136 bytes (op MOVE only): "STQ2" | seq u32 (4) | op u8 = 6 (8) | flags u8 = 0 (9) | offset u16 = 0 (10) | old path, 60 bytes (12) |
       new path, 60 bytes (72) | CRC-32 of bytes 0..131 (132)
     result, 40 + entries + 4 bytes: "STR1" (0) | seq u32 echo (4) | status u8 (8) | op u8 (9) | offset u16 (10) | count u16 (12) | total u16 (14) | flags u16 (16) |
       code i16 (18) | dsize lo u32 (20) | dsize hi u32 (24) | rec_sum u32 (28) | rec_visited u32 (32) | reserved u32 = 0 (36) | entries | CRC-32 of everything before it
     entry: flags u8 | name length u8 | size u32 | name bytes (printable ASCII, '?' otherwise, at most STM_NAME_MAX)
       entry flags: 1 directory, 2 name cut, 4 stat failed, 8 neither file nor directory; size = file size, or fs_dir_size of the directory (one level, not recursive)
     HASH result (status OK): the 40-byte head, then the 32-byte SHA-256, then the CRC; count = 0, dsize lo = bytes hashed (= the stat size), rec_sum = elapsed ms, rec_visited = stat size, flags 8 = EOF seen
     result flags: 1 more entries after this page, 2 the scan stopped at STM_SCAN_MAX, 4 the tree sum is partial (a cap was hit or a directory did not open) */

#include "appdata.h"

typedef unsigned char stm_u8;
typedef unsigned short stm_u16;
#define STM_FN static __attribute__((unused))

#define STM_REQ_PATH "/user/stm.req"
#define STM_RES_PATH "/user/stm.res"
#define STM_REQ_SIZE 76u
#define STM_REQ2_SIZE 136u          /* the two-path request (MOVE) */
#define STM_PATH_MAX 59u            /* characters of a request path */
#define STM_NAME_MAX 40u            /* characters of one entry name reported */
#define STM_PAGE_MAX 32u            /* entries in one answer */
#define STM_SCAN_MAX 512u           /* readdir entries counted in one LIST */
#define STM_FULL_PATH 128u         /* working path buffer: directory + "/" + a full entry name */
#define STM_RES_HEAD 40u
#define STM_ENT_HEAD 6u
#define STM_RES_MAX (STM_RES_HEAD + STM_PAGE_MAX * (STM_ENT_HEAD + STM_NAME_MAX) + 4u)
#define STM_DEPTH_MAX 6u            /* directory levels below the requested path in a tree sum */
#define STM_SUB_MAX 12u             /* subdirectories remembered per level in a tree sum */
#define STM_VISIT_MAX 1500u         /* entries visited in one tree sum */

#define STM_OP_LIST 1u
#define STM_OP_SIZE 2u
#define STM_OP_DELETE 3u            /* request path = the file to delete (stm_del_ok) */
#define STM_OP_MKUP 4u              /* request path must be STM_UPLOAD_DIR; creates it if missing */
#define STM_OP_MKDIR 5u             /* request path = a new folder below STM_UPLOAD_DIR or an app data folder (stm_mkdir_ok); idempotent, the parent must exist */
#define STM_OP_MOVE 6u              /* STQ2 request: path = the regular file to move, path2 = its new path, which must not exist (stm_mv_ok both) */
#define STM_OP_HASH 7u              /* path = a file under /user or /nand (stm_path_ok): SHA-256 of its whole content, answered when the job ends (stmhash.h, not stm_answer) */
#define STM_UPLOAD_DIR "/user/uploads"
#define STM_MKDIR_DEPTH 3u          /* folder levels allowed below STM_UPLOAD_DIR */
#define STM_APPDATA_DIR "/user/appdata"   /* watch/appdata.h APPDATA_DIR: MKDIR may create it and one folder directly below it */
#define STM_OK 0u
#define STM_BAD_REQ 1u
#define STM_DENIED 2u
#define STM_OPEN_FAIL 3u
#define STM_BAD_OP 4u
#define STM_NO_GUARD 5u
#define STM_NOT_FILE 6u             /* DELETE: the path is missing or not a regular file (code = stat result) */
#define STM_DEL_FAIL 7u             /* DELETE: the file is still there after fs_unlink (code = its return value) */
#define STM_MK_FAIL 8u              /* MKUP: the folder cannot be opened after mkdir_p (code = its return value) */
#define STM_EXISTS 9u               /* MOVE: the new path already exists (nothing renamed: fs_rename may replace a target) */
#define STM_MOVE_FAIL 10u           /* MOVE: after fs_rename the new path is not a file of the old size or the old path still exists (code = its return value) */
#define STM_BUSY 11u                /* a HASH job is running: this request was not executed (the companion asks again later) */
#define STM_HASH_FAIL 12u           /* HASH: read error, size changed, no EOF at the stat size or the job ran too long (code = job state) */
#define STM_MK_ADDR APPDATA_MKDIR_ADDR /* mkdir_p(path) -> 0 ok, else error (watch/appdata.h) */

#define STM_E_DIR 1u
#define STM_E_CUT 2u
#define STM_E_STAT 4u
#define STM_E_OTHER 8u
#define STM_F_MORE 1u
#define STM_F_SCANCAP 2u
#define STM_F_PARTIAL 4u
#define STM_F_EOF 8u                /* HASH: the end of the file was observed after the last byte of the stat size */
#define STM_DIGEST_BYTES 32u

/* fs_rename(old, new) -> 0 renamed, -1 the file system refused, -19 a NULL argument (disassembly of the stock image, docs/storage-manager.md "MOVE"). Thumb, halfword aligned:
   F() adds the Thumb bit. Its guard reads the four aligned words around it (the first holds fs_stat's last instruction). */
#define STM_RENAME_ADDR 0x2c1432c6u
#define STM_RENAME_GUARD_ADDR 0x2c1432c4u

typedef struct { fp_u32 seq; stm_u8 op; stm_u16 offset; char path[STM_PATH_MAX + 1u]; char path2[STM_PATH_MAX + 1u]; } StmReq;
typedef struct { stm_u8 flags, nlen; fp_u32 size; char name[STM_NAME_MAX + 1u]; } StmEnt;
typedef struct {
    fp_u32 seq; stm_u8 status, op; stm_u16 offset, count, total, flags; int code;
    fp_u32 dsize_lo, dsize_hi, rec_sum, rec_visited;
    stm_u8 digest[STM_DIGEST_BYTES];   /* HASH, status OK only: follows the 40-byte head */
} StmOut;
typedef struct {
    StmEnt ent[STM_PAGE_MAX];
    char sub[STM_DEPTH_MAX][STM_SUB_MAX][STM_NAME_MAX + 1u];
    fp_u32 st[40];
    stm_u8 out[STM_RES_MAX];
} StmWork;

STM_FN fp_u32 stm_crc32(const stm_u8 *p, unsigned n) {
    fp_u32 c = 0xFFFFFFFFu; unsigned i, k;
    for (i = 0; i < n; ++i) { c ^= p[i]; for (k = 0; k < 8u; ++k) c = (c >> 1) ^ (0xEDB88320u & (fp_u32)-(int)(c & 1u)); }
    return ~c;
}
STM_FN fp_u32 stm_rd32(const stm_u8 *p) { return (fp_u32)p[0] | ((fp_u32)p[1] << 8) | ((fp_u32)p[2] << 16) | ((fp_u32)p[3] << 24); }
STM_FN void stm_wr32(stm_u8 *p, fp_u32 v) { p[0] = (stm_u8)v; p[1] = (stm_u8)(v >> 8); p[2] = (stm_u8)(v >> 16); p[3] = (stm_u8)(v >> 24); }
STM_FN void stm_wr16(stm_u8 *p, unsigned v) { p[0] = (stm_u8)v; p[1] = (stm_u8)(v >> 8); }
STM_FN unsigned stm_len(const char *s) { unsigned n = 0; while (s[n]) ++n; return n; }

/* 1 when [p] is "/user", "/nand" or a path below them, printable ASCII, at most STM_PATH_MAX long, with no empty, "." or ".." segment and no trailing slash. */
STM_FN int stm_path_ok(const char *p) {
    unsigned n = stm_len(p), i, seg;
    if (n < 5u || n > STM_PATH_MAX) return 0;
    if (!((p[1] == 'u' && p[2] == 's' && p[3] == 'e' && p[4] == 'r') || (p[1] == 'n' && p[2] == 'a' && p[3] == 'n' && p[4] == 'd')) || p[0] != '/') return 0;
    if (n > 5u && p[5] != '/') return 0;
    for (i = 0; i < n; ++i) if ((unsigned char)p[i] < 0x20u || (unsigned char)p[i] >= 0x7fu) return 0;
    if (p[n - 1u] == '/') return 0;
    for (i = 1; i <= n; ) {   /* segments between slashes */
        seg = i;
        while (i < n && p[i] != '/') ++i;
        if (i == seg) return 0;
        if (i - seg == 1u && p[seg] == '.') return 0;
        if (i - seg == 2u && p[seg] == '.' && p[seg + 1u] == '.') return 0;
        ++i;
    }
    return 1;
}

/* Guard of mkdir_p: watch/appdata.h appdata_mk_guard (shared with the apps that create their data folder). Separate from fp_guard: when it fails only MKUP is refused (STM_NO_GUARD). */
STM_FN int stm_mk_guard(FpRead rd) { return appdata_mk_guard(rd); }

/* Guard of fs_rename: push {r3,r4,r5,lr} after fs_stat's pop, the argument moves, the two NULL checks and the bl to the yaffs rename. When it fails only MOVE is refused. */
STM_FN int stm_mv_guard(FpRead rd) {
    return rd(STM_RENAME_GUARD_ADDR) == 0xb538bd10u && rd(STM_RENAME_GUARD_ADDR + 4u) == 0x4604460du && rd(STM_RENAME_GUARD_ADDR + 8u) == 0xb189b190u
        && rd(STM_RENAME_GUARD_ADDR + 20u) == 0xfeaaf157u;
}

STM_FN int stm_is_or_below(const char *p, const char *d) {
    unsigned n = stm_len(d), i;
    for (i = 0; i < n; ++i) if (p[i] != d[i]) return 0;
    return p[n] == 0 || p[n] == '/';
}
STM_FN int stm_eq(const char *a, const char *b) { unsigned i = 0; while (a[i] && a[i] == b[i]) ++i; return a[i] == b[i]; }

/* 1 when [p] may be deleted: stm_path_ok, strictly below "/user/" (never /nand, never "/user" itself), not "/user/hub" or "/user/ota" or anything below them, and not one of the
   fixed files /user/stm.req, /user/stm.res, /user/space.txt. */
STM_FN int stm_del_ok(const char *p) {
    if (!stm_path_ok(p)) return 0;
    if (p[0] != '/' || p[1] != 'u' || p[2] != 's' || p[3] != 'e' || p[4] != 'r' || p[5] != '/' || p[6] == 0) return 0;
    if (stm_is_or_below(p, "/user/hub") || stm_is_or_below(p, "/user/ota")) return 0;
    if (stm_eq(p, STM_REQ_PATH) || stm_eq(p, STM_RES_PATH) || stm_eq(p, "/user/space.txt")) return 0;
    return 1;
}

/* 1 when [p] may be the old or the new path of MOVE: the DELETE rules (strictly below /user/, never hub, ota or the Storage manager's own files). */
STM_FN int stm_mv_ok(const char *p) { return stm_del_ok(p); }

/* Number of names in [p] from index [i] on (names split by '/'), or -1 when a name is empty, starts with '.' or holds a character other than letters, digits, '.', '-', '_'. */
STM_FN int stm_safe_names(const char *p, unsigned i) {
    unsigned n = stm_len(p), seg; int depth = 0;
    while (i < n) {
        seg = i;
        while (i < n && p[i] != '/') {
            char c = p[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) return -1;
            ++i;
        }
        if (i == seg || p[seg] == '.') return -1;
        ++depth; ++i;
    }
    return depth;
}

/* 1 when [p] may be created by MKDIR: stm_path_ok and either (a) strictly below STM_UPLOAD_DIR, at most STM_MKDIR_DEPTH levels below it, or (b) STM_APPDATA_DIR itself or
   one folder directly below it (a band app's data folder, created by the companion's data migration before it moves files in); every new name made of letters, digits,
   '.', '-', '_' and not starting with '.'. */
STM_FN int stm_mkdir_ok(const char *p) {
    unsigned n = stm_len(p); int d;
    if (!stm_path_ok(p)) return 0;
    if (stm_eq(p, STM_APPDATA_DIR)) return 1;
    if (stm_is_or_below(p, STM_APPDATA_DIR) && n > 14u) { d = stm_safe_names(p, 14u); return d == 1; }   /* 14 = length of "/user/appdata/" */
    if (!stm_is_or_below(p, STM_UPLOAD_DIR) || n <= 14u) return 0;                                        /* 14 = length of "/user/uploads/" */
    d = stm_safe_names(p, 14u);
    return d >= 1 && d <= (int)STM_MKDIR_DEPTH;
}

/* Size of the request whose magic is at [b]: STM_REQ_SIZE for "STQ1", STM_REQ2_SIZE for "STQ2", 0 otherwise. */
STM_FN unsigned stm_req_size(const stm_u8 *b) {
    if (b[0] != 'S' || b[1] != 'T' || b[2] != 'Q') return 0;
    return b[3] == '1' ? STM_REQ_SIZE : b[3] == '2' ? STM_REQ2_SIZE : 0u;
}

/* Parses a request file of exactly [n] bytes. 1 when magic, length, NUL padding and CRC are right; the paths are not judged here (stm_path_ok).
   "STQ1" carries one path (path2 empty); "STQ2" carries two and is accepted only with op STM_OP_MOVE. */
STM_FN int stm_req_parse(const stm_u8 *b, unsigned n, StmReq *r) {
    unsigned i, sz = stm_req_size(b), crc = sz - 4u;
    if (sz == 0u || n != sz) return 0;
    if (stm_crc32(b, crc) != stm_rd32(b + crc) || b[9] != 0 || b[71] != 0) return 0;
    if (sz == STM_REQ2_SIZE && (b[8] != STM_OP_MOVE || b[131] != 0)) return 0;
    r->seq = stm_rd32(b + 4); r->op = b[8]; r->offset = (stm_u16)(b[10] | (b[11] << 8));
    for (i = 0; i <= STM_PATH_MAX; ++i) { r->path[i] = (char)b[12 + i]; r->path2[i] = sz == STM_REQ2_SIZE ? (char)b[72 + i] : 0; }
    r->path[STM_PATH_MAX] = 0; r->path2[STM_PATH_MAX] = 0;
    return r->seq != 0u;
}

/* Builds a request (used by the host test; the companion has its own encoder, BandStorageManager.kt). Returns STM_REQ_SIZE. */
STM_FN unsigned stm_req_build(stm_u8 *b, fp_u32 seq, unsigned op, unsigned offset, const char *path) {
    unsigned i;
    for (i = 0; i < STM_REQ_SIZE; ++i) b[i] = 0;
    b[0] = 'S'; b[1] = 'T'; b[2] = 'Q'; b[3] = '1'; stm_wr32(b + 4, seq); b[8] = (stm_u8)op; stm_wr16(b + 10, offset);
    for (i = 0; i < 59u && path[i]; ++i) b[12 + i] = (stm_u8)path[i];
    stm_wr32(b + 72, stm_crc32(b, 72u));
    return STM_REQ_SIZE;
}

/* Builds a MOVE request (host test). Returns STM_REQ2_SIZE. */
STM_FN unsigned stm_req_build_move(stm_u8 *b, fp_u32 seq, const char *from, const char *to) {
    unsigned i;
    for (i = 0; i < STM_REQ2_SIZE; ++i) b[i] = 0;
    b[0] = 'S'; b[1] = 'T'; b[2] = 'Q'; b[3] = '2'; stm_wr32(b + 4, seq); b[8] = (stm_u8)STM_OP_MOVE;
    for (i = 0; i < 59u && from[i]; ++i) b[12 + i] = (stm_u8)from[i];
    for (i = 0; i < 59u && to[i]; ++i) b[72 + i] = (stm_u8)to[i];
    stm_wr32(b + 132, stm_crc32(b, 132u));
    return STM_REQ2_SIZE;
}

/* Joins [dir] "/" [name] into [out] (STM_FULL_PATH bytes). 0 when it does not fit. */
STM_FN int stm_join(char *out, const char *dir, const char *name) {
    unsigned n = stm_len(dir), m = stm_len(name), i;
    if (n + 1u + m + 1u > STM_FULL_PATH) return 0;
    for (i = 0; i < n; ++i) out[i] = dir[i];
    out[n] = '/';
    for (i = 0; i < m; ++i) out[n + 1u + i] = name[i];
    out[n + 1u + m] = 0;
    return 1;
}

STM_FN int stm_is_dot(const stm_u8 *e) { return (e[0] == '.' && e[1] == 0) || (e[0] == '.' && e[1] == '.' && e[2] == 0); }

/* Type of one stat: 1 directory, 2 regular file, 0 failed, 3 other. [st] is the 40-word buffer (mode at word 2, size at word 8). */
STM_FN unsigned stm_kind(const char *path, fp_u32 *st, fp_u32 *size) {
    unsigned i; fp_u32 mode;
    for (i = 0; i < 40u; ++i) st[i] = 0;
    if ((STM_STAT(path, st) & 0xff) != 0) return 0;
    mode = st[2]; *size = st[8];
    if ((mode & FP_MODE_TYPE) == FP_MODE_DIR) return 1;
    if ((mode & FP_MODE_TYPE) == FP_MODE_REG) return 2;
    return 3;
}

/* LIST: one page of the entries of [dir] starting at entry number [offset] (entries counted in readdir order, "." and ".." not counted). Fills [w->ent] and [o]. */
STM_FN void stm_list(const char *dir, unsigned offset, StmWork *w, StmOut *o) {
    int h; unsigned n = 0, seen = 0; fp_u64 ds; unsigned i; char path[STM_FULL_PATH];
    o->count = 0; o->total = 0; o->flags = 0; o->code = 0;
    ds = STM_DIRSIZE(dir); o->dsize_lo = (fp_u32)ds; o->dsize_hi = (fp_u32)(ds >> 32);
    h = STM_OPENDIR(dir);
    if (h < 0) { o->status = STM_OPEN_FAIL; o->code = (int)h; return; }
    for (; n < STM_SCAN_MAX; ++n) {
        const stm_u8 *e = 0; int k = STM_READDIR(h, &e); StmEnt *t; unsigned len, kind;
        if (k != 0 || !e) break;
        e += 0xb;
        if (stm_is_dot(e)) continue;
        ++seen;
        if (seen <= offset) continue;
        if (o->count >= STM_PAGE_MAX) { o->flags |= STM_F_MORE; continue; }
        t = &w->ent[o->count++];
        for (len = 0; e[len]; ++len) {}
        t->flags = 0; t->size = 0;
        if (len > STM_NAME_MAX) { t->flags |= STM_E_CUT; t->nlen = (stm_u8)STM_NAME_MAX; } else t->nlen = (stm_u8)len;
        for (i = 0; i < t->nlen; ++i) t->name[i] = (char)e[i];
        t->name[t->nlen] = 0;
        if (!(t->flags & STM_E_CUT) && stm_join(path, dir, t->name)) {
            fp_u32 sz = 0; kind = stm_kind(path, w->st, &sz);
            if (kind == 0u) t->flags |= STM_E_STAT; else if (kind == 1u) t->flags |= STM_E_DIR; else if (kind == 3u) t->flags |= STM_E_OTHER;
            if (kind == 2u || kind == 3u) t->size = sz;
        } else t->flags |= STM_E_STAT;
    }
    if (n >= STM_SCAN_MAX) o->flags |= STM_F_SCANCAP;
    STM_CLOSEDIR(h);
    o->total = (stm_u16)seen;
    for (i = 0; i < o->count; ++i) {   /* the directory sizes after the handle is closed: fs_dir_size opens its own */
        StmEnt *t = &w->ent[i];
        if ((t->flags & STM_E_DIR) && stm_join(path, dir, t->name)) t->size = (fp_u32)STM_DIRSIZE(path);
    }
    o->status = STM_OK;
}

typedef struct { fp_u32 sum, visited; unsigned partial; } StmAcc;

STM_FN void stm_walk(const char *dir, unsigned depth, StmWork *w, StmAcc *a) {
    int h; unsigned nsub = 0, i; char path[STM_FULL_PATH];
    h = STM_OPENDIR(dir);
    if (h < 0) { a->partial = 1; return; }
    for (;;) {
        const stm_u8 *e = 0; int k = STM_READDIR(h, &e); unsigned kind, len; fp_u32 sz = 0;
        if (k != 0 || !e) break;
        e += 0xb;
        if (stm_is_dot(e)) continue;
        if (a->visited >= STM_VISIT_MAX) { a->partial = 1; break; }
        ++a->visited;
        for (len = 0; e[len]; ++len) {}
        if (len > STM_NAME_MAX) { a->partial = 1; continue; }
        { char name[STM_NAME_MAX + 1u]; for (i = 0; i < len; ++i) name[i] = (char)e[i]; name[len] = 0;
          if (!stm_join(path, dir, name)) { a->partial = 1; continue; }
          kind = stm_kind(path, w->st, &sz);
          if (kind == 2u) a->sum += sz;
          else if (kind == 1u) {
              if (depth + 1u < STM_DEPTH_MAX && nsub < STM_SUB_MAX) { for (i = 0; i <= len; ++i) w->sub[depth][nsub][i] = name[i]; ++nsub; }
              else a->partial = 1;
          } else if (kind == 0u) a->partial = 1; }
    }
    STM_CLOSEDIR(h);
    for (i = 0; i < nsub; ++i) {
        if (!stm_join(path, dir, w->sub[depth][i])) { a->partial = 1; continue; }
        stm_walk(path, depth + 1u, w, a);
    }
}

/* SIZE: the sum of the sizes of all files below [dir] (files only), plus fs_dir_size of [dir] for comparison. Fills [o]. */
STM_FN void stm_size(const char *dir, StmWork *w, StmOut *o) {
    StmAcc a; fp_u64 ds; int probe = STM_OPENDIR(dir);
    o->count = 0; o->total = 0; o->flags = 0; o->code = 0;
    if (probe < 0) { o->status = STM_OPEN_FAIL; o->code = probe; return; }
    STM_CLOSEDIR(probe);
    ds = STM_DIRSIZE(dir); o->dsize_lo = (fp_u32)ds; o->dsize_hi = (fp_u32)(ds >> 32);
    a.sum = 0; a.visited = 0; a.partial = 0;
    stm_walk(dir, 0, w, &a);
    o->rec_sum = a.sum; o->rec_visited = a.visited; if (a.partial) o->flags |= STM_F_PARTIAL;
    o->status = STM_OK;
}

/* DELETE: stat, one fs_unlink, stat again. fs_unlink returns 0 whatever the file system answered (docs/fs-probe.md), so only the second stat decides. */
STM_FN void stm_delete(const char *path, StmWork *w, StmOut *o) {
    fp_u32 sz = 0; int r; unsigned k = stm_kind(path, w->st, &sz);
    o->count = 0; o->total = 0; o->flags = 0; o->code = 0;
    if (k != 2u) { o->status = STM_NOT_FILE; o->code = (int)(STM_STAT(path, w->st) & 0xff); return; }
    r = (int)STM_UNLINK(path); o->code = r;
    o->status = stm_kind(path, w->st, &sz) == 0u ? STM_OK : STM_DEL_FAIL;
    if (o->status == STM_OK) o->code = 0;
}

/* MKUP: idempotent creation of STM_UPLOAD_DIR. */
STM_FN void stm_mkup(StmOut *o) {
    int h; int r;
    o->count = 0; o->total = 0; o->flags = 0; o->code = 0;
    h = STM_OPENDIR(STM_UPLOAD_DIR);
    if (h >= 0) { STM_CLOSEDIR(h); o->status = STM_OK; return; }
    r = (int)STM_MKDIR_P(STM_UPLOAD_DIR); o->code = r;
    h = STM_OPENDIR(STM_UPLOAD_DIR);
    if (h >= 0) { STM_CLOSEDIR(h); o->status = STM_OK; o->code = 0; } else o->status = STM_MK_FAIL;
}

/* MKDIR: idempotent creation of one folder (stm_mkdir_ok) whose parent exists (stm_mkdir_ok was checked). */
STM_FN void stm_mkdir(const char *path, StmOut *o) {
    char par[STM_PATH_MAX + 1u]; unsigned n = stm_len(path), i; int h; int r;
    o->count = 0; o->total = 0; o->flags = 0; o->code = 0;
    h = STM_OPENDIR(path);
    if (h >= 0) { STM_CLOSEDIR(h); o->status = STM_OK; return; }
    while (n > 0u && path[n - 1u] != '/') --n;
    for (i = 0; i + 1u < n; ++i) par[i] = path[i];
    par[i] = 0;
    h = STM_OPENDIR(par);
    if (h < 0) { o->status = STM_OPEN_FAIL; o->code = h; return; }
    STM_CLOSEDIR(h);
    r = (int)STM_MKDIR_P(path); o->code = r;
    h = STM_OPENDIR(path);
    if (h >= 0) { STM_CLOSEDIR(h); o->status = STM_OK; o->code = 0; } else o->status = STM_MK_FAIL;
}

/* MOVE: [from] must be a regular file, [to] must not exist and its parent folder must open; one fs_rename; then [to] must stat as a regular file of the old size
   and [from] must be gone. fs_rename is not trusted alone: its yaffs call may replace an existing target, and a 0 return is checked like fs_unlink's. */
STM_FN void stm_move(const char *from, const char *to, StmWork *w, StmOut *o) {
    char par[STM_PATH_MAX + 1u]; fp_u32 sz = 0, nsz = 0, tmp = 0; unsigned n = stm_len(to), i, k = stm_kind(from, w->st, &sz); int h, r;
    o->count = 0; o->total = 0; o->flags = 0; o->code = 0;
    if (k != 2u) { o->status = STM_NOT_FILE; o->code = (int)(STM_STAT(from, w->st) & 0xff); return; }
    if (stm_kind(to, w->st, &tmp) != 0u) { o->status = STM_EXISTS; return; }
    while (n > 0u && to[n - 1u] != '/') --n;
    for (i = 0; i + 1u < n; ++i) par[i] = to[i];
    par[i] = 0;
    h = STM_OPENDIR(par);
    if (h < 0) { o->status = STM_OPEN_FAIL; o->code = h; return; }
    STM_CLOSEDIR(h);
    r = (int)STM_RENAME(from, to); o->code = r;
    if (stm_kind(to, w->st, &nsz) == 2u && nsz == sz && stm_kind(from, w->st, &tmp) == 0u) { o->status = STM_OK; o->code = 0; }
    else o->status = STM_MOVE_FAIL;
}

/* Encodes the answer into [w->out]; returns its length (at most STM_RES_MAX). */
STM_FN unsigned stm_encode(StmWork *w, const StmOut *o) {
    stm_u8 *b = w->out; unsigned n = STM_RES_HEAD, i, j;
    for (i = 0; i < STM_RES_HEAD; ++i) b[i] = 0;
    b[0] = 'S'; b[1] = 'T'; b[2] = 'R'; b[3] = '1'; stm_wr32(b + 4, o->seq); b[8] = o->status; b[9] = o->op;
    stm_wr16(b + 10, o->offset); stm_wr16(b + 12, o->count); stm_wr16(b + 14, o->total); stm_wr16(b + 16, o->flags); stm_wr16(b + 18, (unsigned)o->code & 0xffffu);
    stm_wr32(b + 20, o->dsize_lo); stm_wr32(b + 24, o->dsize_hi); stm_wr32(b + 28, o->rec_sum); stm_wr32(b + 32, o->rec_visited);
    if (o->status == STM_OK && o->op == STM_OP_HASH) { for (i = 0; i < STM_DIGEST_BYTES; ++i) b[n++] = o->digest[i]; }
    if (o->status == STM_OK && o->op == STM_OP_LIST)
        for (i = 0; i < o->count; ++i) {
            const StmEnt *t = &w->ent[i];
            b[n++] = t->flags; b[n++] = t->nlen; stm_wr32(b + n, t->size); n += 4u;
            for (j = 0; j < t->nlen; ++j) { unsigned char c = (unsigned char)t->name[j]; b[n++] = (c >= 0x20u && c < 0x7fu) ? c : (stm_u8)'?'; }
        }
    stm_wr32(b + n, stm_crc32(b, n)); n += 4u;
    return n;
}

/* Answers one parsed request into [w->out]: returns the length. [guard] is the combined firmware guard (fp_guard and the space guard), [mkguard] the stm_mk_guard result
   (MKUP and MKDIR only), [mvguard] the stm_mv_guard result (MOVE only). */
STM_FN unsigned stm_answer(const StmReq *r, int guard, int mkguard, int mvguard, StmWork *w) {
    StmOut o; unsigned i;
    for (i = 0; i < sizeof o; ++i) ((stm_u8 *)&o)[i] = 0;
    o.seq = r->seq; o.op = r->op; o.offset = r->offset;
    if (!guard) o.status = STM_NO_GUARD;
    else if (!stm_path_ok(r->path)) o.status = STM_DENIED;
    else if (r->op == STM_OP_DELETE) { if (!stm_del_ok(r->path)) o.status = STM_DENIED; else stm_delete(r->path, w, &o); }
    else if (r->op == STM_OP_MKUP) { if (!stm_eq(r->path, STM_UPLOAD_DIR)) o.status = STM_DENIED; else if (!mkguard) o.status = STM_NO_GUARD; else stm_mkup(&o); }
    else if (r->op == STM_OP_MKDIR) { if (!stm_mkdir_ok(r->path)) o.status = STM_DENIED; else if (!mkguard) o.status = STM_NO_GUARD; else stm_mkdir(r->path, &o); }
    else if (r->op == STM_OP_MOVE) {
        if (!stm_mv_ok(r->path) || !stm_mv_ok(r->path2) || stm_eq(r->path, r->path2)) o.status = STM_DENIED;
        else if (!mvguard) o.status = STM_NO_GUARD; else stm_move(r->path, r->path2, w, &o);
    }
    else if (r->op == STM_OP_LIST) stm_list(r->path, r->offset, w, &o);
    else if (r->op == STM_OP_SIZE) stm_size(r->path, w, &o);
    else o.status = STM_BAD_OP;
    return stm_encode(w, &o);
}

/* A request that failed the structure check: answered with STM_BAD_REQ only if its seq could be read, so the companion sees the refusal. */
STM_FN unsigned stm_answer_bad(fp_u32 seq, StmWork *w) {
    StmOut o; unsigned i;
    for (i = 0; i < sizeof o; ++i) ((stm_u8 *)&o)[i] = 0;
    o.seq = seq; o.status = STM_BAD_REQ;
    return stm_encode(w, &o);
}

#endif
