/* Opus codec plugin for the Music app's resident engine (docs/music-opus.md "Opus playback"): the libopus 1.6.1 CELT fixed-point decoder and the companion's libsbc
   encoder behind the five calls of opuscodec_api.h, built by opuscodec_build.py into an F3LB file (/user/appdata/music/opuscodec.f3x, pushed with scripts/band-install push opuscodec).
   Freestanding like every band image: no libc, no libgcc, no .data/.bss (the linker step refuses them), no thread of its own: the engine thread calls in (docs/music-opus.md "Where it runs").
   The decoder glue (cg_decode) is the study's (codec-study/opus_glue.h, included unmodified); the libc shims below are copied from codec-study/opus_plugin.c.
   Built with -DOC_HOST for the PC tests (watch/tests/opusengine_test.c includes this file): the shims are left out and oc_host_api() returns the anchor. */
#pragma GCC diagnostic ignored "-Wunused-function"   /* opus_glue.h is shared with the benchmark: cg_clip_parse is unused here */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "config.h"
#include "celt.h"                      /* libopus celt/: celt_decoder_get_size, celt_decoder_init, celt_decode_with_ec */
#include "opus_glue.h"
#include "opuscodec_api.h"
#include "sbc.h"                       /* android/app/src/main/cpp/libsbc (Apache-2.0) */

#ifndef OC_HOST
/* libopus and libsbc use these libc calls (the linker names anything else that is missing). Word-wise when aligned. plugin_build.py compiles with -fno-builtin and
   -fno-tree-loop-distribute-patterns so the loops are not turned into calls to themselves. */
void *memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = d; const uint8_t *b = s;
    if (!(((uintptr_t)a | (uintptr_t)b) & 3u)) { uint32_t *wa = (uint32_t *)a; const uint32_t *wb = (const uint32_t *)b; while (n >= 16) { wa[0] = wb[0]; wa[1] = wb[1]; wa[2] = wb[2]; wa[3] = wb[3]; wa += 4; wb += 4; n -= 16; } while (n >= 4) { *wa++ = *wb++; n -= 4; } a = (uint8_t *)wa; b = (const uint8_t *)wb; }
    while (n--) *a++ = *b++;
    return d;
}
void *memmove(void *d, const void *s, size_t n) {
    uint8_t *a = d; const uint8_t *b = s;
    if (a <= b || a >= b + n) return memcpy(d, s, n);                  /* forward copy is safe */
    a += n; b += n;
    if (!(((uintptr_t)a | (uintptr_t)b) & 3u)) { uint32_t *wa = (uint32_t *)a; const uint32_t *wb = (const uint32_t *)b; while (n >= 4) { *--wa = *--wb; n -= 4; } a = (uint8_t *)wa; b = (const uint8_t *)wb; }
    while (n--) *--a = *--b;
    return d;
}
void *memset(void *d, int v, size_t n) {
    uint8_t *a = d;
    if (!((uintptr_t)a & 3u) && n >= 4) { uint32_t w = (uint8_t)v * 0x01010101u, *wa = (uint32_t *)a; while (n >= 4) { *wa++ = w; n -= 4; } a = (uint8_t *)wa; }
    while (n--) *a++ = (uint8_t)v;
    return d;
}
int abs(int v) { return v < 0 ? -v : v; }                              /* -fno-builtin turns celt's abs() into a call */
int memcmp(const void *x, const void *y, size_t n) { const uint8_t *a = x, *b = y; while (n--) { if (*a != *b) return *a - *b; a++; b++; } return 0; }
#endif

static uint32_t oc_decoder_bytes(void) { return (uint32_t)celt_decoder_get_size(2); }
static uint32_t oc_sbc_bytes(void) { return (uint32_t)sizeof(sbc_t); }
static int oc_init(void *dec, void *sbc) {
    sbc_reset((sbc_t *)sbc);
    return celt_decoder_init((CELTDecoder *)dec, 48000, 2) == OPUS_OK ? 0 : -1;
}
static int oc_decode(void *dec, const uint8_t *pkt, uint32_t len, int16_t *pcm) { return cg_decode((CELTDecoder *)dec, pkt, len, pcm); }
static int oc_encode(void *sbc, const int16_t *pcm, uint32_t bitpool, uint8_t *out, uint32_t max) {
    struct sbc_frame fr = { .freq = SBC_FREQ_48K, .mode = SBC_MODE_JOINT_STEREO, .bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = (int)bitpool };
    unsigned size = sbc_get_frame_size(&fr);
    if (!size || size > max) return -1;
    if (sbc_encode((sbc_t *)sbc, pcm, 2, pcm + 1, 2, &fr, out, max)) return -1;
    return (int)size;
}
/* the anchor the loader finds at the image's app_off (the toolkit linker keeps the symbol f3x_app: opuscodec_build.py) */
#ifdef OC_HOST
static const OpusCodecApi oc_anchor = { OC_MAGIC, OC_ABI, oc_decoder_bytes, oc_sbc_bytes, oc_init, oc_decode, oc_encode };
const OpusCodecApi *oc_host_api(void) { return &oc_anchor; }
#else
const OpusCodecApi f3x_app __attribute__((used)) = { OC_MAGIC, OC_ABI, oc_decoder_bytes, oc_sbc_bytes, oc_init, oc_decode, oc_encode };
#endif
