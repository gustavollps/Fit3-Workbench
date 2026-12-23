#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../fsprobe.h"
typedef int i32;
/* Storage manager protocol and walker on the host, over an in-memory file tree. All values are made up. */
typedef struct { const char *path; int dir; fp_u32 size; int gone; } Node;
static Node tree[] = {
    {"/user", 1, 0, 0}, {"/user/hub", 1, 0, 0}, {"/user/hub/a00.f3x", 0, 1000, 0}, {"/user/hub/a01.f3x", 0, 2000, 0}, {"/user/space.txt", 0, 300, 0},
    {"/user/deep", 1, 0, 0}, {"/user/deep/l1", 1, 0, 0}, {"/user/deep/l1/l2", 1, 0, 0}, {"/user/deep/l1/l2/l3", 1, 0, 0}, {"/user/deep/l1/l2/l3/l4", 1, 0, 0},
    {"/user/deep/l1/l2/l3/l4/l5", 1, 0, 0}, {"/user/deep/l1/l2/l3/l4/l5/l6", 1, 0, 0}, {"/user/deep/l1/l2/l3/l4/l5/l6/f", 0, 77, 0},
    {"/user/deep/l1/f1", 0, 5, 0}, {"/user/deep/l1/l2/f2", 0, 6, 0},
    {"/nand", 1, 0, 0}, {"/nand/log.txt", 0, 4096, 0}, {"/nand/emptydir", 1, 0, 0},
    {"/user/up.bin", 0, 10, 0}, {"/user/hub.txt", 0, 1, 0}, {"/user/stm.req", 0, 76, 0}, {"/user/uploads", 1, 0, 1},
    {"/user/uploads/new", 1, 0, 1}, {"/user/uploads/new/in", 1, 0, 1},
    {"/user/old.bin", 0, 42, 1}, {"/user/taken.bin", 0, 9, 1}, {"/user/appdata", 1, 0, 1}, {"/user/appdata/music", 1, 0, 1},   /* MOVE: revived before its tests */
    {"/user/appdata/music/idx.bin", 0, 42, 1},  /* the slot a rename fills */
    {"/user/hashme.bin", 0, 200000, 1},          /* HASH: content byte i = i * 7 + 3 (revived before its tests) */
};
#define NT ((int)(sizeof tree / sizeof tree[0]))
static int open_h = -1; static const char *open_dir; static int cursor; static int opened_total, closed_total;
static unsigned char ebuf[64];
static const Node *find(const char *p) { int i; for (i = 0; i < NT; ++i) if (!tree[i].gone && !strcmp(tree[i].path, p)) return &tree[i]; return 0; }
static int is_child(const char *dir, const char *p) { size_t n = strlen(dir); return !strncmp(p, dir, n) && p[n] == '/' && !strchr(p + n + 1, '/'); }
static int m_open(const char *p) { const Node *n = find(p); if (!n || !n->dir) return -2; assert(open_h < 0); open_h = 3; open_dir = n->path; cursor = -1; ++opened_total; return 3; }
static int m_close(int h) { assert(h == open_h); open_h = -1; ++closed_total; return 0; }
static int m_read(int h, const unsigned char **e) {
    int i; assert(h == open_h);
    for (i = cursor + 1; i < NT; ++i) if (!tree[i].gone && is_child(open_dir, tree[i].path)) {
        const char *nm = strrchr(tree[i].path, '/') + 1; cursor = i; memset(ebuf, 0, sizeof ebuf); strcpy((char *)ebuf + 0xb, nm); *e = ebuf; return 0; }
    *e = 0; return -4;
}
static int m_stat(const char *p, void *b) { const Node *n = find(p); fp_u32 *w = b; if (!n) return 255; w[2] = n->dir ? 0x41ed : 0x8180; w[8] = n->size; return 0; }
static fp_u64 m_ds(const char *p) { fp_u64 s = 0; int i; for (i = 0; i < NT; ++i) if (!tree[i].gone && is_child(p, tree[i].path) && !tree[i].dir) s += tree[i].size; return s; }
static int ul_noop, ul_calls, mk_calls, mk_ret; static const char *ul_last;
static int m_unlink(const char *p) { Node *n = (Node *)find(p); ++ul_calls; ul_last = p; if (n && !ul_noop) n->gone = 1; return 0; }
static int m_mkdir(const char *p) { Node *n; ++mk_calls; if (mk_ret) return mk_ret; n = (Node *)0; { int i; for (i = 0; i < NT; ++i) if (!strcmp(tree[i].path, p)) n = &tree[i]; } n->gone = 0; return 0; }
/* rename model: mv_mode 0 works (the target node takes the old one's size), 1 does nothing and returns -1, 2 returns 0 without effect, 3 copies without removing the old */
static int mv_mode, mv_calls;
static Node *slot(const char *p) { int i; for (i = 0; i < NT; ++i) if (!strcmp(tree[i].path, p)) return &tree[i]; return 0; }
static int m_rename(const char *a, const char *b) {
    Node *o = (Node *)find(a), *n = slot(b); ++mv_calls;
    if (mv_mode == 1) return -1;
    if (mv_mode == 2 || !o || !n) return 0;
    n->gone = 0; n->dir = 0; n->size = o->size; if (mv_mode != 3) o->gone = 1; return 0;
}
/* file reads for HASH: hk_mode 0 normal, 1 a read error at hk_at, 2 the file really holds 20 bytes more than stat says, 3 open fails; hk_clock advances 1 ms per call */
static int hk_mode, hk_open, hk_closed; static unsigned hk_pos, hk_len, hk_at, hk_clock, hk_maxread;
static int m_fopen(const char *p) { const Node *n = find(p); if (hk_mode == 3 || !n || n->dir) return -1; hk_open = 1; hk_pos = 0; hk_len = n->size + (hk_mode == 2 ? 20u : 0u); return 5; }
static int m_fread(int fd, unsigned char *b, unsigned n) {
    unsigned i, k = hk_len - hk_pos; assert(fd == 5 && hk_open); if (n > hk_maxread) hk_maxread = n;
    if (hk_mode == 1 && hk_pos >= hk_at) return -1;
    if (k > n) k = n;
    for (i = 0; i < k; ++i) b[i] = (unsigned char)((hk_pos + i) * 7u + 3u);
    hk_pos += k; return (int)k;
}
static int m_fclose(int fd) { assert(fd == 5 && hk_open); hk_open = 0; ++hk_closed; return 0; }
#define STM_FOPEN(p) m_fopen(p)
#define STM_FREAD(fd, b, n) m_fread(fd, b, n)
#define STM_FCLOSE(fd) m_fclose(fd)
#define STM_NOW() (++hk_clock)
#define STM_RENAME(a, b) m_rename(a, b)
#define STM_UNLINK(p) m_unlink(p)
#define STM_MKDIR_P(p) m_mkdir(p)
#define STM_OPENDIR(p) m_open(p)
#define STM_READDIR(h, e) m_read(h, e)
#define STM_CLOSEDIR(h) m_close(h)
#define STM_STAT(p, b) m_stat(p, b)
#define STM_DIRSIZE(p) m_ds(p)
#include "../stmfile.h"
#include "../stmhash.h"

