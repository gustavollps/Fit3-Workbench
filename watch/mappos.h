/* The position file the companion rewrites about once a second: MAP_DIR "/mappos.bin" (watch/mapdir.h), "POS3", MP_BYTES (28) bytes little
   endian. Byte layout: docs/map-formats.md, "Position". The older 24-byte "POS2" (no map CRC) is accepted only in a
   single-map setup.
   A rewrite briefly leaves the file empty or short (seen on the band: "0 B" read in the probe's log): any short or
   foreign read is "no new fix", never a position. Freestanding, host-tested (watch/tests/mappos_test.c). */
#ifndef FIT3_MAPPOS_H
#define FIT3_MAPPOS_H
#include "mapdraw.h"

#define MP_BYTES 28u
#define MP_NONE16 0xFFFFu
#define MP_NONE32 0xFFFFFFFFu
#define MP_LIMIT16 (1000000 * 16)          /* a position farther than this (1000 km) from the origin is garbage */
#define MP_FN static __attribute__((unused))

typedef struct { md_u32 seq; int x16, y16; md_u32 has_progress, percent, remaining_m, accuracy_m, has_map, map_crc; } MpFix;

MP_FN md_u32 mp_u32(const md_u8 *p) { return (md_u32)p[0] | ((md_u32)p[1] << 8) | ((md_u32)p[2] << 16) | ((md_u32)p[3] << 24); }

/* 1 and *f filled when the n bytes read are a whole, sane record; 0 otherwise (short read, wrong magic, nonsense) */
MP_FN int mp_parse(const md_u8 *b, md_u32 n, MpFix *f) {
    int x, y; md_u32 pct, rem;
    if (n < 24u || b[0] != 'P' || b[1] != 'O' || b[2] != 'S' || (b[3] != '2' && b[3] != '3') || (b[3] == '3' && n < MP_BYTES)) return 0;
    x = (int)mp_u32(b + 8); y = (int)mp_u32(b + 12);
    if (x > MP_LIMIT16 || x < -MP_LIMIT16 || y > MP_LIMIT16 || y < -MP_LIMIT16) return 0;
    pct = (md_u32)b[16] | ((md_u32)b[17] << 8); rem = mp_u32(b + 20);
    f->accuracy_m = (md_u32)b[18] | ((md_u32)b[19] << 8);
    f->seq = mp_u32(b + 4); f->x16 = x; f->y16 = y;
    f->has_map = b[3] == '3'; f->map_crc = f->has_map ? mp_u32(b + 24) : 0;
    f->has_progress = pct <= 100u && rem != MP_NONE32; f->percent = f->has_progress ? pct : 0; f->remaining_m = f->has_progress ? rem : 0;
    return 1;
}
#endif
