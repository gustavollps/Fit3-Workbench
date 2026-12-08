/* Hand-written libopus configuration for the companion's Opus encoder (fit3opus): CELT-only FLOAT encoder, 48 kHz stereo 20 ms.
   Same sources as the band decoder (watch/codec-study/third_party/opus-1.6.1/celt), no SILK, no opus_encoder.c.
   Not defined on purpose: FIXED_POINT, CUSTOM_MODES (the static 48 kHz / 960 mode in celt/static_modes_float.h is used),
   ENABLE_QEXT, ENABLE_ASSERTIONS, ENABLE_HARDENING, any SIMD / RTCD macro. */
#ifndef FIT3_OPUS_ENC_CONFIG_H
#define FIT3_OPUS_ENC_CONFIG_H
#define OPUS_BUILD 1
#define VAR_ARRAYS 1            /* per-frame temporaries are C99 VLAs on the calling thread's stack (tens of KiB for a 20 ms stereo frame) */
#define HAVE_LRINTF 1
#define HAVE_LRINT 1
#endif
