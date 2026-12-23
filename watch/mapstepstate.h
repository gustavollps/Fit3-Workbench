/* Bounded checkpoint of the no-GPS route estimate (steps and time modes): MAP_DIR "/mapstep.bin" (watch/mapdir.h), MS_BYTES, one fixed path.
   Fifteen little-endian words, then an FNV-1a checksum of them. No pointers on disk. The body after magic and key
   mirrors a run of the Map app's fields (MapApp: offline .. off_t), so it is saved and restored as one copy.
   tick is lv_tick_get() at the estimate's last settlement: the band's uptime clock, which keeps running while the app
   is closed (no RTC is known), so the time mode counts the time the app was closed; a lower tick at reopen means a reboot. */
#ifndef FIT3_MAPSTEPSTATE_H
#define FIT3_MAPSTEPSTATE_H
#include "mapoffline.h"
#define MS_N 16u
#define MS_BYTES (MS_N * 4u + 4u)
#define MS_MAGIC 0x3254534du                  /* "MST2" */
#define MS_FN static __attribute__((unused))
/* pace_local: the band's own mode/pace stands instead of the phone's; pace_view: the time mode is shown as min:sec per km */
typedef struct { md_u32 magic, key; MoTrack t; MoSteps s; md_u32 stride, mode, speed, pace_s, pace_local, pace_view, tick, lap; } MsState;
#define MS_BODY (sizeof(MsState) - 8u)            /* t .. lap */
MS_FN void ms_put(md_u8 *b, md_u32 v) { b[0]=v; b[1]=v>>8; b[2]=v>>16; b[3]=v>>24; }
MS_FN md_u32 ms_hash_byte(md_u32 h, md_u32 v) { return (h ^ v) * 16777619u; }
/* Key the actual route and geographic origin, not only dimensions or length. */
MS_FN md_u32 ms_route_key(const MfMap *m) {
    md_u32 h=2166136261u, i;
    for (i=12; i<20; i++) h=ms_hash_byte(h,m->buf[i]);
    for (i=0; i<4; i++) h=ms_hash_byte(h,(m->length_m >> (i*8)) & 255u);
    for (i=0; i<m->nroute*4u; i++) h=ms_hash_byte(h,m->buf[m->route_off+i]);
    return h;
}
MS_FN md_u32 ms_checksum(const md_u8 *b) {
    md_u32 h=2166136261u, i; for(i=0;i<MS_BYTES-4u;i++) h=ms_hash_byte(h,b[i]); return h;
}
MS_FN void ms_pack(md_u8 *b, const MsState *s) {
    const md_u32 *w=&s->magic; md_u32 i;
    for (i=0; i<MS_N; i++) ms_put(b+4u*i, w[i]);
    ms_put(b+4u*MS_N, ms_checksum(b));
}
/* 1 and *s filled for a sound record of this route (key) of total sixteenths of a metre; 0 otherwise */
MS_FN int ms_unpack(const md_u8 *b, md_u32 key, md_u32 total, MsState *s) {
    md_u32 *w=&s->magic, i;
    for (i=0; i<MS_N; i++) w[i]=mf_u32(b+4u*i);
    return s->magic==MS_MAGIC && s->key==key && mf_u32(b+4u*MS_N)==ms_checksum(b) &&
        s->stride>=20u && s->stride<=200u && total && s->t.distance16<=total && s->t.rem<36000u && s->t.playing<=1u &&
        s->s.valid<=1u && s->s.rem<100u && s->mode<=1u && s->speed<=MO_MAX_SPEED && s->pace_s<=7200u &&
        s->pace_local<=1u && s->pace_view<=1u && s->lap>=1u && s->lap<=9999u && !(s->t.playing && s->t.distance16==total);
}
#endif
