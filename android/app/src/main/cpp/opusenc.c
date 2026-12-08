#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "celt.h"
#include "opusenc.h"

struct F3OpusEnc { CELTEncoder *celt; };

F3OpusEnc *f3oe_create(int bitrate) {
    F3OpusEnc *e = calloc(1, sizeof *e);
    if (!e) return NULL;
    e->celt = calloc(1, (size_t)celt_encoder_get_size(2));
    if (!e->celt || celt_encoder_init(e->celt, 48000, 2, 0) != OPUS_OK) { f3oe_destroy(e); return NULL; }
    /* what opus_encoder.c sets for CELT-only fullband: no in-band signalling (the TOC byte does it), bands 0..21, VBR constrained */
    if (celt_encoder_ctl(e->celt, CELT_SET_SIGNALLING(0)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, CELT_SET_START_BAND(0)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, CELT_SET_END_BAND(21)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, OPUS_SET_VBR(1)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, OPUS_SET_VBR_CONSTRAINT(1)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, OPUS_SET_BITRATE(bitrate)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, OPUS_SET_COMPLEXITY(10)) != OPUS_OK ||
        celt_encoder_ctl(e->celt, OPUS_SET_LSB_DEPTH(16)) != OPUS_OK) { f3oe_destroy(e); return NULL; }
    return e;
}

void f3oe_destroy(F3OpusEnc *e) { if (e) { free(e->celt); free(e); } }

int f3oe_encode(F3OpusEnc *e, const float *pcm, uint8_t *out) {
    int n;
    if (!e || !pcm || !out) return OPUS_BAD_ARG;
    out[0] = F3OE_TOC;
    n = celt_encode_with_ec(e->celt, pcm, F3OE_FRAME, out + 1, F3OE_PKT_MAX - 1, NULL);
    if (n < 0) return n;
    if (n < 1) return OPUS_INTERNAL_ERROR;
    return n + 1;
}
