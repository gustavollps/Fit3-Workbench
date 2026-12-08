/* Host-only study tool (NOT band code): encode N frames of a raw s16le stereo file with Google libsbc
   (android/app/src/main/cpp/libsbc, the encoder the companion uses) so insn_count can count executed
   instructions per frame. Usage: sbc_enc_bench PCM FREQ(44100|48000) BITPOOL FRAMES */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sbc.h"
int main(int argc, char **argv) {
    if (argc < 5) return 2;
    FILE *f = fopen(argv[1], "rb"); int hz = atoi(argv[2]), bp = atoi(argv[3]), n = atoi(argv[4]);
    static int16_t pcm[256 * 400]; static sbc_t s; unsigned char out[200]; int i; unsigned tot = 0;
    if (!f || fread(pcm, 4, 128 * 400, f) != 128u * 400) return 3;
    struct sbc_frame fr = { .freq = hz == 48000 ? SBC_FREQ_48K : SBC_FREQ_44K1, .mode = SBC_MODE_JOINT_STEREO, .bam = SBC_BAM_LOUDNESS, .nblocks = 16, .nsubbands = 8, .bitpool = bp };
    sbc_reset(&s);
    for (i = 0; i < n; i++) { if (sbc_encode(&s, pcm + i * 256, 2, pcm + i * 256 + 1, 2, &fr, out, sizeof out)) return 4; tot += out[2] + out[5]; }
    printf("frames %d bytes/frame %u chk %u\n", n, sbc_get_frame_size(&fr), tot);
    return 0;
}
