#ifndef FIT3_STMHASH_H
#define FIT3_STMHASH_H
/* Storage manager HASH job (docs/storage-manager.md "HASH"): SHA-256 of one whole file, read in slices over many UI ticks, answered when it ends. Read only; writes no file but the one
   fixed result STM_RES_PATH, once, at the end (a second request meanwhile gets STM_BUSY). Reuses the Music engine's streaming SHA-256 and verify job (musicfileverify.h: the byte count
   must match the stat size and one more read must return 0 before a digest is accepted). Include after stmfile.h and <string.h>; define first:
   STM_FOPEN(path) -> fd (<0 failed), STM_FREAD(fd, buf, n) -> bytes (<=0 end or error), STM_FCLOSE(fd) -> 0 ok, STM_NOW() -> milliseconds (wraps; differences only). */
#include "musicfileverify.h"

#define STM_HASH_SLICE_MS 25u         /* one tick reads at most this long ... */
#define STM_HASH_SLICE_READS 16u      /* ... and at most this many chunks */
#define STM_HASH_TIMEOUT_MS (45u * 60u * 1000u)   /* the job is given up (STM_HASH_FAIL) after this long */

typedef struct {
    MusicFileVerify v; int fd, live; fp_u32 seq, size, t0; stm_u16 offset;
    stm_u8 buf[MV_CHUNK];
} StmHash;

/* 1 when [p] may be hashed: any path stm_path_ok accepts that names a file (the kind is checked at start). Nothing is written, so no folder rule applies. */
STM_FN int stm_hash_ok(const char *p) { return stm_path_ok(p) && stm_len(p) > 5u; }

static int stm_h_size(void *c, uint32_t *s) { *s = ((StmHash *)c)->size; return 1; }
static int stm_h_read(void *c, uint8_t *b, unsigned n) { return (int)STM_FREAD(((StmHash *)c)->fd, b, n); }
static int stm_h_close(void *c) { StmHash *h = (StmHash *)c; int fd = h->fd; h->fd = -1; return (int)STM_FCLOSE(fd); }

STM_FN unsigned stm_hash_reply(StmHash *h, StmWork *w, unsigned status, unsigned flags, int code) {
    StmOut o; unsigned i;
    for (i = 0; i < sizeof o; ++i) ((stm_u8 *)&o)[i] = 0;
    o.seq = h->seq; o.op = STM_OP_HASH; o.offset = h->offset; o.status = (stm_u8)status; o.flags = (stm_u16)flags; o.code = code;
    if (status == STM_OK) {
        for (i = 0; i < STM_DIGEST_BYTES; ++i) o.digest[i] = h->v.digest[i];
        o.dsize_lo = h->v.sha.bytes; o.rec_visited = h->size; o.rec_sum = STM_NOW() - h->t0;
    }
    return stm_encode(w, &o);
}

/* Starts the job for the parsed HASH request [r]. Returns the length of an answer already in [w->out] (a refusal: the job did not start), or 0 when it runs. [guard] is the firmware guard. */
STM_FN unsigned stm_hash_begin(StmHash *h, const StmReq *r, int guard, StmWork *w) {
    fp_u32 sz = 0; unsigned k; MusicVerifyIo io;
    h->live = 0; h->seq = r->seq; h->offset = r->offset; h->fd = -1;
    if (!guard) return stm_hash_reply(h, w, STM_NO_GUARD, 0, 0);
    if (!stm_hash_ok(r->path)) return stm_hash_reply(h, w, STM_DENIED, 0, 0);
    k = stm_kind(r->path, w->st, &sz);
    if (k != 2u) return stm_hash_reply(h, w, STM_NOT_FILE, 0, (int)(STM_STAT(r->path, w->st) & 0xff));
    h->size = sz; h->t0 = STM_NOW();
    memset(&h->v, 0, sizeof h->v);
    h->fd = STM_FOPEN(r->path);
    if (h->fd < 0) return stm_hash_reply(h, w, STM_OPEN_FAIL, 0, h->fd);
    io.ctx = h; io.size = stm_h_size; io.read = stm_h_read; io.close = stm_h_close;
    if (!mv_begin(&h->v, &io, sz)) return stm_hash_reply(h, w, STM_HASH_FAIL, 0, (int)h->v.state);   /* too big for the hasher: the handle is closed */
    h->live = 1;
    return 0;
}

/* One slice of work. Returns the length of the final answer in [w->out] when the job ended (live = 0 then), else 0. */
STM_FN unsigned stm_hash_step(StmHash *h, StmWork *w) {
    fp_u32 t = STM_NOW(), n = 0; unsigned k;
    if (!h->live) return 0;
    if (t - h->t0 >= STM_HASH_TIMEOUT_MS) mv_cancel(&h->v);
    for (k = 0; k < STM_HASH_SLICE_READS && h->v.state == MV_READING; ++k) {
        mv_step(&h->v, h->buf, sizeof h->buf);
        if (STM_NOW() - t >= STM_HASH_SLICE_MS) break;
    }
    if (h->v.state == MV_READING) return 0;
    h->live = 0;
    n = h->v.state == MV_DONE ? stm_hash_reply(h, w, STM_OK, STM_F_EOF, 0) : stm_hash_reply(h, w, STM_HASH_FAIL, 0, (int)h->v.state);
    return n;
}
/* Percent done (0..100) of a running job. */
STM_FN unsigned stm_hash_pct(const StmHash *h) { { fp_u32 u = h->size / 100u; return u ? (unsigned)(h->v.sha.bytes / u) : 0u; }   /* 32-bit maths only: no libgcc */ }
/* The app closes: ends a running job without an answer and closes the handle. */
STM_FN void stm_hash_cancel(StmHash *h) { if (h->live) { mv_cancel(&h->v); h->live = 0; } }

/* The answer to a request that arrives while a job runs: STM_BUSY, nothing else touched. */
STM_FN unsigned stm_busy_reply(const StmReq *r, StmWork *w) {
    StmOut o; unsigned i;
    for (i = 0; i < sizeof o; ++i) ((stm_u8 *)&o)[i] = 0;
    o.seq = r->seq; o.op = r->op; o.offset = r->offset; o.status = STM_BUSY;
    return stm_encode(w, &o);
}
#endif
