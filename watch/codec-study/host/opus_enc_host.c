/* Host test driver for the companion's Opus encoder (android/app/src/main/cpp/opusenc.c, the same source the app compiles):
   raw s16le 48 kHz stereo in, F3OC packet file out (watch/codec-study/opuspack.py layout), so the band decoder host build (opus_host) and sbcpack.py can take it.
   Usage: opus_enc_host IN.s16le OUT.f3oc [BITRATE]   The last frame is zero padded, like the app does. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "opusenc.h"
static void le(uint8_t *p, uint32_t v, int n) { int i; for (i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i)); }
int main(int argc, char **argv) {
    FILE *f, *o; F3OpusEnc *e; int16_t s[F3OE_FRAME * 2]; float pcm[F3OE_FRAME * 2]; uint8_t pk[F3OE_PKT_MAX], hdr[32] = "F3OC";
    uint32_t packets = 0, bytes = 0, big = 0, small = 0xFFFF; size_t n, i; long pos;
    if (argc < 3 || !(f = fopen(argv[1], "rb")) || !(o = fopen(argv[2], "wb"))) return 2;
    e = f3oe_create(argc > 3 ? atoi(argv[3]) : 96000); if (!e) return 3;
    fwrite(hdr, 1, 32, o);
    for (;;) {
        memset(s, 0, sizeof s); n = fread(s, 4, F3OE_FRAME, f);
        if (n == 0) break;
        for (i = 0; i < F3OE_FRAME * 2; i++) pcm[i] = s[i] / 32768.0f;
        int l = f3oe_encode(e, pcm, pk); if (l < 2) { fprintf(stderr, "encode error %d\n", l); return 4; }
        uint8_t h2[2]; le(h2, (uint32_t)l, 2); fwrite(h2, 1, 2, o); fwrite(pk, 1, (size_t)l, o);
        packets++; bytes += 2u + (uint32_t)l; if ((uint32_t)l > big) big = (uint32_t)l; if ((uint32_t)l < small) small = (uint32_t)l;
        if (n < F3OE_FRAME) break;
    }
    memset(hdr, 0, 32); memcpy(hdr, "F3OC", 4); hdr[4] = 1; hdr[5] = 2; hdr[6] = F3OE_TOC;
    le(hdr + 8, 48000, 4); le(hdr + 12, F3OE_FRAME, 2); le(hdr + 14, F3OE_PRE_SKIP, 2); le(hdr + 16, packets, 4); le(hdr + 20, bytes, 4);
    pos = 0; fseek(o, pos, SEEK_SET); fwrite(hdr, 1, 32, o); fclose(o);
    printf("packets %u bytes %u packet min %u max %u avg %.1f (%.1f kbps incl. TOC)\n", packets, bytes, small, big, (double)(bytes - 2 * packets) / packets, (double)(bytes - 2 * packets) * 8.0 / (packets * 0.02) / 1000.0);
    return 0;
}
