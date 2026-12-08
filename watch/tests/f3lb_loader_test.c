/* f3lb_loader.h (the band app's library checks and relocation) against a file written by the Python packer (tests/f3lb_test.py --write-fixture).
   Run from watch/: f3lb_loader_test FIXTURE */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../codec-study/f3lb_loader.h"
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
static const uint32_t RELOCS[] = { 4, 8, 400, 1000, 1004, 2048, 4092 };
int main(int argc, char **argv) {
    FILE *f; long n; uint8_t *buf, *bad; LbInfo in; uint32_t i, base = 0x3c123450u, relocated = 0, untouched = 0;
    CHECK(argc == 2 && (f = fopen(argv[1], "rb")));
    fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); buf = malloc((size_t)n); bad = malloc((size_t)n); CHECK(fread(buf, 1, (size_t)n, f) == (size_t)n);
    CHECK(lb_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926u);                                  /* the standard CRC-32 check value */
    CHECK(lb_check(buf, (uint32_t)n, "opuscodec", 1, 256u * 1024u, &in) == LB_OK);
    CHECK(in.image_off == 64 && in.image_size == 4096 && in.app_off == 64 && in.reloc_off == 64 + 4096 && in.reloc_len == (uint32_t)n - 64 - 4096);
    CHECK(lb_check(buf, (uint32_t)n, "opuscodec", 2, 256u * 1024u, &in) == LB_ABI);
    CHECK(lb_check(buf, (uint32_t)n, "opuscodecx", 1, 256u * 1024u, &in) == LB_ID);
    CHECK(lb_check(buf, (uint32_t)n, "opus", 1, 256u * 1024u, &in) == LB_ID);
    CHECK(lb_check(buf, (uint32_t)n, "opuscodec", 1, (uint32_t)n - 1u, &in) == LB_SHORT);               /* over the cap */
    CHECK(lb_check(buf, 63, "opuscodec", 1, 256u * 1024u, &in) == LB_SHORT);
    CHECK(lb_check(buf, (uint32_t)n - 1u, "opuscodec", 1, 256u * 1024u, &in) != LB_OK);
    for (i = 0; i < (uint32_t)n; i++) {                                                                  /* every flipped bit of every byte is refused */
        uint32_t b; for (b = 0; b < 8; b++) { memcpy(bad, buf, (size_t)n); bad[i] ^= (uint8_t)(1u << b); CHECK(lb_check(bad, (uint32_t)n, "opuscodec", 1, 256u * 1024u, &in) != LB_OK); }
    }
    { uint8_t *img = malloc(in.image_size); memcpy(img, buf + 64, 4096); CHECK(lb_check(buf, (uint32_t)n, "opuscodec", 1, 256u * 1024u, &in) == LB_OK);
      CHECK(lb_relocate(img, in.image_size, buf + in.reloc_off, in.reloc_len, base - LB_LINK_BASE) == 0);
      for (i = 0; i < in.image_size; i += 4) { uint32_t w = lb_rd32(img + i), k, is = 0; for (k = 0; k < sizeof RELOCS / sizeof *RELOCS; k++) if (RELOCS[k] == i) is = 1;
        if (is) { CHECK(w == base + i); relocated++; } else { CHECK(i == 0 ? w == 0x4770bf00u : w == 0xdeadbeefu); untouched++; } }
      CHECK(relocated == sizeof RELOCS / sizeof *RELOCS && untouched == in.image_size / 4 - relocated);
      /* hostile relocation lists: a word past the end, an endless varint, a truncated varint */
      { uint8_t r1[] = { 0xff, 0x7f }; uint8_t r2[] = { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }; uint8_t r3[] = { 0x80 };
        CHECK(lb_relocate(img, in.image_size, r1, sizeof r1, 0) != 0); CHECK(lb_relocate(img, in.image_size, r2, sizeof r2, 0) != 0); CHECK(lb_relocate(img, in.image_size, r3, sizeof r3, 0) != 0); }
      free(img); }
    printf("f3lb_loader_test ok\n"); return 0;
}
