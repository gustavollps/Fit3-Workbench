/* Host decoder for the F3OC clips: the band plugin's CELT fixed-point configuration (opus_config/config.h) and the shared glue (opus_glue.h) on the PC.
   Usage: opus_host IN.f3oc OUT.s16le   (48 kHz stereo, all packets; prints packets, bytes and decoder state size). Compare it with ffmpeg: host/compare_opus.py. */
#include <stdio.h>
#include <stdlib.h>
#include "config.h"
#include "celt.h"
#include "opus_glue.h"
int main(int argc, char **argv) {
    FILE *f, *o; uint8_t *buf; long len; CgClip c; CELTDecoder *dec; int16_t pcm[CG_FRAME * 2]; uint32_t i, pos = 0;
    if (argc != 3 || !(f = fopen(argv[1], "rb"))) return 2;
    fseek(f, 0, SEEK_END); len = ftell(f); rewind(f);
    buf = malloc((size_t)len); if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) return 3;
    if (cg_clip_parse(buf, (uint32_t)len, &c)) { fprintf(stderr, "bad clip\n"); return 4; }
    dec = malloc((size_t)celt_decoder_get_size(2)); if (!dec || celt_decoder_init(dec, 48000, 2) != OPUS_OK) return 5;
    o = fopen(argv[2], "wb"); if (!o) return 6;
    for (i = 0; i < c.packets; i++) {
        uint32_t l = cg_le16(c.data + pos); const uint8_t *p = c.data + pos + 2; pos += 2u + l;
        if (cg_decode(dec, p, l, pcm) != (int)CG_FRAME) { fprintf(stderr, "decode error at packet %u\n", i); return 7; }
        fwrite(pcm, 4, CG_FRAME, o);
    }
    fclose(o); printf("packets %u pre_skip %u decoder_bytes %d\n", c.packets, c.pre_skip, celt_decoder_get_size(2));
    return 0;
}
