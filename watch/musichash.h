/* Batch stored-file hash request/result codec and queue. Pure C, no I/O, no allocation.
   The phone writes a v2 request (MRF2) to MRF_PATH naming up to MH_MAX_SLOTS slots; the band
   hashes each stored slot file to its own EOF and publishes MH_RES_PATH. The request carries
   no sizes: the band reports the size it measured. The result image in the caller's buffer IS
   the queue state, so it can be written out (valid CRC) at any point for partial results.
   Formats: docs/band-data-paths.md, "Batch hash request and result". */
#ifndef MUSICHASH_H
#define MUSICHASH_H
#include <stdint.h>
#include <string.h>
#include "musicrefresh.h"
#include "musicfileverify.h"

#define MH_REQ_MAGIC "MRF2"
#define MH_TOKEN_BYTES 8u            /* same width and offset (4) as the MRF1 token */
#define MH_MAX_SLOTS 32u
#define MH_REQ_HEADER 16u            /* magic[4], token[8], count, 3 reserved zero */
#define MH_REQ_MAX_BYTES (MH_REQ_HEADER + MH_MAX_SLOTS + 4u)
#define MH_RES_PATH "/user/musichash.bin"
#define MH_RES_MAGIC "MHSH"
#define MH_RES_VERSION 1u
#define MH_RES_HEADER 16u            /* magic[4], version, count, flags, reserved, token[8] */
#define MH_ENTRY 40u                 /* slot, status, 2 reserved, size u32 LE, sha256[32] */
#define MH_RES_BYTES (MH_RES_HEADER + MH_MAX_SLOTS * MH_ENTRY + 4u) /* always written whole */
#define MH_FLAG_COMPLETE 1u          /* every entry is DONE or FAILED */
enum { MH_PENDING = 0, MH_DONE = 1, MH_FAILED = 2, MH_BUSY = 3 };
typedef char mh_res_fits_lg_buf[MH_RES_BYTES <= 2048u ? 1 : -1];
typedef char mh_token_width[MH_TOKEN_BYTES == MRF_BYTES - 4u ? 1 : -1];

typedef struct { uint8_t token[MH_TOKEN_BYTES]; unsigned count; uint8_t slots[MH_MAX_SLOTS]; } MhRequest;

/* Same CRC-32 (reflected, 0xedb88320) and little-endian layout as musiclists.h ml_crc/ml_u32;
   kept local so this header does not pull in ml_parse and its unused-function warnings. */
static inline uint32_t mh_crc(const uint8_t *p, unsigned n) {
    uint32_t c = ~0u; unsigned i; while (n--) { c ^= *p++; for (i = 0; i < 8; i++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); } return ~c;
}
static inline uint32_t mh_u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }
static inline void mh_put32(uint8_t *p, uint32_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }

/* Strict: exact length (no truncation, no trailing bytes), magic, zero reserved bytes, count cap,
   slot < 255, unique slots, CRC-32 over everything before the trailer. 0 = reject. */
static inline int mh_req_parse(const uint8_t *p, unsigned n, MhRequest *out) {
    unsigned count, i, j;
    if (!p || !out || n < MH_REQ_HEADER + 4u || memcmp(p, MH_REQ_MAGIC, 4)) return 0;
    count = p[12];
    if (count > MH_MAX_SLOTS || p[13] || p[14] || p[15] || n != MH_REQ_HEADER + count + 4u) return 0;
    if (mh_crc(p, n - 4u) != mh_u32(p + n - 4u)) return 0;
    for (i = 0; i < count; i++) {
        if (p[MH_REQ_HEADER + i] >= 255u) return 0;
        for (j = 0; j < i; j++) if (p[MH_REQ_HEADER + j] == p[MH_REQ_HEADER + i]) return 0;
    }
    memcpy(out->token, p + 4, MH_TOKEN_BYTES); out->count = count;
    memcpy(out->slots, p + MH_REQ_HEADER, count);
    return 1;
}
/* Host/test encoder (the phone owns the real one). Returns bytes written, 0 on bad input. */
static inline unsigned mh_req_build(uint8_t *out, unsigned cap, const uint8_t *token, const uint8_t *slots, unsigned count) {
    unsigned n = MH_REQ_HEADER + count + 4u; MhRequest check;
    if (!out || !token || (count && !slots) || count > MH_MAX_SLOTS || cap < n) return 0;
    memcpy(out, MH_REQ_MAGIC, 4); memcpy(out + 4, token, MH_TOKEN_BYTES);
    out[12] = (uint8_t)count; out[13] = out[14] = out[15] = 0;
    if (count) memcpy(out + MH_REQ_HEADER, slots, count);
    mh_put32(out + n - 4u, mh_crc(out, n - 4u));
    return mh_req_parse(out, n, &check) ? n : 0;
}

