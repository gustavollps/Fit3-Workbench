/* Opus codec plugin (study, built by plugin_build.py into /user/appdata/music/opuscodec.f3x for `scripts/band-install push opuscodec`): the libopus CELT fixed-point
   decoder plus the companion's libsbc encoder and the benchmark thread, as one relocatable blob with the F3LB header (docs/band-storage.md, "Libraries and services").
   Freestanding like every band image: no libc, no libgcc, no .data/.bss (the linker step refuses them), so all state lives in app_malloc blocks passed in BenchCtx.
   The same file builds for the host with -DCB_HOST (host/build_host_bench.sh): the clock is clock_gettime and the thread returns instead of parking. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "config.h"
#include "celt.h"                      /* libopus celt/: celt_decoder_get_size, celt_decoder_init, celt_decode_with_ec */
#include "opus_glue.h"
#include "codec_api.h"
#include "sbc.h"                       /* android/app/src/main/cpp/libsbc (Apache-2.0, the companion's SBC encoder) */

#ifdef CB_HOST
#include <time.h>
static uint32_t lv_tick_get(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }
#define os_delay(n) ((void)(n))
#else
/* firmware calls by absolute address, as watch/ui.h does (docs/firmware-map.md); Thumb bit set */
#define F(addr, ret, args) ((ret (*) args)((addr) | 1))
#define lv_tick_get() F(0x2c288ef4, uint32_t, (void))()
#define os_delay(n)   F(0x2c2be4f8, uint32_t, (uint32_t))(n)

/* libopus and libsbc use these libc calls (the linker names anything else that is missing). Word-wise when aligned (libopus copies and clears kilobytes of 4-byte samples per frame). The compiler is told not
   to turn these loops into calls to themselves (-fno-tree-loop-distribute-patterns, -fno-builtin in plugin_build.py). */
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

static uint32_t dec_bytes(void) { return (uint32_t)celt_decoder_get_size(2); }
static uint32_t sbc_state_bytes(void) { return (uint32_t)sizeof(sbc_t); }

static void hist_add(BenchCtx *c, uint32_t ms) {
    unsigned b = ms == 0 ? 0 : ms == 1 ? 1 : ms == 2 ? 2 : ms <= 4 ? 3 : ms <= 8 ? 4 : ms <= 16 ? 5 : ms <= 20 ? 6 : 7;
    c->hist[b]++;
}
static void calib(BenchCtx *c) {                                        /* a dependent integer loop: iterations per ms say how fast code from this memory runs */
    volatile uint32_t sink; uint32_t t0 = lv_tick_get(), x = 1, i;
    for (i = 0; i < 4000000u; i++) x = x * 3u + i;
    sink = x; (void)sink;
    { uint32_t ms = lv_tick_get() - t0; c->calib_kiter_per_ms = ms ? 4000u / ms : 0; c->wall_ms = ms; }
}

/* Stack high-water mark by painting: the area below the painter's own frame (minus a 1 KiB margin for the painter and for interrupts) down to 1 KiB above the
   stack's bottom is filled with a pattern before the run and scanned after it. Returns the painted region's [low, high) through *lo / *hi. */
#define PAINT 0xA5A5A5A5u
#define STACK_MARGIN 1024u
static void __attribute__((noinline)) paint_stack(uint32_t top, uint32_t stack_bytes, uint32_t *lo, uint32_t *hi) {
#ifdef CB_HOST
    (void)top; (void)stack_bytes; *lo = *hi = 0;                        /* the host's stack is not the band's: nothing to paint */
#else
    uint32_t here = (uint32_t)(uintptr_t)__builtin_frame_address(0), *q;
    *lo = (top - stack_bytes + STACK_MARGIN + 3u) & ~3u; *hi = (here - STACK_MARGIN) & ~3u;
    if (*hi <= *lo) { *hi = *lo = 0; return; }
    for (q = (uint32_t *)(uintptr_t)*lo; q < (uint32_t *)(uintptr_t)*hi; q++) *q = PAINT;
#endif
}

