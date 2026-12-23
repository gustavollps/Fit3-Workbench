/* The Map app's shared settings, written by the band or companion to MAP_DIR "/mapcfg.bin" (watch/mapdir.h) and re-read every few seconds:
   8-byte legacy, 12-byte extended, 14-byte, 20-byte or 22-byte current record, little endian: "MCF1", u16 screen timeout in seconds (0 = the screen stays on, 3600 at most), u16 speed in tenths of km/h (0 = legacy default 4.5 km/h).
   The extended record adds u16 mode (0 time, 1 steps) and u16 stride in cm. The 14-byte record adds u16 route-only-while-music flag (0 or 1); the 20-byte record adds the run alerts (mc_alerts);
   the 22-byte current record adds the alert distance in metres (mc_alert_m). Layout and bounds: docs/map-formats.md, "Settings".
   A short or foreign read is "no change". Freestanding, host-tested (watch/tests/mapcfg_test.c). */
#ifndef FIT3_MAPCFG_H
#define FIT3_MAPCFG_H
#include "mapdraw.h"

#define MC_LEGACY_BYTES 8u
#define MC_OFFLINE_BYTES 12u
#define MC_MUSIC_BYTES 14u
#define MC_ALERT_BYTES 20u
#define MC_BYTES 22u
#define MC_DEF_ALERT_PCT 25u
#define MC_DEF_ALERT_S 5u
#define MC_MAX_ALERT_PCT 50u
#define MC_MAX_ALERT_S 10u
#define MC_F_VIBRATE 1u
#define MC_F_LAPS 2u
#define MC_F_ALL 3u                    /* the default flags: vibrate and laps */
#define MC_F_PACE 4u                   /* the band's Pace tab shows min/km instead of km/h (written by the band, kept by the companion) */
#define MC_F_MASK 7u
#define MC_MIN_ALERT_M 50u
#define MC_MAX_ALERT_M 50000u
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
    if (n < MC_LEGACY_BYTES || b[0] != 'M' || b[1] != 'C' || b[2] != 'F' || b[3] != '1') return 0;
    s = (md_u32)b[4] | ((md_u32)b[5] << 8);
    if (s > MC_MAX_S) return 0;
    *timeout_s = s;
    return 1;
}
/* Old companions leave this field zero. Reject out-of-range new values. */
MC_FN int mc_speed(const md_u8 *b, md_u32 n, md_u32 *speed) {
    md_u32 s, unused;
    if (!mc_parse(b, n, &unused)) return 0;
    s = (md_u32)b[6] | ((md_u32)b[7] << 8);
    if (s > MC_MAX_SPEED) return 0;
    *speed = s ? s : 45u;
    return 1;
}
/* Legacy records default to time mode. Partial extended records are invalid. */
MC_FN int mc_offline(const md_u8 *b, md_u32 n, md_u32 *mode, md_u32 *stride) {
    md_u32 unused, m, s;
    if (!mc_parse(b, n, &unused)) return 0;
    if (n == MC_LEGACY_BYTES) { *mode = MC_MODE_TIME; *stride = MC_DEFAULT_STRIDE; return 1; }
    if (n < MC_OFFLINE_BYTES) return 0;
    m = (md_u32)b[8] | ((md_u32)b[9] << 8);
    s = (md_u32)b[10] | ((md_u32)b[11] << 8);
    if (m > MC_MODE_STEPS || s < MC_MIN_STRIDE || s > MC_MAX_STRIDE) return 0;
    *mode = m; *stride = s; return 1;
}
/* Old records keep the established audio-conserving route-only behavior. */
MC_FN int mc_music_route_only(const md_u8 *b, md_u32 n, md_u32 *enabled) {
    md_u32 unused, value;
    if (!mc_parse(b, n, &unused)) return 0;
    if (n == MC_LEGACY_BYTES || n == MC_OFFLINE_BYTES) { *enabled = 1; return 1; }
    if (n < MC_MUSIC_BYTES) return 0;
    value = (md_u32)b[12] | ((md_u32)b[13] << 8);
    if (value > 1u) return 0;
    *enabled = value; return 1;
}
/* The run alerts (docs/map-run-ui-proposal.md): u16 alert step in % (0 off, 1..50), u16 seconds shown (1..10), u16 flags (MC_F_*).
   Shorter records keep the defaults: every 25 %, 5 s, vibrate and laps on. */
