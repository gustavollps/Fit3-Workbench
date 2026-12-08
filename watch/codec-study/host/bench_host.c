/* Runs the band plugin's benchmark thread (opus_plugin.c built with -DCB_HOST) on the PC: same BenchCtx, same loop, so the result fields can be checked
   against an independent computation (host/check_bench.py). Usage: bench_host CLIP.f3oc MODE(0 decode, 1 decode+sbc) PASSES */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codec_api.h"
void cb_host_thread(void *arg); uint32_t cb_host_decoder_bytes(void); uint32_t cb_host_sbc_bytes(void);
int main(int argc, char **argv) {
    FILE *f; BenchCtx *c; uint8_t *clip; long len; int i;
    if (argc != 4 || !(f = fopen(argv[1], "rb"))) return 2;
    fseek(f, 0, SEEK_END); len = ftell(f); rewind(f); clip = malloc((size_t)len); if (fread(clip, 1, (size_t)len, f) != (size_t)len) return 3;
    c = calloc(1, sizeof *c);
    c->magic = CB_MAGIC; c->clip = clip; c->clip_len = (uint32_t)len; c->mode = (uint32_t)atoi(argv[2]); c->passes = (uint32_t)atoi(argv[3]);
    c->decoder = calloc(1, cb_host_decoder_bytes()); c->sbc = calloc(1, cb_host_sbc_bytes()); c->pcm = calloc(1, CB_FRAME * 4u); c->fifo = calloc(1, (CB_FRAME + CB_SBC_SAMPLES) * 4u);
    c->dly_per_ms = 1;
    cb_host_thread(c);
    printf("state %u err %u frames %u sbc_frames %u sbc_bytes %u late %u rms %u peak %u\n", c->state, c->err, c->frames, c->sbc_frames, c->sbc_bytes, c->late_frames, c->rms, c->peak);
    printf("dec_ms %u max_dec_ms %u enc_ms %u wall_ms %u hist", c->dec_ms, c->max_dec_ms, c->enc_ms, c->wall_ms);
    for (i = 0; i < CB_HIST; i++) printf(" %u", c->hist[i]);
    printf("\n"); return c->state == CB_DONE ? 0 : 1;
}
