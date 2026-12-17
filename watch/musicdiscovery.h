/* Staged, header-only playback discovery. This is NOT a storage inventory: failed opens,
   truncation beyond the header and actual sizes need a separate validated filesystem API. */
#ifndef MUSICDISCOVERY_H
#define MUSICDISCOVERY_H
#include <stdint.h>
#include <string.h>
#include "musicpage.h"
#include "sbc_file.h"

typedef struct {
    unsigned next, count, miss;
    uint32_t sum;
    uint8_t slots[MP_SLOTS], groups[(MP_SLOTS + 7u) / 8u], bitpool[2];
} MusicDiscovery;

static inline void md_begin(MusicDiscovery *d) {
    memset(d, 0, sizeof *d); d->sum = 0x811c9dc5u;
}
/* Consume exactly one slot in increasing order. A null header is a failed/short read, never a playable track.
   The initial scan can use mp_scan_step separately; a complete discovery consumes all MP_SLOTS. */
static inline void md_step(MusicDiscovery *d, const uint8_t *hdr, unsigned frame_limit) {
    unsigned i, k, g; uint32_t h, w[4]; SbfInfo in;
    if (d->next >= MP_SLOTS) return;
    i = d->next++;
    if (!hdr || sbf_parse_header(hdr, SBF_SLOT_BYTES, &in) || in.frame_len > frame_limit) return;
    g = sbf_group(&in);
    if (in.sbc_hdr1 != (g ? SBF_OPUS_B1 : 0xBD)) return;
    if (!d->bitpool[g]) d->bitpool[g] = in.bitpool;
    if (d->bitpool[g] != in.bitpool) return;
    d->slots[d->count] = (uint8_t)i;
    if (g) d->groups[d->count >> 3] |= (uint8_t)(1u << (d->count & 7u));
    w[0] = i; w[1] = in.sbc_hdr1 | (uint32_t)in.bitpool << 8 | (uint32_t)in.frame_len << 16;
    w[2] = in.frames; w[3] = in.codec | (uint32_t)in.pkt_max << 8;
    h = d->sum;
    for (k = 0; k < 4; k++) h = (h ^ w[k]) * 0x01000193u;
    for (k = 0; in.title[k]; k++) h = (h ^ (uint8_t)in.title[k]) * 0x01000193u;
    for (k = 0; in.artist[k]; k++) h = (h ^ (uint8_t)in.artist[k]) * 0x01000193u;
    d->sum = (h ^ 0xffu) * 0x01000193u; d->count++;
}
static inline uint32_t md_sum(const MusicDiscovery *d) { return d->sum ^ d->count; }
static inline unsigned md_find_slot(const MusicDiscovery *d, unsigned slot) {
    unsigned i; for (i = 0; i < d->count; i++) if (d->slots[i] == slot) return i;
    return 0;
}
#endif