static inline uint8_t *mh_entry(uint8_t *r, unsigned i) { return r + MH_RES_HEADER + i * MH_ENTRY; }
/* Recompute flags and CRC; the buffer is then a complete MH_RES_BYTES file image. */
static inline unsigned mh_seal(uint8_t *r) {
    unsigned i, complete = 1;
    for (i = 0; i < r[5]; i++) { uint8_t st = mh_entry(r, i)[1]; if (st != MH_DONE && st != MH_FAILED) complete = 0; }
    r[6] = complete ? MH_FLAG_COMPLETE : 0;
    mh_put32(r + MH_RES_BYTES - 4u, mh_crc(r, MH_RES_BYTES - 4u));
    return MH_RES_BYTES;
}
/* r must hold MH_RES_BYTES (e.g. the engine's 2 KiB lg_buf). Every entry starts PENDING. */
static inline void mh_res_init(uint8_t *r, const MhRequest *q) {
    unsigned i;
    memset(r, 0, MH_RES_BYTES); memcpy(r, MH_RES_MAGIC, 4);
    r[4] = MH_RES_VERSION; r[5] = (uint8_t)q->count; memcpy(r + 8, q->token, MH_TOKEN_BYTES);
    for (i = 0; i < q->count; i++) mh_entry(r, i)[0] = q->slots[i];
    mh_seal(r);
}
/* Index of the first PENDING entry, or -1. BUSY entries wait for mh_retry_busy. */
static inline int mh_next(const uint8_t *r) {
    unsigned i; for (i = 0; i < r[5]; i++) if (r[MH_RES_HEADER + i * MH_ENTRY + 1] == MH_PENDING) return (int)i;
    return -1;
}
static inline uint8_t mh_slot(const uint8_t *r, unsigned i) { return r[MH_RES_HEADER + i * MH_ENTRY]; }
static inline void mh_set(uint8_t *r, unsigned i, uint8_t status, uint32_t size, const uint8_t *digest) {
    uint8_t *e;
    if (i >= r[5]) return;
    e = mh_entry(r, i); e[1] = status; mh_put32(e + 4, size);
    if (digest) memcpy(e + 8, digest, MSH_DIGEST_BYTES); else memset(e + 8, 0, MSH_DIGEST_BYTES);
    mh_seal(r);
}
static inline void mh_mark_done(uint8_t *r, unsigned i, uint32_t size, const uint8_t *digest) { if (digest) mh_set(r, i, MH_DONE, size, digest); }
static inline void mh_mark_failed(uint8_t *r, unsigned i) { mh_set(r, i, MH_FAILED, 0, 0); }
static inline void mh_mark_busy(uint8_t *r, unsigned i) { mh_set(r, i, MH_BUSY, 0, 0); }
static inline void mh_retry_busy(uint8_t *r) {
    unsigned i; for (i = 0; i < r[5]; i++) if (mh_entry(r, i)[1] == MH_BUSY) mh_entry(r, i)[1] = MH_PENDING;
    mh_seal(r);
}
/* Reader-side check of a whole result image (host tests; the phone has its own decoder).
   token may be NULL to skip the echo check. Non-DONE entries and unused entries must be zero. */
static inline int mh_res_valid(const uint8_t *r, unsigned n, const uint8_t *token) {
    unsigned i, j; static const uint8_t zero[MH_ENTRY];
    if (!r || n != MH_RES_BYTES || memcmp(r, MH_RES_MAGIC, 4) || r[4] != MH_RES_VERSION || r[5] > MH_MAX_SLOTS || r[7]) return 0;
    if (mh_crc(r, n - 4u) != mh_u32(r + n - 4u) || (token && memcmp(r + 8, token, MH_TOKEN_BYTES))) return 0;
    for (i = 0; i < MH_MAX_SLOTS; i++) {
        const uint8_t *e = r + MH_RES_HEADER + i * MH_ENTRY;
        if (i >= r[5]) { if (memcmp(e, zero, MH_ENTRY)) return 0; continue; }
        if (e[0] >= 255u || e[1] > MH_BUSY || e[2] || e[3]) return 0;
        if (e[1] != MH_DONE && memcmp(e + 4, zero, MH_ENTRY - 4u)) return 0;
        for (j = 0; j < i; j++) if (r[MH_RES_HEADER + j * MH_ENTRY] == e[0]) return 0;
    }
    return 1;
}
/* Start hashing one opened slot file to its own EOF: the size is the band's measurement,
   re-checked at EOF by mv_step. Ownership of the handle passes in; every failure closes it. */
