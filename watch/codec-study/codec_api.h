/* Opus benchmark: the contract between the small band app (opusbench_app.c, a normal .f3x) and the codec PLUGIN
   (opus_plugin.c: libopus CELT decoder + libsbc encoder, over 50 KB, an F3LB file pushed to /user/appdata/music/opuscodec.f3x and loaded into an app_malloc block).
   Study code (docs/music-opus.md "Other codecs"); nothing here is wired into watch/build.py or the bundled app set.
   Freestanding C99, 32-bit maths only (the band image has no libgcc). */
#ifndef CODEC_API_H
#define CODEC_API_H
#include <stdint.h>

#define CB_MAGIC 0x31424f43u            /* "COB1" */
#define CB_ABI 1u
#define CB_FRAME 960u                   /* 20 ms at 48 kHz */
#define CB_SBC_SAMPLES 128u             /* 16 blocks x 8 subbands */
#define CB_HIST 8                       /* per-frame decode time: 0, 1, 2, 3-4, 5-8, 9-16, 17-20, >20 ms */

enum { CB_IDLE = 0, CB_RUNNING = 1, CB_DONE = 2, CB_ERROR = 3 };
enum { CB_MODE_DECODE = 0, CB_MODE_DECODE_SBC = 1, CB_MODE_CALIB = 2 };
enum { CBE_NONE = 0, CBE_CLIP = 1, CBE_INIT = 2, CBE_DECODE = 3, CBE_SBC = 4 };

typedef struct BenchCtx {
    uint32_t magic;
    /* inputs: set by the app before the thread starts */
    const uint8_t *clip; uint32_t clip_len;      /* the whole F3OC file (opuspack.py) in memory */
    uint32_t mode, passes, stack_bytes, dly_per_ms;
    void *decoder, *sbc, *pcm, *fifo;            /* app-allocated blocks: decoder state, SBC encoder state, 960 x 2 s16, 2 x (960+128) x s16 FIFO */
    /* outputs: written by the thread, read by the app */
    volatile uint32_t state, err, pass, packet, heartbeat;
    uint32_t frames, dec_ms, enc_ms, wall_ms, max_dec_ms, max_enc_ms, late_frames, sbc_frames, sbc_bytes;
    uint32_t hist[CB_HIST];
    uint32_t stack_used, calib_kiter_per_ms, rms, peak;
} BenchCtx;
#if UINTPTR_MAX == 0xffffffffu
_Static_assert(sizeof(BenchCtx) == 37u * 4u, "host/emu_run.py mirrors this layout: 37 words");
#endif

typedef struct CodecApi {
    uint32_t magic, abi;
    uint32_t (*decoder_bytes)(void);                                   /* size of one stereo 48 kHz decoder state */
    uint32_t (*sbc_bytes)(void);                                       /* size of the SBC encoder state */
    void (*bench_thread)(void *ctx);                                   /* the RTOS thread entry: runs the benchmark, then parks */
} CodecApi;
#endif
