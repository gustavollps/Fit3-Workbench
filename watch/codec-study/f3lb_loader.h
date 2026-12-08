/* F3LB library loader (format: f3lb.py, docs/band-storage.md "Libraries and services"): the checks and the relocation the benchmark app runs before it calls
   into a code library. Freestanding, no dependencies beyond <stdint.h>, so the host unit test compiles the very same code. */
#ifndef F3LB_LOADER_H
#define F3LB_LOADER_H
#include <stdint.h>

#define LB_HDR 64u
#define LB_LINK_BASE 0x40000000u               /* the address the image was linked at (same constant as F3X_LINK_BASE) */
enum { LB_OK = 0, LB_SHORT, LB_MAGIC, LB_HCRC, LB_VERSION, LB_ABI, LB_ID, LB_SIZES, LB_PCRC, LB_RESERVED, LB_RELOC };

typedef struct LbInfo { uint32_t image_off, image_size, app_off, reloc_off, reloc_len; } LbInfo;

static uint32_t lb_rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void lb_wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
/* zlib-compatible CRC-32 (bitwise, small) */
static uint32_t lb_crc32(const uint8_t *p, uint32_t n) {
    uint32_t c = 0xffffffffu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(c & 1u)); }
    return ~c;
}
static int lb_id_is(const uint8_t *id16, const char *want) {     /* id is 16 bytes, NUL padded */
    uint32_t i; for (i = 0; i < 16; i++) { char w = *want ? *want++ : 0; if (id16[i] != (uint8_t)w) return 0; }
    return !*want;
}
/* Validates a whole library file in memory: header (magic, version 1, ABI, id, reserved zero, header CRC), sizes (payload = image + relocation list = file - 64,
   image a multiple of 4 and at least 16 bytes, anchor offset a word inside the image, at most `max_file` bytes) and the payload CRC. Returns LB_OK or a reason. */
static int lb_check(const uint8_t *f, uint32_t len, const char *id, uint32_t abi, uint32_t max_file, LbInfo *out) {
    uint32_t psize, isize, aoff, rlen, i;
    if (len < LB_HDR || len > max_file) return LB_SHORT;
    if (f[0] != 'F' || f[1] != '3' || f[2] != 'L' || f[3] != 'B') return LB_MAGIC;
    if (lb_crc32(f, 60) != lb_rd32(f + 60)) return LB_HCRC;
    if ((f[4] | (uint32_t)f[5] << 8) != 1u) return LB_VERSION;
    if ((f[6] | (uint32_t)f[7] << 8) != abi) return LB_ABI;
    if (!lb_id_is(f + 8, id)) return LB_ID;
    for (i = 44; i < 60; i++) if (f[i]) return LB_RESERVED;
    psize = lb_rd32(f + 24); isize = lb_rd32(f + 32); aoff = lb_rd32(f + 36); rlen = lb_rd32(f + 40);
    if (psize != len - LB_HDR || isize > psize || rlen != psize - isize || (isize & 3u) || isize < 16u || (aoff & 3u) || aoff >= isize) return LB_SIZES;
    if (lb_crc32(f + LB_HDR, psize) != lb_rd32(f + 28)) return LB_PCRC;
    out->image_off = LB_HDR; out->image_size = isize; out->app_off = aoff; out->reloc_off = LB_HDR + isize; out->reloc_len = rlen;
    return LB_OK;
}
/* Adds `delta` (image address minus LB_LINK_BASE) to every word the relocation list names: delta varints of word gaps, the .f3x algorithm (watch/musicsvc.h f3x_relocate). */
static int lb_relocate(uint8_t *img, uint32_t size, const uint8_t *rel, uint32_t rel_len, uint32_t delta) {
    uint32_t i = 0, pos = 0;
    while (i < rel_len) {
        uint32_t v = 0, sh = 0;
        for (;;) { uint8_t b; if (i >= rel_len || sh > 28u) return -1; b = rel[i++]; v |= (uint32_t)(b & 0x7fu) << sh; sh += 7u; if (!(b & 0x80u)) break; }
        if (v > size / 4u) return -1;
        pos += v * 4u; if (pos + 4u > size) return -1;
        lb_wr32(img + pos, lb_rd32(img + pos) + delta);
    }
    return 0;
}
#endif