static inline int mh_hash_begin(MusicFileVerify *v, const MusicVerifyIo *io) {
    uint32_t n;
    if (!v || !io || !io->size || !io->read || !io->close) return 0;
    if (v->state == MV_READING || !io->size(io->ctx, &n)) { io->close(io->ctx); return 0; }
    return mv_begin(v, io, n);
}
/* Record a terminal job into entry i. A cancelled job (engine needed the band) becomes BUSY. */
static inline void mh_hash_record(uint8_t *r, unsigned i, const MusicFileVerify *v) {
    if (v->state == MV_DONE) mh_mark_done(r, i, v->sha.bytes, v->digest);
    else if (v->state == MV_CANCELLED) mh_mark_busy(r, i);
    else if (v->state == MV_FAILED) mh_mark_failed(r, i);
}

/* ---- engine policy (watch/music_app.c eng_poll / eng_hash); docs/music-app.md "Batch hash worker" ----
   Idle cost: the request file is read every MRF_POLL_MS, as the MRF1 hint always was. Only a NEW valid
   MRF2 token opens a fast window (MH_FAST_POLL_MS for MH_FAST_WINDOW_MS after the latest new token); a
   new MRF1 (the phone's end-of-batch refresh) or the window's end returns to MRF_POLL_MS. */
#define MH_FAST_POLL_MS 2000u
#define MH_FAST_WINDOW_MS 60000u
#define MH_SLICE_MS 12u               /* one engine step hashes at most this long (as MRF_SCAN_MS) ... */
#define MH_SLICE_READS 8u             /* ... and at most this many reads, then the engine sleeps its 10 ms */
#define MH_SLOT_TIMEOUT_MS 120000u    /* a slot not finished by then is cancelled (BUSY), as the probe's deadline */
#define MH_BATCH_BYTES 4u             /* token[0..3] = phone batch id, token[4..7] = request sequence */
typedef char mh_policy_fast[MH_FAST_POLL_MS < MRF_POLL_MS && MH_FAST_WINDOW_MS >= MRF_POLL_MS ? 1 : -1];
static inline int mh_fast_active(uint32_t now, int fast, uint32_t since) { return fast && now - since < MH_FAST_WINDOW_MS; }
static inline uint32_t mh_poll_ms(uint32_t now, int fast, uint32_t since) { return mh_fast_active(now, fast, since) ? MH_FAST_POLL_MS : MRF_POLL_MS; }
static inline int mh_poll_due(uint32_t now, uint32_t polled, int fast, uint32_t since) { return now - polled >= mh_poll_ms(now, fast, since); }

/* What a read of MRF_PATH asks for. Only a token not seen before counts; anything malformed is nothing. */
enum { MH_REQ_NONE = 0, MH_REQ_MRF1 = 1, MH_REQ_MRF2 = 2 };
static inline unsigned mh_classify(const uint8_t *p, unsigned n, const uint8_t *seen_mrf1, const uint8_t *seen_token, MhRequest *q) {
    if (mrf_valid(p, n)) return memcmp(p, seen_mrf1, MRF_BYTES) ? MH_REQ_MRF1 : MH_REQ_NONE;
    if (mh_req_parse(p, n, q)) return memcmp(q->token, seen_token, MH_TOKEN_BYTES) ? MH_REQ_MRF2 : MH_REQ_NONE;
    return MH_REQ_NONE;
}
/* The phone's requests are cumulative within a batch (same batch id). DONE entries of the previous
   image of the same batch are copied for slots the new request still names, so a slot is hashed once
   per batch; the phone never rewrites a slot it named until its batch ends. Different batch: nothing. */
static inline unsigned mh_res_carry(uint8_t *dst, const uint8_t *src) {
    unsigned i, j, n = 0;
    if (memcmp(dst + 8, src + 8, MH_BATCH_BYTES) || src[5] > MH_MAX_SLOTS) return 0;
    for (i = 0; i < dst[5]; i++) for (j = 0; j < src[5]; j++) {
        const uint8_t *e = src + MH_RES_HEADER + j * MH_ENTRY;
        if (e[0] == mh_slot(dst, i) && e[1] == MH_DONE) { memcpy(mh_entry(dst, i), e, MH_ENTRY); n++; break; }
    }
    mh_seal(dst);
    return n;
}
/* Index of the entry naming slot, or -1 (a running job keeps going when the new request still names it). */
static inline int mh_find(const uint8_t *r, unsigned slot) {
    unsigned i; for (i = 0; i < r[5]; i++) if (mh_slot(r, i) == slot) return (int)i;
    return -1;
}
/* The engine must give the band back (or cannot hash at all): every PENDING entry becomes BUSY. */
static inline void mh_busy_all(uint8_t *r) {
    unsigned i; for (i = 0; i < r[5]; i++) if (mh_entry(r, i)[1] == MH_PENDING) mh_entry(r, i)[1] = MH_BUSY;
    mh_seal(r);
}
#endif
