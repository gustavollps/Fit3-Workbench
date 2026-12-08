/* Cross-language golden vector: Kotlin encoder and band parser must agree. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../musiclists.h"

static void checksum(uint8_t *p, unsigned n) {
    uint32_t c = ml_crc(p, n - 4);
    p[n-4] = (uint8_t)c; p[n-3] = (uint8_t)(c >> 8);
    p[n-2] = (uint8_t)(c >> 16); p[n-1] = (uint8_t)(c >> 24);
}
int main(int argc, char **argv) {
    FILE *f; uint8_t input[1024], bad[1024], prefix[4096]; MlList lists[ML_MAX_LISTS];
    unsigned n = 0, count = 0, x, i; uint32_t a, b;
    assert(argc == 2 && (f = fopen(argv[1], "r")) != NULL);
    while (fscanf(f, "%2x", &x) == 1) { assert(n < sizeof input); input[n++] = (uint8_t)x; }
    fclose(f);
    assert(ml_parse(input, n, lists, &count) && count == 2);
    assert(!strcmp((const char *)lists[0].name, "Favorites") && lists[0].count == 2);
    assert(!strcmp((const char *)lists[1].name, "Other") && lists[1].count == 0);
    for (i = 0; i < sizeof prefix; ++i) prefix[i] = (uint8_t)(i * 37u + 11u);
    ml_hash(prefix, sizeof prefix, &a, &b);
    assert(lists[0].entries[0] == 4 && ml_u32(lists[0].entries + 1) == a && ml_u32(lists[0].entries + 5) == b);
    ml_hash((const uint8_t *)"song", 4, &a, &b);
    assert(lists[0].entries[9] == 254 && ml_u32(lists[0].entries + 10) == a && ml_u32(lists[0].entries + 14) == b);
    memcpy(bad, input, n); bad[15] ^= 1; assert(!ml_parse(bad, n, lists, &count)); /* CRC */
    memcpy(bad, input, n); bad[8 + 32 + 2 + 9] = 4; checksum(bad, n); assert(!ml_parse(bad, n, lists, &count)); /* duplicate slot */
    memcpy(bad, input, n); bad[8 + 32 + 2] = 255; checksum(bad, n); assert(!ml_parse(bad, n, lists, &count)); /* invalid slot */
    memcpy(bad, input, n); bad[8 + 10] = 'X'; checksum(bad, n); assert(!ml_parse(bad, n, lists, &count)); /* nonzero after name terminator */
    memcpy(bad, input, n); bad[4] = 2; checksum(bad, n); assert(!ml_parse(bad, n, lists, &count)); /* version */
    assert(!ml_parse(input, n - 1, lists, &count));
    puts("Playlist Kotlin/band interop vector and corruptions OK");
    return 0;
}