static fp_u32 mk_rd_ok(fp_u32 a) { return a == STM_MK_ADDR ? 0x4b24b5f0u : 0x681bb0a3u; }
static fp_u32 mk_rd_bad0(fp_u32 a) { return a == STM_MK_ADDR ? 0x4b24b5f1u : 0x681bb0a3u; }
static fp_u32 mk_rd_bad1(fp_u32 a) { return a == STM_MK_ADDR ? 0x4b24b5f0u : 0x681bb0a2u; }
static StmWork w;
static int mkg = 1, mvg = 1;
static unsigned ask(unsigned op, unsigned off, const char *path, int guard, stm_u8 *res) {
    stm_u8 rq[STM_REQ_SIZE]; StmReq r; unsigned n;
    stm_req_build(rq, 7, op, off, path); assert(stm_req_parse(rq, STM_REQ_SIZE, &r));
    n = stm_answer(&r, guard, mkg, mvg, &w); memcpy(res, w.out, n); assert(open_h < 0 && opened_total == closed_total); return n;
}
static unsigned move(const char *from, const char *to, stm_u8 *res) {
    stm_u8 rq[STM_REQ2_SIZE]; StmReq r; unsigned n;
    assert(stm_req_build_move(rq, 7, from, to) == STM_REQ2_SIZE && stm_req_parse(rq, STM_REQ2_SIZE, &r) && r.op == STM_OP_MOVE);
    n = stm_answer(&r, 1, mkg, mvg, &w); memcpy(res, w.out, n); assert(open_h < 0 && opened_total == closed_total); return n;
}
static fp_u32 mv_rd_ok(fp_u32 a) { return a == STM_RENAME_GUARD_ADDR ? 0xb538bd10u : a == STM_RENAME_GUARD_ADDR + 4u ? 0x4604460du : a == STM_RENAME_GUARD_ADDR + 8u ? 0xb189b190u : a == STM_RENAME_GUARD_ADDR + 20u ? 0xfeaaf157u : 0u; }
static fp_u32 mv_bad_at; static fp_u32 mv_rd_bad(fp_u32 a) { return mv_rd_ok(a) ^ (a == mv_bad_at ? 1u : 0u); }
static void chk(const stm_u8 *b, unsigned n) { assert(n >= 44 && n <= STM_RES_MAX && stm_crc32(b, n - 4) == stm_rd32(b + n - 4) && !memcmp(b, "STR1", 4) && stm_rd32(b + 4) == 7); }
int main(void) {
    stm_u8 res[STM_RES_MAX + 8], rq[STM_REQ_SIZE]; StmReq r; unsigned n, i;
    /* CRC check value */
    assert(stm_crc32((const stm_u8 *)"123456789", 9) == 0xCBF43926u);
    /* paths */
    assert(stm_path_ok("/user") && stm_path_ok("/nand") && stm_path_ok("/user/hub") && stm_path_ok("/nand/user/health"));
    assert(!stm_path_ok("") && !stm_path_ok("/") && !stm_path_ok("/usr") && !stm_path_ok("/users") && !stm_path_ok("/user/") && !stm_path_ok("/user//hub"));
    assert(!stm_path_ok("/user/..") && !stm_path_ok("/user/../nand") && !stm_path_ok("/user/./hub") && !stm_path_ok("/user/hub/.") && !stm_path_ok("/etc") && !stm_path_ok("user"));
    assert(stm_path_ok("/user/..a") && stm_path_ok("/user/a.b") && !stm_path_ok("/user/a\x01"));
    { char longp[80]; memset(longp, 'a', 79); longp[79] = 0; memcpy(longp, "/user/", 6); assert(!stm_path_ok(longp)); longp[59] = 0; assert(stm_path_ok(longp)); }
    /* request parsing */
    stm_req_build(rq, 5, STM_OP_LIST, 9, "/user/hub"); assert(stm_req_parse(rq, STM_REQ_SIZE, &r) && r.seq == 5 && r.op == 1 && r.offset == 9 && !strcmp(r.path, "/user/hub"));
    assert(!stm_req_parse(rq, STM_REQ_SIZE - 1, &r));
    rq[20] ^= 1; assert(!stm_req_parse(rq, STM_REQ_SIZE, &r)); rq[20] ^= 1;
    stm_req_build(rq, 0, 1, 0, "/user"); assert(!stm_req_parse(rq, STM_REQ_SIZE, &r));           /* seq 0 is "no request" */
    stm_req_build(rq, 1, 1, 0, "/user"); rq[0] = 'X'; assert(!stm_req_parse(rq, STM_REQ_SIZE, &r));
    /* LIST /user */
    n = ask(STM_OP_LIST, 0, "/user", 1, res); chk(res, n);
    assert(res[8] == STM_OK && res[9] == 1 && stm_rd32(res + 28) == 0);
    assert((res[12] | res[13] << 8) == 6 && (res[14] | res[15] << 8) == 6 && (res[16] | res[17] << 8) == 0);
    assert(stm_rd32(res + 20) == 387);                                                        /* fs_dir_size("/user"): space.txt only */
    { unsigned p = STM_RES_HEAD, dirs = 0, files = 0, sum = 0; for (i = 0; i < 6; ++i) { unsigned len = res[p + 1]; fp_u32 sz = stm_rd32(res + p + 2);
        if (res[p] & STM_E_DIR) { ++dirs; sum += sz; } else { ++files; assert(len == 9 ? (sz == 300 && !memcmp(res + p + 6, "space.txt", 9)) : sz != 0); } p += STM_ENT_HEAD + len; }
      assert(dirs == 2 && files == 4 && sum == 3000 + 0 + 0 + 0 + 0 && p == n - 4); }       /* hub 3000; deep has no direct files */
    /* paging */
    n = ask(STM_OP_LIST, 5, "/user", 1, res); chk(res, n); assert((res[12] | res[13] << 8) == 1 && (res[14] | res[15] << 8) == 6 && res[10] == 5);
    n = ask(STM_OP_LIST, 6, "/user", 1, res); chk(res, n); assert(res[8] == STM_OK && (res[12] | res[13] << 8) == 0);
    /* empty dir, /nand, missing dir, denied, bad op, no guard */
    n = ask(STM_OP_LIST, 0, "/nand/emptydir", 1, res); chk(res, n); assert(res[8] == STM_OK && (res[12] | res[13] << 8) == 0 && n == STM_RES_HEAD + 4);
    n = ask(STM_OP_LIST, 0, "/nand", 1, res); chk(res, n); assert((res[14] | res[15] << 8) == 2);
    n = ask(STM_OP_LIST, 0, "/user/missing", 1, res); chk(res, n); assert(res[8] == STM_OPEN_FAIL && (int)(short)(res[18] | res[19] << 8) == -2);
    n = ask(STM_OP_LIST, 0, "/user/hub/a00.f3x", 1, res); chk(res, n); assert(res[8] == STM_OPEN_FAIL);
    n = ask(STM_OP_LIST, 0, "/user/../nand", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    n = ask(STM_OP_LIST, 0, "/etc", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    n = ask(9, 0, "/user", 1, res); chk(res, n); assert(res[8] == STM_BAD_OP);
    n = ask(STM_OP_LIST, 0, "/user", 0, res); chk(res, n); assert(res[8] == STM_NO_GUARD);
    n = stm_answer_bad(3, &w); assert(w.out[8] == STM_BAD_REQ && stm_crc32(w.out, n - 4) == stm_rd32(w.out + n - 4));
    /* SIZE: recursive sum */
    n = ask(STM_OP_SIZE, 0, "/user", 1, res); chk(res, n);
    assert(res[8] == STM_OK && stm_rd32(res + 28) == 3398 && stm_rd32(res + 32) == 15 && (res[16] & STM_F_PARTIAL) && n == STM_RES_HEAD + 4);   /* l5 sits past the depth cap: its file is not counted */
    n = ask(STM_OP_SIZE, 0, "/user/hub", 1, res); chk(res, n);
    assert(res[8] == STM_OK && stm_rd32(res + 28) == 3000 && stm_rd32(res + 20) == 3000 && !(res[16] & STM_F_PARTIAL) && stm_rd32(res + 32) == 2);
    n = ask(STM_OP_SIZE, 0, "/nand", 1, res); chk(res, n); assert(stm_rd32(res + 28) == 4096 && stm_rd32(res + 32) == 2);
    n = ask(STM_OP_SIZE, 0, "/user/missing", 1, res); chk(res, n); assert(res[8] == STM_OPEN_FAIL);
    n = ask(STM_OP_SIZE, 0, "/nand/../user", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    /* DELETE rules */
    assert(stm_del_ok("/user/up.bin") && stm_del_ok("/user/deep/l1/f1") && stm_del_ok("/user/hub.txt") && stm_del_ok("/user/uploads/x.bin") && stm_del_ok("/user/hubx/a"));
    assert(!stm_del_ok("/user") && !stm_del_ok("/user/") && !stm_del_ok("/nand") && !stm_del_ok("/nand/log.txt") && !stm_del_ok("/nandx") && !stm_del_ok("/etc/passwd"));
    assert(!stm_del_ok("/user/hub") && !stm_del_ok("/user/hub/a00.f3x") && !stm_del_ok("/user/hub/sub/x") && !stm_del_ok("/user/ota") && !stm_del_ok("/user/ota/R390_WEB_FOTA.bin"));
    assert(!stm_del_ok("/user/stm.req") && !stm_del_ok("/user/stm.res") && !stm_del_ok("/user/space.txt") && !stm_del_ok("/user/../nand/x") && !stm_del_ok("/user/./a") && !stm_del_ok("/user//a"));
    assert(stm_del_ok("/user/stm.req2") && stm_del_ok("/user/space.txt.bak"));
    /* DELETE: denied paths are never unlinked */
    ul_calls = 0;
    n = ask(STM_OP_DELETE, 0, "/user/hub/a00.f3x", 1, res); chk(res, n); assert(res[8] == STM_DENIED && res[9] == STM_OP_DELETE);
    n = ask(STM_OP_DELETE, 0, "/user/stm.req", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    n = ask(STM_OP_DELETE, 0, "/nand/log.txt", 1, res); chk(res, n); assert(res[8] == STM_DENIED && ul_calls == 0);
    n = ask(STM_OP_DELETE, 0, "/user/up.bin", 0, res); chk(res, n); assert(res[8] == STM_NO_GUARD && ul_calls == 0 && find("/user/up.bin"));
    /* not a file: directory and missing, nothing unlinked */
    n = ask(STM_OP_DELETE, 0, "/user/deep", 1, res); chk(res, n); assert(res[8] == STM_NOT_FILE && ul_calls == 0 && find("/user/deep"));
    n = ask(STM_OP_DELETE, 0, "/user/nothing", 1, res); chk(res, n); assert(res[8] == STM_NOT_FILE && (res[18] | res[19] << 8) == 255 && ul_calls == 0);
    /* unlink that does nothing: honest STM_DEL_FAIL; then a working one */
    ul_noop = 1;
    n = ask(STM_OP_DELETE, 0, "/user/up.bin", 1, res); chk(res, n); assert(res[8] == STM_DEL_FAIL && ul_calls == 1 && find("/user/up.bin") && res[12] == 0 && res[13] == 0);
    ul_noop = 0; ul_calls = 0;
    n = ask(STM_OP_DELETE, 0, "/user/up.bin", 1, res); chk(res, n); assert(res[8] == STM_OK && ul_calls == 1 && !strcmp(ul_last, "/user/up.bin") && !find("/user/up.bin") && n == STM_RES_HEAD + 4);
    n = ask(STM_OP_DELETE, 0, "/user/up.bin", 1, res); chk(res, n); assert(res[8] == STM_NOT_FILE && ul_calls == 1);   /* a replayed delete finds nothing */
    /* MKUP: wrong path, no guard, failing mkdir, creation, idempotence */
    mk_calls = 0;
    n = ask(STM_OP_MKUP, 0, "/user/uploads2", 1, res); chk(res, n); assert(res[8] == STM_DENIED && mk_calls == 0);
    n = ask(STM_OP_MKUP, 0, "/user/hub", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    n = ask(STM_OP_MKUP, 0, "/user/uploads/a", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    mkg = 0; n = ask(STM_OP_MKUP, 0, STM_UPLOAD_DIR, 1, res); chk(res, n); assert(res[8] == STM_NO_GUARD && mk_calls == 0);
    n = ask(STM_OP_LIST, 0, "/nand/emptydir", 1, res); chk(res, n); assert(res[8] == STM_OK);    /* the other operations keep working */
    mkg = 1; mk_ret = -5;
    n = ask(STM_OP_MKUP, 0, STM_UPLOAD_DIR, 1, res); chk(res, n); assert(res[8] == STM_MK_FAIL && (int)(short)(res[18] | res[19] << 8) == -5 && mk_calls == 1);
    mk_ret = 0;
    n = ask(STM_OP_MKUP, 0, STM_UPLOAD_DIR, 1, res); chk(res, n); assert(res[8] == STM_OK && mk_calls == 2 && find("/user/uploads"));
    n = ask(STM_OP_MKUP, 0, STM_UPLOAD_DIR, 1, res); chk(res, n); assert(res[8] == STM_OK && mk_calls == 2);   /* idempotent: no second mkdir */
    /* MKDIR below /user/uploads: safe names, bounded depth, existing parent, idempotent */
    mk_calls = 0;
    {   static const char *const bad[] = { "/user/uploads", "/user/uploads/", "/user/uploads/.x", "/user/uploads/a b", "/user/uploads/a/b/c/d", "/user/uploads2/a", "/user/hub/x", "/user/x", "/nand/x", "/user/uploads/../hub", "/user/uploads/a?" };
        unsigned k; for (k = 0; k < sizeof bad / sizeof bad[0]; ++k) { n = ask(STM_OP_MKDIR, 0, bad[k], 1, res); chk(res, n); assert(res[8] == STM_DENIED || res[8] == STM_BAD_REQ); }
        assert(mk_calls == 0 && stm_mkdir_ok("/user/uploads/a/b/c") && !stm_mkdir_ok("/user/uploads/a/b/c/d") && stm_mkdir_ok("/user/uploads/My-song_1.v2")); }
    mkg = 0; n = ask(STM_OP_MKDIR, 0, "/user/uploads/new", 1, res); chk(res, n); assert(res[8] == STM_NO_GUARD && mk_calls == 0); mkg = 1;
    n = ask(STM_OP_MKDIR, 0, "/user/uploads/new/in", 1, res); chk(res, n); assert(res[8] == STM_OPEN_FAIL && mk_calls == 0);   /* parent missing: no mkdir_p */
    mk_ret = -5; n = ask(STM_OP_MKDIR, 0, "/user/uploads/new", 1, res); chk(res, n); assert(res[8] == STM_MK_FAIL && mk_calls == 1); mk_ret = 0;
    n = ask(STM_OP_MKDIR, 0, "/user/uploads/new", 1, res); chk(res, n); assert(res[8] == STM_OK && mk_calls == 2 && find("/user/uploads/new") && res[9] == STM_OP_MKDIR);
    n = ask(STM_OP_MKDIR, 0, "/user/uploads/new", 1, res); chk(res, n); assert(res[8] == STM_OK && mk_calls == 2);   /* idempotent */
    n = ask(STM_OP_MKDIR, 0, "/user/uploads/new/in", 1, res); chk(res, n); assert(res[8] == STM_OK && mk_calls == 3);
    /* MKDIR: the app data root and one app folder directly below it (data migration creates the target folder) */
    assert(stm_mkdir_ok("/user/appdata") && stm_mkdir_ok("/user/appdata/music"));
    assert(!stm_mkdir_ok("/user/appdata/music/x") && !stm_mkdir_ok("/user/appdata/") && !stm_mkdir_ok("/user/appdata/.x") && !stm_mkdir_ok("/user/appdata/a b")
           && !stm_mkdir_ok("/user/appdata2") && !stm_mkdir_ok("/user/appdata2/x") && !stm_mkdir_ok("/user/appdata/../hub") && !stm_mkdir_ok("/user/appdata//x"));
    n = ask(STM_OP_MKDIR, 0, "/user/appdata/music/x", 1, res); chk(res, n); assert(res[8] == STM_DENIED);
    n = ask(STM_OP_MKDIR, 0, "/user/appdata", 1, res); chk(res, n); assert(res[8] == STM_OK && find("/user/appdata"));
    n = ask(STM_OP_MKDIR, 0, "/user/appdata/music", 1, res); chk(res, n); assert(res[8] == STM_OK && find("/user/appdata/music"));
    { int c = mk_calls; n = ask(STM_OP_MKDIR, 0, "/user/appdata/music", 1, res); chk(res, n); assert(res[8] == STM_OK && mk_calls == c); }   /* idempotent */
    /* mkdir_p guard words */
    assert(stm_mk_guard(mk_rd_ok) && !stm_mk_guard(mk_rd_bad0) && !stm_mk_guard(mk_rd_bad1));
    /* MOVE: request format */
    {   stm_u8 q[STM_REQ2_SIZE + 4];
        stm_req_build_move(q, 9, "/user/a", "/user/b"); assert(stm_req_parse(q, STM_REQ2_SIZE, &r) && r.seq == 9 && !strcmp(r.path, "/user/a") && !strcmp(r.path2, "/user/b"));
        assert(stm_req_size(q) == STM_REQ2_SIZE && !stm_req_parse(q, STM_REQ_SIZE, &r) && !stm_req_parse(q, STM_REQ2_SIZE - 1, &r));
        q[100] ^= 1; assert(!stm_req_parse(q, STM_REQ2_SIZE, &r)); q[100] ^= 1;
        q[8] = STM_OP_DELETE; stm_wr32(q + 132, stm_crc32(q, 132)); assert(!stm_req_parse(q, STM_REQ2_SIZE, &r));   /* STQ2 is MOVE only */
        stm_req_build(rq, 4, STM_OP_LIST, 0, "/user"); assert(stm_req_parse(rq, STM_REQ_SIZE, &r) && r.path2[0] == 0); }   /* STQ1 keeps its format */
    /* MOVE: refused paths never reach fs_rename */
    slot("/user/old.bin")->gone = 0; slot("/user/taken.bin")->gone = 0; slot("/user/appdata")->gone = 0; slot("/user/appdata/music")->gone = 0;
    mv_calls = 0;
    {   static const char *const bad[][2] = { {"/user/hub/a00.f3x", "/user/x"}, {"/user/old.bin", "/user/hub/a09.f3x"}, {"/user/old.bin", "/user/ota/R390_WEB_FOTA.bin"},
            {"/user/old.bin", "/nand/x"}, {"/nand/log.txt", "/user/x"}, {"/user/old.bin", "/user/../hub/x"}, {"/user/old.bin", "/user/stm.res"}, {"/user/stm.req", "/user/x"},
            {"/user/old.bin", "/user/old.bin"}, {"/user/old.bin", "/user"}, {"/user/old.bin", ""} };
        unsigned k; for (k = 0; k < sizeof bad / sizeof bad[0]; ++k) { n = move(bad[k][0], bad[k][1], res); chk(res, n); assert(res[8] == STM_DENIED && res[9] == STM_OP_MOVE); } }
    n = ask(STM_OP_MOVE, 0, "/user/old.bin", 1, res); chk(res, n); assert(res[8] == STM_DENIED);   /* MOVE in a one-path request: no new path */
    mvg = 0; n = move("/user/old.bin", "/user/new.bin", res); chk(res, n); assert(res[8] == STM_NO_GUARD);
    n = ask(STM_OP_LIST, 0, "/nand/emptydir", 1, res); chk(res, n); assert(res[8] == STM_OK);     /* the other operations keep working */
    n = ask(STM_OP_MKDIR, 0, "/user/uploads/new", 1, res); chk(res, n); assert(res[8] == STM_OK);
    mvg = 1;
    /* MOVE: old not a file, target exists, parent missing: nothing renamed */
    n = move("/user/nothing", "/user/new.bin", res); chk(res, n); assert(res[8] == STM_NOT_FILE && (res[18] | res[19] << 8) == 255);
    n = move("/user/deep", "/user/new.bin", res); chk(res, n); assert(res[8] == STM_NOT_FILE);
    n = move("/user/old.bin", "/user/taken.bin", res); chk(res, n); assert(res[8] == STM_EXISTS && find("/user/taken.bin")->size == 9);
    n = move("/user/old.bin", "/user/deep", res); chk(res, n); assert(res[8] == STM_EXISTS);
    n = move("/user/old.bin", "/user/nodir/x.bin", res); chk(res, n); assert(res[8] == STM_OPEN_FAIL && (int)(short)(res[18] | res[19] << 8) == -2);
    assert(mv_calls == 0);
    /* MOVE: a rename that does nothing (-1), one that returns 0 without effect, one that leaves the old file: STM_MOVE_FAIL with its return value */
    mv_mode = 1; n = move("/user/old.bin", "/user/appdata/music/idx.bin", res); chk(res, n); assert(res[8] == STM_MOVE_FAIL && (int)(short)(res[18] | res[19] << 8) == -1 && mv_calls == 1);
    mv_mode = 2; n = move("/user/old.bin", "/user/appdata/music/idx.bin", res); chk(res, n); assert(res[8] == STM_MOVE_FAIL && res[18] == 0 && res[19] == 0 && mv_calls == 2);
    assert(find("/user/old.bin") && !find("/user/appdata/music/idx.bin"));
    mv_mode = 3; n = move("/user/old.bin", "/user/appdata/music/idx.bin", res); chk(res, n); assert(res[8] == STM_MOVE_FAIL && mv_calls == 3);
    slot("/user/appdata/music/idx.bin")->gone = 1;
    /* MOVE that works, then a replay finds nothing */
    mv_mode = 0; n = move("/user/old.bin", "/user/appdata/music/idx.bin", res); chk(res, n);
    assert(res[8] == STM_OK && res[9] == STM_OP_MOVE && mv_calls == 4 && !find("/user/old.bin") && find("/user/appdata/music/idx.bin")->size == 42 && n == STM_RES_HEAD + 4);
    n = move("/user/old.bin", "/user/appdata/music/idx.bin", res); chk(res, n); assert(res[8] == STM_NOT_FILE && mv_calls == 4);
    /* fs_rename guard words */
    assert(stm_mv_guard(mv_rd_ok));
    {   static const fp_u32 at[] = { STM_RENAME_GUARD_ADDR, STM_RENAME_GUARD_ADDR + 4u, STM_RENAME_GUARD_ADDR + 8u, STM_RENAME_GUARD_ADDR + 20u };
        unsigned k; for (k = 0; k < 4; ++k) { mv_bad_at = at[k]; assert(!stm_mv_guard(mv_rd_bad)); } }
    /* HASH: the SHA-256 of 200000 known bytes, sliced over many steps, the file closed exactly once, EOF confirmed */
    {   static StmHash hj; static const stm_u8 want[32] = {0xec,0x0e,0xbf,0x98,0xb6,0xf2,0x95,0x4b,0xf0,0xf7,0xb8,0x39,0x40,0x2b,0x1b,0xa2,0x45,0x99,0x6c,0x39,0xd1,0x8e,0x15,0x54,0x14,0xe9,0x1a,0x2b,0x43,0x53,0xc1,0x57};
        unsigned steps = 0, k; stm_u8 rq2[STM_REQ_SIZE];
        slot("/user/hashme.bin")->gone = 0;
        assert(stm_hash_ok("/user/ota/R390_WEB_FOTA.bin") && stm_hash_ok("/nand/x") && !stm_hash_ok("/user") && !stm_hash_ok("/etc/x") && !stm_hash_ok("/user/../nand"));
        stm_req_build(rq2, 9, STM_OP_HASH, 0, "/user/hashme.bin"); assert(stm_req_parse(rq2, STM_REQ_SIZE, &r) && r.op == STM_OP_HASH);
        assert(stm_hash_begin(&hj, &r, 1, &w) == 0 && hj.live && hk_open);
        assert(stm_hash_pct(&hj) == 0);
        while ((n = stm_hash_step(&hj, &w)) == 0) { assert(++steps < 100 && hj.live && hk_maxread <= MV_CHUNK); }
        assert(steps >= 2 && !hj.live && !hk_open && hk_closed == 1);
        memcpy(res, w.out, n); assert(n == STM_RES_HEAD + 32 + 4 && stm_crc32(res, n - 4) == stm_rd32(res + n - 4) && !memcmp(res, "STR1", 4) && stm_rd32(res + 4) == 9);
        assert(res[8] == STM_OK && res[9] == STM_OP_HASH && (res[16] & STM_F_EOF) && stm_rd32(res + 20) == 200000 && stm_rd32(res + 32) == 200000 && !memcmp(res + 40, want, 32));
        /* a stat size smaller than the content (file grew): the extra byte at EOF fails the job */
        hk_mode = 2; hk_closed = 0; assert(stm_hash_begin(&hj, &r, 1, &w) == 0); while ((n = stm_hash_step(&hj, &w)) == 0) {}
        memcpy(res, w.out, n); assert(res[8] == STM_HASH_FAIL && n == STM_RES_HEAD + 4 && !hk_open && hk_closed == 1 && !hj.live);
        /* read error mid-file */
        hk_mode = 1; hk_at = 5000; hk_closed = 0; assert(stm_hash_begin(&hj, &r, 1, &w) == 0); while ((n = stm_hash_step(&hj, &w)) == 0) {}
        memcpy(res, w.out, n); assert(res[8] == STM_HASH_FAIL && !hk_open && hk_closed == 1);
        /* open fails, missing file, directory, denied path, no guard: answered at once, nothing left open */
        hk_mode = 3; n = stm_hash_begin(&hj, &r, 1, &w); assert(n && w.out[8] == STM_OPEN_FAIL && !hj.live);
        hk_mode = 0; stm_req_build(rq2, 9, STM_OP_HASH, 0, "/user/nothere.bin"); stm_req_parse(rq2, STM_REQ_SIZE, &r); n = stm_hash_begin(&hj, &r, 1, &w); assert(n && w.out[8] == STM_NOT_FILE);
        stm_req_build(rq2, 9, STM_OP_HASH, 0, "/user/hub"); stm_req_parse(rq2, STM_REQ_SIZE, &r); n = stm_hash_begin(&hj, &r, 1, &w); assert(n && w.out[8] == STM_NOT_FILE);
        stm_req_build(rq2, 9, STM_OP_HASH, 0, "/user"); stm_req_parse(rq2, STM_REQ_SIZE, &r); n = stm_hash_begin(&hj, &r, 1, &w); assert(n && w.out[8] == STM_DENIED);
        stm_req_build(rq2, 9, STM_OP_HASH, 0, "/user/hashme.bin"); stm_req_parse(rq2, STM_REQ_SIZE, &r); n = stm_hash_begin(&hj, &r, 0, &w); assert(n && w.out[8] == STM_NO_GUARD && !hk_open);
        /* cancel while running closes the handle; the busy answer carries the other request's seq and op */
        hk_closed = 0; assert(stm_hash_begin(&hj, &r, 1, &w) == 0 && hk_open); stm_hash_step(&hj, &w);
        { StmReq q = r; q.seq = 77; q.op = STM_OP_LIST; n = stm_busy_reply(&q, &w); assert(w.out[8] == STM_BUSY && stm_rd32(w.out + 4) == 77 && w.out[9] == STM_OP_LIST && n == STM_RES_HEAD + 4); }
        stm_hash_cancel(&hj); assert(!hk_open && hk_closed == 1 && !hj.live);
        /* a timeout gives the job up */
        assert(stm_hash_begin(&hj, &r, 1, &w) == 0); hk_clock += STM_HASH_TIMEOUT_MS; n = stm_hash_step(&hj, &w); assert(n && w.out[8] == STM_HASH_FAIL && !hk_open);
        (void)k;
        /* stm_answer never runs HASH (the app dispatches it) */
        stm_req_build(rq2, 9, STM_OP_HASH, 0, "/user/hashme.bin"); stm_req_parse(rq2, STM_REQ_SIZE, &r); stm_answer(&r, 1, 1, 1, &w); assert(w.out[8] == STM_BAD_OP);
    }
    puts("stmfile_test ok");
    return 0;
}
