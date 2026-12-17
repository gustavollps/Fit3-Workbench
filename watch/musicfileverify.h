/* Local stored-file verification job. No remote protocol, no paths, no allocation.
   The trusted caller owns slot selection and supplies a validated local size/read/close
   adapter. A successful digest describes the bytes actually read, not peer identity
   or exclusive access: the caller must exclude concurrent writers for strong guarantees. */
#ifndef MUSICFILEVERIFY_H
#define MUSICFILEVERIFY_H
#include <stdint.h>
#include "musicsha256.h"
#define MV_CHUNK 4096u
enum { MV_IDLE, MV_READING, MV_DONE, MV_FAILED, MV_CANCELLED };
typedef struct {
    void *ctx;
    int (*size)(void *, uint32_t *);
    int (*read)(void *, uint8_t *, unsigned);
    int (*close)(void *); /* 0 = successful close */
} MusicVerifyIo;
typedef struct { MusicSha256 sha; MusicVerifyIo io; unsigned state; uint8_t digest[MSH_DIGEST_BYTES]; } MusicFileVerify;
/* Once the caller transfers ownership of the open handle to begin, every terminal
   path closes it exactly once. The job must be initialized to zero before first use. */
static inline void mv_end(MusicFileVerify *v, unsigned state) {
    if (v->state != MV_READING) return;
    if (v->io.close(v->io.ctx) && state == MV_DONE) state = MV_FAILED;
    if (state != MV_DONE) { msh_abort(&v->sha); memset(v->digest, 0, sizeof v->digest); }
    v->state = state;
}
static inline int mv_begin(MusicFileVerify *v, const MusicVerifyIo *io, uint32_t expected) {
    uint32_t actual;
    if (v->state == MV_READING || !io || !io->size || !io->read || !io->close) return 0;
    v->io = *io; v->state = MV_READING; memset(v->digest, 0, sizeof v->digest);
    if (!msh_begin(&v->sha, expected) || !io->size(io->ctx, &actual) || actual != expected) { mv_end(v, MV_FAILED); return 0; }
    return 1;
}
/* At most one bounded read per call, plus a terminal EOF/size/close check. The
   resident scheduler can call this several times per time slice and then yield. */
static inline unsigned mv_step(MusicFileVerify *v, uint8_t *scratch, unsigned capacity) {
    uint32_t left, actual; unsigned want; int got;
    if (v->state != MV_READING) return v->state;
    if (!scratch || !capacity) { mv_end(v, MV_FAILED); return v->state; }
    left = v->sha.expected - v->sha.bytes;
    if (left) {
        want = left < capacity ? left : capacity; if (want > MV_CHUNK) want = MV_CHUNK;
        got = v->io.read(v->io.ctx, scratch, want);
        if (got <= 0 || (unsigned)got > want || !msh_update(&v->sha, scratch, (unsigned)got)) mv_end(v, MV_FAILED);
        return v->state;
    }
    /* Do not infer EOF from a short read. Check independently observed size again,
       and refuse extra bytes or a read error. Same-size rewrites need writer exclusion. */
    got = v->io.read(v->io.ctx, scratch, 1u);
    if (got != 0 || !v->io.size(v->io.ctx, &actual) || actual != v->sha.expected || !msh_finish(&v->sha, 1, v->digest)) mv_end(v, MV_FAILED);
    else mv_end(v, MV_DONE);
    return v->state;
}
static inline void mv_cancel(MusicFileVerify *v) { mv_end(v, MV_CANCELLED); }
#endif
