/* The Map app's shared settings: a 14-byte little-endian record at /user/mapcfg.bin.
   "MCF1", u16 screen timeout seconds (0 keeps the screen on; 3600 at most),
   u16 speed in tenths of km/h (1..1200), u16 mode (0 time, 1 steps),
   u16 stride in cm (20..200), u16 route-only-while-music flag (0 or 1).
   A short or foreign read is "no change". Host-tested in tests/mapcfg_test.c. */
#ifndef FIT3_MAPCFG_H
#define FIT3_MAPCFG_H
#include "mapdraw.h"

#define MC_BYTES 14u
#define MC_MODE_TIME 0u
#define MC_MODE_STEPS 1u
#define MC_DEFAULT_STRIDE 75u
#define MC_MIN_STRIDE 20u
#define MC_MAX_STRIDE 200u
#define MC_MAX_S 3600u
#define MC_MAX_SPEED 1200u
#define MC_FN static __attribute__((unused))

/* 1 and *timeout_s filled when the n bytes read are a whole record; 0 otherwise */
MC_FN int mc_parse(const md_u8 *b, md_u32 n, md_u32 *timeout_s) {
    md_u32 s;
    if (n != MC_BYTES || b[0] != 'M' || b[1] != 'C' || b[2] != 'F' || b[3] != '1') return 0;
    s = (md_u32)b[4] | ((md_u32)b[5] << 8);
    if (s > MC_MAX_S) return 0;
    *timeout_s = s;
    return 1;
}
/* Reject values outside the current writer's range. */
MC_FN int mc_speed(const md_u8 *b, md_u32 n, md_u32 *speed) {
    md_u32 s, unused;
    if (!mc_parse(b, n, &unused)) return 0;
    s = (md_u32)b[6] | ((md_u32)b[7] << 8);
    if (s == 0 || s > MC_MAX_SPEED) return 0;
    *speed = s;
    return 1;
}
/* Read the offline estimate settings. */
MC_FN int mc_offline(const md_u8 *b, md_u32 n, md_u32 *mode, md_u32 *stride) {
    md_u32 unused, m, s;
    if (!mc_parse(b, n, &unused)) return 0;
    m = (md_u32)b[8] | ((md_u32)b[9] << 8);
    s = (md_u32)b[10] | ((md_u32)b[11] << 8);
    if (m > MC_MODE_STEPS || s < MC_MIN_STRIDE || s > MC_MAX_STRIDE) return 0;
    *mode = m; *stride = s; return 1;
}
/* Read the music playback resource setting. */
MC_FN int mc_music_route_only(const md_u8 *b, md_u32 n, md_u32 *enabled) {
    md_u32 unused, value;
    if (!mc_parse(b, n, &unused)) return 0;
    value = (md_u32)b[12] | ((md_u32)b[13] << 8);
    if (value > 1u) return 0;
    *enabled = value; return 1;
}
/* Change one setting in a valid current record, retaining the other fields. */
MC_FN int mc_patch(md_u8 *b, md_u32 n, md_u32 field, md_u32 value) {
    md_u32 timeout, speed, mode, stride, music, i;
    if (!mc_parse(b,n,&timeout) || !mc_speed(b,n,&speed) || !mc_offline(b,n,&mode,&stride) || !mc_music_route_only(b,n,&music)) return 0;
    if (field == 0u) { if (value > MC_MAX_S) return 0; timeout = value; }
    else if (field == 1u) { if (value > 1u) return 0; music = value; }
    else return 0;
    { md_u32 values[5]; values[0]=timeout; values[1]=speed; values[2]=mode; values[3]=stride; values[4]=music;
      for (i=0; i<5u; i++) { b[4u+i*2u]=(md_u8)values[i]; b[5u+i*2u]=(md_u8)(values[i]>>8); } }
    return 1;
}
#endif
