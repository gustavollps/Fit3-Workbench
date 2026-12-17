/* Bounded, band-published Music metadata snapshot (NOT an authorization or integrity record).
   Fixed slots, little endian, full-file CRC32. No remote paths or hash requests.
   No failed open is classified as absent. No large-file size is inferred from its header. */
#ifndef MUSICINDEX_H
#define MUSICINDEX_H
#include <stdint.h>
#include <string.h>
#include "musicpage.h"
#include "sbc_file.h"
#include "musiclists.h"
#define MI_PATH "/user/musicidx.bin"
#define MI_HEADER 16u
#define MI_VERSION 2u
#define MI_TOKEN_BYTES 8u
#define MI_RECORD 96u
#define MI_BYTES (MI_HEADER + MP_SLOTS * MI_RECORD + 4u)
#define MI_MAX_BYTES (24u * 1024u)
#define MI_UNKNOWN_SIZE 0xffffffffu
#define MI_PREFIX ML_PREFIX
#define MI_CHUNK 256u
/* AZA3 file-size routine (guarded by stock instruction checks in music_app.c; the batch hash already depends on it, one band match
   recorded in docs/band-data-paths.md). On: the index records exact sizes, so an 8-byte "F3SB-GON" slot is MI_TOMBSTONE and the phone
   can pick cleared slots from a fresh index. Where the guard fails the sizes stay unknown (MI_SHORT). */
#ifndef MI_EXPERIMENTAL_LOCAL_SIZE
#define MI_EXPERIMENTAL_LOCAL_SIZE 1
#endif
enum { MI_UNKNOWN, MI_SHORT, MI_HEADER_OK, MI_OTHER, MI_TOMBSTONE };
typedef char mi_size_check[MI_BYTES <= MI_MAX_BYTES ? 1 : -1];
/* Each slot record: state, fingerprint-valid, two reserved bytes, size (or unknown),
   exact first 80 bytes (zero for non-header states), the two existing prefix hashes.
   MI_HEADER_OK means only a structurally plausible header, not a verified payload. */
static inline uint8_t *mi_record(uint8_t *p, unsigned slot) { return p + MI_HEADER + slot * MI_RECORD; }
static inline void mi_begin(uint8_t *p) {
    memset(p, 0, MI_BYTES); memcpy(p, "F3MI", 4); p[4] = MI_VERSION; p[5] = MI_RECORD;
    p[6] = MP_SLOTS; p[7] = MP_SLOTS >> 8;
}
/* A token is only an advisory correlation with a scan requested by the companion.
   Capture it before the first slot is read. A zero token means no request observed. */
static inline void mi_token(uint8_t *p, const uint8_t *token) { memcpy(p + 8, token, MI_TOKEN_BYTES); }
static inline void mi_set(uint8_t *r, unsigned state, uint32_t size, const uint8_t *hdr, int fp, uint32_t a, uint32_t b) {
    memset(r, 0, MI_RECORD); r[0] = (uint8_t)state; r[1] = (uint8_t)(fp != 0);
    sbf_put32(r + 4, size);
    if (hdr) memcpy(r + 8, hdr, SBF_HEADER_SIZE);
    if (fp) { sbf_put32(r + 88, a); sbf_put32(r + 92, b); }
}
static inline uint32_t mi_finish(uint8_t *p) { uint32_t c = ml_crc(p, MI_BYTES - 4u); sbf_put32(p + MI_BYTES - 4u, c); return c; }
/* Sequential prefix read. The YAFFS read path can return zero after a failed data read,
   so zero alone does NOT establish length or an exact tombstone. Only an independent
   size observation may give a size; the caller must recheck it before closing. */
typedef int (*MiRead)(void *, uint8_t *, unsigned);
static inline int mi_inspect(uint8_t *r, MiRead read, void *ctx, uint8_t *hdr, uint32_t size) {
    uint8_t buf[MI_CHUNK]; unsigned n = 0, i, want, goal = size < MI_PREFIX ? size : MI_PREFIX, state = MI_UNKNOWN; int got, fp = 0;
    uint32_t a = 2166136261u, b = 0x9e3779b9u, rsize = MI_UNKNOWN_SIZE; SbfInfo in;
    /* Every outcome writes the record once, at `out` (one mi_set keeps the inlined band image small). */
    if (size != MI_UNKNOWN_SIZE && size > SBF_SLOT_BYTES) goto out;
    while (n < goal) {
        want = goal - n; if (want > sizeof buf) want = sizeof buf;
        got = read(ctx, buf, want);
        if (got < 0 || (unsigned)got > want) goto out;
        if (!got) break;
        for (i = 0; i < (unsigned)got; ++i) {
            if (n+i < SBF_HEADER_SIZE) hdr[n+i] = buf[i];
            a = (a ^ buf[i])*16777619u; b = (b ^ buf[i])*16777619u;
        }
        n += (unsigned)got;
    }
    if (size != MI_UNKNOWN_SIZE && n != goal) goto out;
    rsize = size;
    if (size == 8u && n == 8u && !memcmp(hdr, "F3SB-GON", 8)) { state = MI_TOMBSTONE; rsize = n; }
    else if (n < SBF_HEADER_SIZE) state = MI_SHORT;
    else if (!sbf_parse_header(hdr, size == MI_UNKNOWN_SIZE ? SBF_SLOT_BYTES : size, &in)) { state = MI_HEADER_OK; fp = n == MI_PREFIX || size != MI_UNKNOWN_SIZE; }
    else state = MI_OTHER;
out:
    mi_set(r, state, rsize, state == MI_HEADER_OK ? hdr : 0, fp, a, b);
    return state == MI_HEADER_OK;
}
#endif