MC_FN int mc_alerts(const md_u8 *b, md_u32 n, md_u32 *pct, md_u32 *secs, md_u32 *flags) {
    md_u32 unused, p, t, f;
    if (!mc_parse(b, n, &unused)) return 0;
    if (n < MC_ALERT_BYTES) { *pct = MC_DEF_ALERT_PCT; *secs = MC_DEF_ALERT_S; *flags = MC_F_ALL; return 1; }
    p = (md_u32)b[14] | ((md_u32)b[15] << 8); t = (md_u32)b[16] | ((md_u32)b[17] << 8); f = (md_u32)b[18] | ((md_u32)b[19] << 8);
    if (p > MC_MAX_ALERT_PCT || t < 1u || t > MC_MAX_ALERT_S || f > MC_F_MASK) return 0;
    *pct = p; *secs = t; *flags = f; return 1;
}
/* The alert distance: 0 = the step alerts follow the percent (mc_alerts), else every that many metres along the route, MC_MIN_ALERT_M..MC_MAX_ALERT_M.
   Shorter records: 0. */
MC_FN int mc_alert_m(const md_u8 *b, md_u32 n, md_u32 *metres) {
    md_u32 unused, m;
    if (!mc_parse(b, n, &unused)) return 0;
    if (n < MC_BYTES) { *metres = 0; return 1; }
    m = (md_u32)b[20] | ((md_u32)b[21] << 8);
    if (m && (m < MC_MIN_ALERT_M || m > MC_MAX_ALERT_M)) return 0;
    *metres = m; return 1;
}
/* Expand a valid record to MC_BYTES before changing one setting, retaining the other fields. The band edits these fields (the companion
   keeps a band edit unless the phone changed the same field: MapConfigMerge.kt). */
enum { MC_FIELD_TIMEOUT = 0, MC_FIELD_MUSIC = 1, MC_FIELD_SPEED = 2, MC_FIELD_MODE = 3, MC_FIELD_STRIDE = 4, MC_FIELD_PACE_VIEW = 5, MC_FIELD_ALERTS = 6 };
MC_FN int mc_patch(md_u8 *b, md_u32 n, md_u32 field, md_u32 value) {
    md_u32 timeout, speed, mode, stride, music, ap, as, fl, am, i;
    if (!mc_parse(b,n,&timeout) || !mc_speed(b,n,&speed) || !mc_offline(b,n,&mode,&stride) || !mc_music_route_only(b,n,&music) || !mc_alerts(b,n,&ap,&as,&fl) || !mc_alert_m(b,n,&am)) return 0;
    if (field == MC_FIELD_TIMEOUT) { if (value > MC_MAX_S) return 0; timeout = value; }
    else if (field == MC_FIELD_MUSIC) { if (value > 1u) return 0; music = value; }
    else if (field == MC_FIELD_SPEED) { if (value < 1u || value > MC_MAX_SPEED) return 0; speed = value; }
    else if (field == MC_FIELD_MODE) { if (value > MC_MODE_STEPS) return 0; mode = value; }
    else if (field == MC_FIELD_STRIDE) { if (value < MC_MIN_STRIDE || value > MC_MAX_STRIDE) return 0; stride = value; }
    else if (field == MC_FIELD_PACE_VIEW) { if (value > 1u) return 0; fl = value ? (fl | MC_F_PACE) : (fl & ~MC_F_PACE); }
    else if (field == MC_FIELD_ALERTS) { if (value > 1u) return 0; fl = value ? (fl | MC_F_VIBRATE) : (fl & ~MC_F_VIBRATE); }
    else return 0;
    { md_u32 values[9]; values[0]=timeout; values[1]=speed; values[2]=mode; values[3]=stride; values[4]=music; values[5]=ap; values[6]=as; values[7]=fl; values[8]=am;
      for (i=0; i<9u; i++) { b[4u+i*2u]=(md_u8)values[i]; b[5u+i*2u]=(md_u8)(values[i]>>8); } }
    return 1;
}
#endif
