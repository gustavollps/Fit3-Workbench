/* Opus encoder for the band's Music v2 files: one libopus CELT encoder (celt/celt_encoder.c, float build) configured as the band decoder expects.
   Output packet = TOC 0xFC (CELT-only, fullband, 20 ms, one frame, stereo) + the CELT payload, i.e. what opus_encode() produces in that mode.
   No JNI here: the same file is compiled for the host test (watch/codec-study/host/build_enc_host.sh). */
#ifndef FIT3_OPUSENC_H
#define FIT3_OPUSENC_H
#include <stdint.h>

#define F3OE_FRAME 960              /* samples per channel in one 20 ms packet at 48 kHz */
#define F3OE_TOC 0xFC
#define F3OE_PRE_SKIP 120           /* samples the decoder output lags the input: the CELT MDCT overlap (no extra delay compensation) */
#define F3OE_PKT_MAX 1276           /* largest packet this encoder can return (1275 payload bytes + TOC); the file format allows less, see sbc_file.h */

typedef struct F3OpusEnc F3OpusEnc;

/* bitrate in bit/s (96000 for Opus 96), constrained VBR, complexity 10. NULL on failure. */
F3OpusEnc *f3oe_create(int bitrate);
void f3oe_destroy(F3OpusEnc *e);
/* pcm: 960 stereo frames interleaved, float in [-1, 1]. out: at least F3OE_PKT_MAX bytes. Returns the packet length (>= 2) or a negative error. */
int f3oe_encode(F3OpusEnc *e, const float *pcm, uint8_t *out);
#endif
