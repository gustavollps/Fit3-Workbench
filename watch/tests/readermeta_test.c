/* Host test of readermeta.h: the per-slot meta files the companion writes, the paths, and the folder scan that builds the Reader's list. */
#include <assert.h>
#include <string.h>
#include "../readermeta.h"

static RdMeta files[RD_DOCS];
static int mode[RD_DOCS]; /* 0 absent, 1 file, 2 short */

static int load(void *ctx, unsigned int slot, RdMeta *out) {
    (void)ctx;
    if (mode[slot] == 0) return RD_LOAD_NONE;
    if (mode[slot] == 2) return RD_LOAD_SHORT;
    *out = files[slot];
    return RD_LOAD_OK;
}
static Doc doc(const char *title, unsigned int gen, unsigned int added, unsigned int pages, unsigned int ppc, unsigned int chunks) {
    Doc d; memset(&d, 0, sizeof d);
    d.gen = gen; d.added = added; d.pages = (unsigned short)pages; d.ppc = (unsigned char)ppc; d.chunks = (unsigned char)chunks;
    strcpy(d.title, title);
    return d;
}
static void put(unsigned int slot, const Doc *d) { rd_meta_make(&files[slot], d); mode[slot] = 1; }

int main(void) {
    IndexFile x; Doc d; RdMeta m; char p[RD_PATH_LEN];
    assert(rdm_crc("\0\0\0\0\0\0\0\0" "123456789", 17) == 0xcbf43926u);
    rd_meta_path(p, 0); assert(!strcmp(p, "/user/appdata/reader/m00.bin"));
    rd_meta_path(p, 19); assert(!strcmp(p, "/user/appdata/reader/m19.bin"));
    rd_chunk_path(p, 19, 249); assert(!strcmp(p, "/user/appdata/reader/s19249.bin")); assert(strlen(p) + 1 <= RD_PATH_LEN);

    d = doc("Book", 1, 5, 32, 16, 2);
    rd_meta_make(&m, &d); assert(rd_meta_ok(&m));
    { RdMeta b = m; b.magic ^= 1; assert(!rd_meta_ok(&b)); }
    { RdMeta b = m; b.doc.gen++; assert(!rd_meta_ok(&b)); }
    { RdMeta b = m; b.doc.title[43] = 'x'; b.crc = rdm_crc(&b, sizeof b); assert(!rd_meta_ok(&b)); }
    { Doc e = doc("x", 1, 1, 16, 0, 1); rd_meta_make(&m, &e); assert(!rd_meta_ok(&m)); }
    { Doc e = doc("x", 1, 1, 16, 17, 1); rd_meta_make(&m, &e); assert(!rd_meta_ok(&m)); }
    { Doc e = doc("x", 1, 1, 16, 16, 251); rd_meta_make(&m, &e); assert(!rd_meta_ok(&m)); }
    { Doc e = doc("x", 1, 1, 33, 16, 2); rd_meta_make(&m, &e); assert(!rd_meta_ok(&m)); }
    { Doc e = doc("", 0, 0, 0, 0, 0); rd_meta_make(&m, &e); assert(rd_meta_ok(&m) && rd_doc_empty(&e)); }

    /* first scan of an empty folder reports a change; the second does not */
    memset(&x, 0, sizeof x);
    assert(rd_scan(&x, load, 0) == 1 && x.count == RD_DOCS && x.magic == MAGIC_INDEX);
    assert(rd_scan(&x, load, 0) == 0);

    d = doc("A", 1, 10, 16, 16, 1); put(3, &d);
    d = doc("B", 1, 30, 16, 16, 1); put(7, &d);
    assert(rd_scan(&x, load, 0) == 1 && x.count == RD_DOCS && x.clock == 30);
    assert(!strcmp(x.doc[3].title, "A") && !strcmp(x.doc[7].title, "B"));
    assert(rd_scan(&x, load, 0) == 0);

    /* a short read keeps the previous slot, an invalid file too */
    mode[3] = 2; assert(rd_scan(&x, load, 0) == 0 && !strcmp(x.doc[3].title, "A"));
    mode[3] = 1; files[3].crc ^= 1; assert(rd_scan(&x, load, 0) == 0 && !strcmp(x.doc[3].title, "A"));

    /* a changed file is picked up; an absent one empties the slot */
    d = doc("A2", 2, 10, 16, 16, 1); put(3, &d);
    assert(rd_scan(&x, load, 0) == 1 && !strcmp(x.doc[3].title, "A2"));
    mode[7] = 0; assert(rd_scan(&x, load, 0) == 1 && x.count == RD_DOCS && x.clock == 10 && !x.doc[7].title[0]);
    return 0;
}
