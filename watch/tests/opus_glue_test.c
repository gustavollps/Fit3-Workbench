/* codec-study/opus_glue.h with the real libopus CELT sources in the band's configuration (codec-study/opus_config/config.h): clip validation and the decode call.
   The decoded PCM of the 12-packet fixture is checked against its CRC-32 for the code path of this build (OPUS_FAST_INT64: the 64-bit paths of an LP64 host or
   the 32-bit paths of the band; both conformant, not bit-identical: codec-study/host/ proves the 32-bit one on the ARM build, bit for bit).
   Run from watch/: opus_glue_test codec-study/tests/vec12.f3oc */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "celt.h"
#include "opus_glue.h"
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
static uint32_t crc32(const uint8_t *p, size_t n) { uint32_t c = 0xffffffffu, k; while (n--) { c ^= *p++; for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(c & 1u)); } return ~c; }
/* CRC-32 of the 12 x 960 stereo s16 samples of vec12.f3oc */
#if OPUS_FAST_INT64
#define WANT_CRC 0x88fd45c5u
#else
#define WANT_CRC 0x464e9b01u              /* also what the ARM plugin build without the inline-asm macros produces in the emulator (host/emu_run.py) */
#endif
int main(int argc, char **argv) {
    FILE *f; long n; uint8_t *clip, *bad; CgClip c; CELTDecoder *dec; int16_t pcm[CG_FRAME * 2]; uint8_t *all; uint32_t i, pos = 0;
    CHECK(argc == 2 && (f = fopen(argv[1], "rb")));
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); clip = malloc((size_t)n); bad = malloc((size_t)n + 4); CHECK(fread(clip, 1, (size_t)n, f) == (size_t)n);
    CHECK(cg_clip_parse(clip, (uint32_t)n, &c) == 0 && c.packets == 12 && c.toc == 0xFC && c.channels == 2 && c.pre_skip == 312);
    /* malformed clips are refused: short, magic, version, channels, TOC, rate, frame size, packet count, byte count, a record past the end, a wrong TOC in a record, trailing bytes */
    CHECK(cg_clip_parse(clip, 31, &c) != 0);
    { struct { uint32_t off; uint8_t val; } mut[] = { {0, 'X'}, {4, 2}, {5, 1}, {6, 0xF8}, {10, 1}, {12, 0}, {16, 0}, {16, 13}, {20, 0}, {32, 0xFF}, {34, 0xFC ^ 1} };
      for (i = 0; i < sizeof mut / sizeof *mut; i++) { memcpy(bad, clip, (size_t)n); bad[mut[i].off] = mut[i].val; CHECK(cg_clip_parse(bad, (uint32_t)n, &c) != 0); } }
    memcpy(bad, clip, (size_t)n); bad[n] = 0; CHECK(cg_clip_parse(bad, (uint32_t)n + 1u, &c) != 0);
    CHECK(cg_clip_parse(clip, (uint32_t)n - 1u, &c) != 0);
    CHECK(cg_clip_parse(clip, (uint32_t)n, &c) == 0);
    dec = malloc((size_t)celt_decoder_get_size(2)); CHECK(dec && celt_decoder_init(dec, 48000, 2) == OPUS_OK);
    all = malloc(12u * CG_FRAME * 4u);
    for (i = 0; i < c.packets; i++) {
        uint32_t l = cg_le16(c.data + pos); const uint8_t *p = c.data + pos + 2; pos += 2u + l;
        CHECK(cg_decode(dec, p, l, pcm) == (int)CG_FRAME); memcpy(all + i * CG_FRAME * 4u, pcm, CG_FRAME * 4u);
    }
    { uint32_t crc = crc32(all, 12u * CG_FRAME * 4u); printf("pcm crc32 %08x (OPUS_FAST_INT64=%d)\n", crc, OPUS_FAST_INT64); CHECK(crc == WANT_CRC); }
    { uint32_t k, nz = 0; for (k = 0; k < 12u * CG_FRAME * 2u; k++) if (((int16_t *)all)[k]) nz++; CHECK(nz > 12u * CG_FRAME); }          /* real audio, not silence */
    CHECK(cg_decode(dec, (const uint8_t *)"\xfc", 1, pcm) == (int)CG_FRAME);                               /* a TOC-only packet is a lost frame: concealed */
    CHECK(cg_decode(dec, (const uint8_t *)"\xfc", 0, pcm) == (int)CG_FRAME);
    printf("opus_glue_test ok\n"); return 0;
}
