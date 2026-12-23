/* The contract between the Music app's engine (opusrt.h, music_app.c) and the Opus codec PLUGIN (opuscodec.c): an F3LB library file with id "opuscodec"
   at /user/appdata/music/opuscodec.f3x (docs/music-opus.md "Opus playback", header contract in docs/band-storage.md "Libraries and services").
   ABI 1 is the study's benchmark plugin (codec-study/codec_api.h); this one is ABI 2, so each of the two programs refuses the other's file.
   Freestanding C99, 32-bit maths only. The plugin has no writable globals: every state block is allocated by the engine and passed in. */
#ifndef OPUSCODEC_API_H
#define OPUSCODEC_API_H
#include <stdint.h>

#define OC_MAGIC 0x31434f4fu            /* "OOC1" */
#define OC_ABI 2u
#define OC_ID "opuscodec"
#define OC_FUNCS 5u                     /* function slots after magic and abi: the loader checks the anchor fits in the image */

typedef struct OpusCodecApi {
    uint32_t magic, abi;
    uint32_t (*decoder_bytes)(void);                                                   /* size of one stereo 48 kHz CELT decoder state (celt_decoder_get_size(2)) */
    uint32_t (*sbc_bytes)(void);                                                       /* size of the SBC encoder state */
    int (*init)(void *dec, void *sbc);                                                 /* reset both states; 0 = ok */
    int (*decode)(void *dec, const uint8_t *pkt, uint32_t len, int16_t *pcm);          /* one packet (TOC byte first) -> 960 interleaved stereo samples; len < 2: conceal a lost frame; returns 960 or < 0 */
    int (*encode)(void *sbc, const int16_t *pcm, uint32_t bitpool, uint8_t *out, uint32_t max);   /* 128 interleaved stereo samples -> one SBC frame (48 kHz, joint, 16 blocks, 8 subbands, loudness); returns its length or < 0 */
} OpusCodecApi;
#endif
