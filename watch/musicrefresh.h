/* Optional advisory library-change hint (MRF1). Not an authorization protocol. The v2 batch
   hash request (MRF2) at the same path is parsed by musichash.h.
   Fixed path, fixed length, bounded idle polling; its random bytes are only a change token. */
#ifndef MUSICREFRESH_H
#define MUSICREFRESH_H
#include <stdint.h>
#include "musicdir.h"
#define MRF_PATH MUSIC_DIR "/refresh.bin"
#define MRF_BYTES 12u
#define MRF_POLL_MS 10000u
#define MRF_SCAN_SLOTS 8u
#define MRF_SCAN_MS 12u
static inline int mrf_valid(const uint8_t *p, unsigned n) {
    return n == MRF_BYTES && p[0] == 'M' && p[1] == 'R' && p[2] == 'F' && p[3] == '1';
}
static inline int mrf_due(uint32_t now, uint32_t before) { return now - before >= MRF_POLL_MS; }
#endif