static void run(BenchCtx *c, uint32_t top) {
    CgClip clip; uint32_t i, pass, t0, t1, t2, wall0, fifo_n = 0, ok = 1, pa_lo = 0, pa_hi = 0;
    CELTDecoder *dec = (CELTDecoder *)c->decoder;
    int16_t *pcm = (int16_t *)c->pcm, *fifo = (int16_t *)c->fifo; uint8_t sbcout[128];
    struct sbc_frame fr = { .freq = SBC_FREQ_48K, .mode = SBC_MODE_JOINT_STEREO, .bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = 35 };
    uint32_t msq = 0, pk = 0, msq_frames = 0;
    if (cg_clip_parse(c->clip, c->clip_len, &clip)) { c->err = CBE_CLIP; return; }
    if (celt_decoder_init(dec, 48000, 2) != OPUS_OK) { c->err = CBE_INIT; return; }
    sbc_reset((sbc_t *)c->sbc);
    if (c->stack_bytes >= 4u * STACK_MARGIN) paint_stack(top, c->stack_bytes, &pa_lo, &pa_hi);
    wall0 = lv_tick_get();
    for (pass = 0; pass < c->passes && ok; pass++) {
        uint32_t pos = 0; c->pass = pass + 1;
        celt_decoder_init(dec, 48000, 2); fifo_n = 0;
        for (i = 0; i < clip.packets; i++) {
            uint32_t len = cg_le16(clip.data + pos); const uint8_t *pkt = clip.data + pos + 2; pos += 2u + len; c->packet = i; c->heartbeat++;
            t0 = lv_tick_get();
            if (cg_decode(dec, pkt, len, pcm) != (int)CG_FRAME) { c->err = CBE_DECODE; ok = 0; break; }
            t1 = lv_tick_get(); c->dec_ms += t1 - t0; if (t1 - t0 > c->max_dec_ms) c->max_dec_ms = t1 - t0; hist_add(c, t1 - t0);
            c->frames++;
            if (pass == 0) {                                                /* left channel: sum of v*v (at most 960 x 2^30, 64-bit add and shift are inline code), kept as mean(v*v) / 256 per frame */
                uint32_t k; uint64_t blk = 0; for (k = 0; k < CG_FRAME * 2u; k += 2) { int32_t v = pcm[k]; uint32_t a = (uint32_t)(v < 0 ? -v : v); blk += (uint32_t)(v * v); if (a > pk) pk = a; }
                msq += (uint32_t)(blk >> 8) / CG_FRAME; msq_frames++;
            }
            if (c->mode == CB_MODE_DECODE_SBC) {
                uint32_t rd = 0;
                memcpy(fifo + fifo_n * 2, pcm, CG_FRAME * 4); fifo_n += CG_FRAME;
                t1 = lv_tick_get();
                while (fifo_n - rd >= CB_SBC_SAMPLES) {
                    if (sbc_encode((sbc_t *)c->sbc, fifo + rd * 2, 2, fifo + rd * 2 + 1, 2, &fr, sbcout, sizeof sbcout)) { c->err = CBE_SBC; ok = 0; break; }
                    c->sbc_frames++; c->sbc_bytes += sbc_get_frame_size(&fr);
                    rd += CB_SBC_SAMPLES;
                }
                fifo_n -= rd; memmove(fifo, fifo + rd * 2, fifo_n * 4);       /* at most 127 samples left over: one small move per packet */
                t2 = lv_tick_get(); c->enc_ms += t2 - t1; if (t2 - t1 > c->max_enc_ms) c->max_enc_ms = t2 - t1;
                if (t2 - t0 > 20u) c->late_frames++;
            } else if (t1 - t0 > 20u) c->late_frames++;
        }
    }
    c->wall_ms = lv_tick_get() - wall0;
    c->rms = msq_frames ? msq / msq_frames : 0;                          /* mean of v*v / 256; the app shows isqrt(rms) * 16 as the RMS in LSB */
    c->peak = pk;
    if (pa_hi) {                                                         /* high-water mark: from the highest dirty word of the painted region up to the thread's top */
        uint32_t *q = (uint32_t *)(uintptr_t)pa_lo;
        while (q < (uint32_t *)(uintptr_t)pa_hi && *q == PAINT) q++;
        c->stack_used = top - (uint32_t)(uintptr_t)q;                               /* counts from the thread's first frame: includes run() and everything below it */
    }
}
static void bench_thread(void *arg) {
    BenchCtx *c = (BenchCtx *)arg; uint32_t top = (uint32_t)(uintptr_t)__builtin_frame_address(0);
    c->state = CB_RUNNING;
    if (c->mode == CB_MODE_CALIB) calib(c); else run(c, top);
    c->state = c->err ? CB_ERROR : CB_DONE;
#ifndef CB_HOST
    for (;;) os_delay(1000u * c->dly_per_ms);                            /* park: no thread-exit call is known (docs/music-app.md, "Lifetime") */
#endif
}
#ifdef CB_HOST
void cb_host_thread(void *arg) { bench_thread(arg); }
uint32_t cb_host_decoder_bytes(void) { return dec_bytes(); }
uint32_t cb_host_sbc_bytes(void) { return sbc_state_bytes(); }
#else
/* the anchor the loader finds at the image's app_off (the toolkit linker keeps the symbol f3x_app: plugin_build.py) */
const CodecApi f3x_app __attribute__((used)) = { CB_MAGIC, CB_ABI, dec_bytes, sbc_state_bytes, bench_thread };
#endif
