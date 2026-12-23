/* Host test of mapresident.h: the worker's evaluation step (mr_step) on each feed, the lock and the slot word. The thread loop, the code
   slice and attach run on the band only (watch/map_app.c; emulator: watch/capture_map_app.py). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../mapresident.h"

static void pos(md_u8 *b, md_u32 seq, md_u32 pct, md_u32 rem, md_u32 crc) {
    md_u32 i; memcpy(b, "POS3", 4);
    for (i = 0; i < 4; i++) { b[4+i] = (md_u8)(seq >> (8*i)); b[8+i] = 0; b[12+i] = 0; b[20+i] = (md_u8)(rem >> (8*i)); b[24+i] = (md_u8)(crc >> (8*i)); }
    b[16] = (md_u8)pct; b[17] = (md_u8)(pct >> 8); b[18] = b[19] = 0;
}
static MapResident r;
static void reset(md_u32 feed) {
    memset(&r, 0, sizeof r); r.magic = MR_MAGIC; r.abi = MR_ABI; r.armed = 1; r.feed = feed;
    r.cfg.flags = MC_F_ALL; r.cfg.pct = 25; ma_init(&r.st, 1);
    r.map_crc = 0xC0FFEE; r.need_crc = 1; r.route_m = 1000; r.total16 = 1000u * 16u; r.speed = 100; r.stride = 100; r.off.playing = 1;
}
int main(void) {
    md_u8 b[MP_BYTES]; md_u32 v = 0;
    /* the slot word: a reset copy of a zero flash word in the reserved tail (docs/firmware-map.md, "Free flash and its allocation") */
    assert(MR_SLOT_FLASH - MR_SLOT_ADDR == 0x0c2b8d1cu && (MR_SLOT_FLASH & 3u) == 0u);
    assert(MR_SLOT_FLASH >= 0x2c3af90cu && MR_SLOT_FLASH + 4u <= 0x2c3af920u);   /* after the Sets, Music and flag words, before the free-flash end */
    assert(MR_PERIOD_MS == 1000u && MR_IDLE_PERIOD_MS == 4000u);
    /* the lock and the heartbeat */
    reset(MR_FEED_GPS); r.beat = 10000;
    assert(mr_period(&r) == 1000u); r.armed = 0; assert(mr_period(&r) == 4000u); r.armed = 1;
    assert(!mr_park(&r)); r.armed = 0; assert(mr_park(&r)); r.buzz2 = 1; assert(!mr_park(&r)); r.buzz2 = 0; r.armed = 1;   /* disarmed parks, unless a second lap buzz is due */
    r.feed = MR_FEED_TIME; assert(mr_period(&r) == 1000u && mr_active(&r) && !mr_park(&r)); r.off.playing = 0; assert(mr_period(&r) == 4000u && mr_park(&r));   /* paused estimate: parks */
    r.feed = MR_FEED_STEPS; r.off.playing = 1; assert(mr_period(&r) == 1000u && !mr_park(&r)); r.feed = MR_FEED_NONE; assert(mr_period(&r) == 4000u && mr_park(&r)); r.feed = MR_FEED_GPS;
    r.off.playing = 0; assert(mr_active(&r) && !mr_park(&r)); r.off.playing = 1;                                        /* a GPS feed moves on its own: never parked while armed */
    assert(!mr_due(&r, 11999) && mr_due(&r, 12000));
    r.armed = 0; assert(!mr_due(&r, 60000)); r.armed = 1;
    assert(mr_try_lock(&r, MR_LOCK_APP) && !mr_try_lock(&r, MR_LOCK_WORKER)); mr_unlock(&r); assert(mr_try_lock(&r, MR_LOCK_WORKER)); mr_unlock(&r);
    /* GPS: a baseline, then a crossing; the same fix twice or another map's fix is ignored */
    pos(b, 1, 20, 800, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_NONE && r.wevals == 1);
    assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_NONE && r.wevals == 1);           /* same sequence: not evaluated */
    pos(b, 2, 30, 700, 0xBAD); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_NONE && r.wevals == 1 && r.pos_seq == 1);
    assert(mr_step(&r, 0, b, 0, 0, 0, &v) == MA_NONE);                                    /* no file */
    pos(b, 3, 30, 700, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_STEP && v == 25 && r.wevals == 2);
    pos(b, 4, 26, 740, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_NONE);
    pos(b, 5, 80, 200, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_STEP && v == 75);
    pos(b, 6, 3, 970, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_LAP && v == 2 && r.st.lap == 2);
    memcpy(b, "POS2", 4); b[4] = 7; assert(mr_step(&r, 0, b, 24, 0, 0, &v) == MA_NONE && r.pos_seq == 6);   /* a map with a manifest needs the CRC */
    r.need_crc = 0; assert(mr_step(&r, 0, b, 24, 0, 0, &v) == MA_NONE && r.pos_seq == 7);                  /* an old map accepts POS2 */
    /* metres on the GPS feed: done = route length - remaining */
    reset(MR_FEED_GPS); r.cfg.metres = 300;
    pos(b, 1, 10, 900, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_NONE);
    pos(b, 2, 31, 690, 0xC0FFEE); assert(mr_step(&r, 0, b, MP_BYTES, 0, 0, &v) == MA_STEP && v == 300);
    /* A calculated route projects raw GPS coordinates even if the phone has no
       progress (e.g. an area map). This is the same path used while closed. */
    reset(MR_FEED_GPS); r.overlay_seq = 9; r.overlay_n = 5; r.overlay_scale = 1;
    r.route_m = 800;
    for (unsigned i=0; i<5; i++) { unsigned x=i*100; r.overlay_pts[4*i]=x; r.overlay_pts[4*i+1]=x>>8; }
    pos(b,1,0xffff,0xffffffffu,0xC0FFEE);
    assert(mr_step(&r,1000,b,MP_BYTES,0,0,&v)==MA_NONE && r.st.has_prev && r.pos_last==1000);
    pos(b,2,0xffff,0xffffffffu,0xC0FFEE); b[8]=0x40; b[9]=0x06; /* 100 m */
    assert(mr_step(&r,2000,b,MP_BYTES,0,0,&v)==MA_STEP && v==25);
    assert(mr_step(&r,3000,b,MP_BYTES,0,0,&v)==MA_NONE);
    pos(b,3,99,1,0xC0FFEE); b[8]=0x80; b[9]=0x0c; /* 200 m, wrong phone progress */
    assert(mr_step(&r,4000,b,MP_BYTES,0,0,&v)==MA_STEP && v==50);
    r.cfg.metres=200; ma_rebase(&r.st,&r.cfg);
    pos(b,4,0xffff,0xffffffffu,0xC0FFEE); b[8]=0xc0; b[9]=0x12; /* 300 m */
    assert(mr_step(&r,5000,b,MP_BYTES,0,0,&v)==MA_STEP && v==600);
    pos(b,5,0xffff,0xffffffffu,0xC0FFEE); b[8]=0; b[9]=0x19; /* 400 m */
    b[18]=51; assert(mr_step(&r,6000,b,MP_BYTES,0,0,&v)==MA_NONE && !r.st.has_prev);
    /* the time estimate continues: 10 km/h is 250 m (25 %) in 90 s; it wraps to a new lap at the end */
    reset(MR_FEED_TIME); r.off_t = 1000;
    assert(mr_step(&r, 1000, 0, 0, 0, 0, &v) == MA_NONE && r.st.has_prev);
    assert(mr_step(&r, 61000, 0, 0, 0, 0, &v) == MA_NONE);
    assert(mr_step(&r, 91000, 0, 0, 0, 0, &v) == MA_STEP && v == 25 && r.off_t == 91000);
    assert(mr_step(&r, 330000, 0, 0, 0, 0, &v) == MA_STEP && v == 75);
    assert(mr_step(&r, 361000, 0, 0, 0, 0, &v) == MA_LAP && v == 2 && r.off.distance16 == 0 && r.off.playing);
    assert(mr_step(&r, 452000, 0, 0, 0, 0, &v) == MA_STEP && v == 25);
    /* without laps the estimate stops at the end, which is the 100 % step */
    reset(MR_FEED_TIME); r.cfg.flags = MC_F_VIBRATE; r.off.distance16 = 900u * 16u;
    assert(mr_step(&r, 0, 0, 0, 0, 0, &v) == MA_NONE && mr_step(&r, 60000, 0, 0, 0, 0, &v) == MA_STEP && v == 100 && !r.off.playing && r.off.distance16 == r.total16);
    assert(mr_step(&r, 120000, 0, 0, 0, 0, &v) == MA_NONE);
    /* steps: 1 m stride, a baseline count, then 260 steps = 26 % */
    reset(MR_FEED_STEPS);
    assert(mr_step(&r, 0, 0, 0, 1, 5000, &v) == MA_NONE);
    assert(mr_step(&r, 4000, 0, 0, 1, 5260, &v) == MA_STEP && v == 25);
    assert(mr_step(&r, 8000, 0, 0, 0, 0, &v) == MA_NONE && r.steps.valid);                 /* the counter unavailable: no progress, no loss */
    /* no route length: nothing to evaluate; no feed: nothing */
    reset(MR_FEED_TIME); r.total16 = 0; assert(mr_step(&r, 1000, 0, 0, 0, 0, &v) == MA_NONE);
    reset(MR_FEED_NONE); assert(mr_step(&r, 1000, b, MP_BYTES, 1, 1, &v) == MA_NONE && r.wevals == 0);
    printf("mapresident_test passed (host MapResident %u bytes)\n", (unsigned)sizeof(MapResident));
    return 0;
}
