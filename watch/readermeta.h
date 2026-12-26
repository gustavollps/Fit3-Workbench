/* Reader (docs/reader-app.md): the files of the folder READER_DIR (watch/readerdir.h) and how the band builds its document list from them. C99, no libc, no ui.h:
   the band app (reader_app.c) and the host test (tests/readermeta_test.c) share it. All little endian.
   There is no index file to maintain. Each of the RD_DOCS document slots has a fixed meta file mNN.bin (NN 00..19) that the phone writes LAST, after the chunks:
   it is the commit of a document. The band probes the RD_DOCS meta files and builds the list in RAM (rd_scan); a meta file that does not validate is not a document.
     mNN.bin     RdMeta, RD_META_BYTES: "RDM1", crc32 of the bytes from offset 8, then the 64-byte Doc record
     sSSCCC.bin  chunk CCC of slot SS (RD_CHUNKS at most per slot), written by the phone, emptied (not deleted: the band cannot unlink) by the band when the document is gone
     state.bin   StateFile, band-owned (last page, opened, deleted flags)
   Slot rewrite protocol (the phone): 1. write mNN.bin with a new gen, pages 0 and DOC_BUSY (the band stops emptying that slot's chunks and does not list it);
   2. write the chunks; 3. write mNN.bin with the final Doc (pages > 0, flags 0). A removed document is mNN.bin with pages 0 and flags 0.
   Doc, IndexFile and the chunk format were fit3-reader's (band/reader.c, z4hida1i, Apache-2.0); the meta files replace its index.bin. */
#ifndef FIT3_READERMETA_H
#define FIT3_READERMETA_H
#include "readerdir.h"

#define RD_DOCS 20u
#define RD_CHUNKS 250u             /* the most chunk files a slot can have: with RD_DOCS, the hard cap on the folder's file count */
#define RD_PPC_MAX 16u             /* pages per chunk file */
#define DOC_BUSY 2u                /* Doc.flags: the phone is writing this slot, hands off */
#define MAGIC_META 0x314d4452u     /* "RDM1" */
#define MAGIC_INDEX 0x31584452u    /* "RDX1" (the in-RAM list, never a file) */
#define RD_META_BYTES 72u
#define RD_PATH_LEN 40u            /* room for READER_DIR "/sSSCCC.bin" */

typedef struct { unsigned int gen, bytes /* of a slot without pages: what it may still hold */, added; unsigned short pages; unsigned char ppc, hw, chunks, kind, flags, pad; char title[44]; } Doc;
typedef struct { unsigned int magic, crc; Doc doc; } RdMeta;
typedef struct { unsigned int magic, crc, clock, count; Doc doc[RD_DOCS]; } IndexFile;
typedef char check_doc[sizeof(Doc) == 64 ? 1 : -1];
typedef char check_meta[sizeof(RdMeta) == RD_META_BYTES ? 1 : -1];
typedef char check_index[sizeof(IndexFile) == 1296 ? 1 : -1];

/* zlib-compatible CRC-32 of the [size] bytes of a file after its first 8 */
static __attribute__((unused)) unsigned int rdm_crc(const void *file, unsigned int size) {
    const unsigned char *p = (const unsigned char *)file + 8; unsigned int n = size - 8u, c = 0xffffffffu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (unsigned int)-(int)(c & 1u)); }
    return ~c;
}
static __attribute__((unused)) char *rd_put_num(char *o, unsigned int v, unsigned int digits) {
    unsigned int i; for (i = digits; i; i--) { o[i - 1] = (char)('0' + v % 10u); v /= 10u; } return o + digits;
}
static __attribute__((unused)) char *rd_put_str(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }
/* o must hold RD_PATH_LEN bytes */
static __attribute__((unused)) void rd_meta_path(char *o, unsigned int slot) { o = rd_put_str(o, READER_DIR "/m"); o = rd_put_num(o, slot, 2); rd_put_str(o, ".bin"); }
static __attribute__((unused)) void rd_chunk_path(char *o, unsigned int slot, unsigned int chunk) {
    o = rd_put_str(o, READER_DIR "/s"); o = rd_put_num(o, slot, 2); o = rd_put_num(o, chunk, 3); rd_put_str(o, ".bin");
}
static __attribute__((unused)) int rd_doc_ok(const Doc *d) {
    if (d->title[43] || d->chunks > RD_CHUNKS) return 0;
    return !d->pages || (d->ppc && d->ppc <= RD_PPC_MAX && d->pages <= (unsigned int)d->ppc * d->chunks);
}
static __attribute__((unused)) int rd_meta_ok(const RdMeta *m) { return m->magic == MAGIC_META && rdm_crc(m, sizeof *m) == m->crc && rd_doc_ok(&m->doc); }
static __attribute__((unused)) void rd_meta_make(RdMeta *m, const Doc *d) { m->magic = MAGIC_META; m->doc = *d; m->crc = rdm_crc(m, sizeof *m); }
static __attribute__((unused)) int rd_doc_same(const Doc *a, const Doc *b) {
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b; unsigned int i;
    for (i = 0; i < sizeof(Doc); i++) if (p[i] != q[i]) return 0;
    return 1;
}
static __attribute__((unused)) int rd_doc_empty(const Doc *d) { const unsigned char *p = (const unsigned char *)d; unsigned int i; for (i = 0; i < sizeof(Doc); i++) if (p[i]) return 0; return 1; }

/* Loader of one meta file: RD_LOAD_NONE the file does not exist, RD_LOAD_OK all RD_META_BYTES read, RD_LOAD_SHORT anything else (a write in progress). */
#define RD_LOAD_NONE 0
#define RD_LOAD_OK 1
#define RD_LOAD_SHORT 2
typedef int (*RdLoad)(void *ctx, unsigned int slot, RdMeta *out);
/* Seals the list in RAM: magic, count, clock (the newest "added"), and the crc that tells whether it changed. */
static __attribute__((unused)) void rd_index_seal(IndexFile *x) {
    unsigned int i; x->magic = MAGIC_INDEX; x->count = RD_DOCS; x->clock = 0;
    for (i = 0; i < RD_DOCS; i++) if (x->doc[i].added > x->clock) x->clock = x->doc[i].added;
    x->crc = rdm_crc(x, sizeof *x);
}
/* Probes the RD_DOCS meta files into [x]. A missing file is an empty slot; a file that is mid-write or invalid keeps the slot as it was (the phone finishes it, the
   next scan sees it). Returns 1 when the list changed (always on the first scan, magic 0). */
static __attribute__((unused)) int rd_scan(IndexFile *x, RdLoad load, void *ctx) {
    unsigned int i, was = x->crc, first = !x->magic; RdMeta m;
    for (i = 0; i < RD_DOCS; i++) {
        int k = load(ctx, i, &m);
        if (k == RD_LOAD_NONE) { unsigned char *p = (unsigned char *)&x->doc[i]; unsigned int j; for (j = 0; j < sizeof(Doc); j++) p[j] = 0; }
        else if (k == RD_LOAD_OK && rd_meta_ok(&m)) x->doc[i] = m.doc;
    }
    rd_index_seal(x);
    return first || x->crc != was;
}
#endif
