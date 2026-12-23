/* Shared bounded playlist file: F3PL v1; see docs/music-app.md. */
#ifndef MUSICLISTS_H
#define MUSICLISTS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "musicdir.h"
#define ML_PATH MUSIC_DIR "/lists.bin"
#define ML_MAX_BYTES 40960u
#define ML_MAX_LISTS 16u
#define ML_NAME_BYTES 32u
#define ML_ENTRY_BYTES 9u
#define ML_PREFIX 4096u
typedef struct { const uint8_t *name, *entries; unsigned count; } MlList;
static uint32_t ml_u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }
static uint32_t ml_crc(const uint8_t *p, unsigned n) {
    uint32_t c = ~0u; unsigned i; while (n--) { c ^= *p++; for (i=0; i<8; i++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); } return ~c;
}
static inline void ml_hash(const uint8_t *p, unsigned n, uint32_t *a, uint32_t *b) {
    uint32_t x = 2166136261u, y = 0x9e3779b9u;
    while (n--) { x = (x ^ *p) * 16777619u; y = (y ^ *p++) * 16777619u; }
    *a=x; *b=y;
}
/* Validates the whole file before exposing any list, including duplicate slots and truncation. */
static int ml_parse(const uint8_t *p, unsigned len, MlList *lists, unsigned *count) {
    unsigned i, j, k, n, at = 8;
    if (!p || len < 12u || len > ML_MAX_BYTES || memcmp(p,"F3PL",4) || p[4] != 1u || p[5] > ML_MAX_LISTS || p[6] || p[7] || ml_crc(p,len-4u) != ml_u32(p+len-4u)) return 0;
    n=p[5];
    for (i=0; i<n; i++) {
        unsigned z=0, ended=0;
        if (at + ML_NAME_BYTES + 2u > len-4u) return 0;
        for (j=0; j<ML_NAME_BYTES; j++) { unsigned c=p[at+j]; if (!c) ended=1; else { if (ended || c < 32u || c > 126u) return 0; z++; } }
        if (!z || !ended) return 0;
        for (k=0; k<i; k++) {
            for (j=0; j<ML_NAME_BYTES; j++) {
                unsigned a=p[at+j], b=lists[k].name[j];
                if (a>='A' && a<='Z') a+=32u;
                if (b>='A' && b<='Z') b+=32u;
                if (a!=b) break;
                if (!a) return 0;
            }
        }
        lists[i].name=p+at; at += ML_NAME_BYTES;
        lists[i].count = p[at] | (unsigned)p[at+1]<<8; at += 2;
        if (lists[i].count > 255u || at + lists[i].count * ML_ENTRY_BYTES > len-4u) return 0;
        lists[i].entries=p+at;
        for (j=0; j<lists[i].count; j++) {
            if (p[at+j*ML_ENTRY_BYTES] >= 255u) return 0;
            for (k=0; k<j; k++) if (p[at+k*ML_ENTRY_BYTES] == p[at+j*ML_ENTRY_BYTES]) return 0;
        }
        at += lists[i].count * ML_ENTRY_BYTES;
    }
    if (at != len-4u) return 0;
    *count=n; return 1;
}
#endif
