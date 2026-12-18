#include <stdio.h>
#include "../mapoffline.h"
#include "../mapcfg.h"
#include "../mapui.h"
#include "../mapstepstate.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main(void) {
    md_u8 route[] = { 0,0,0,0, 100,0,0,0, 100,0,100,0 };
    md_u8 cfg[] = {'M','C','F','1',0,0,0,0};
    MfMap m = {0}; MoTrack t = {0}; MoSeed seed = {0}; md_u32 speed = 0; int x, y;
    m.buf=route; m.nroute=3; m.length_m=200; m.scale=1;
    CHECK(mc_speed(cfg,8,&speed) && speed == 45); cfg[6]=60; CHECK(mc_speed(cfg,8,&speed) && speed==60);
    cfg[6]=0xb0; cfg[7]=0x04; CHECK(mc_speed(cfg,8,&speed) && speed==1200);
    cfg[6]=0xb1; CHECK(!mc_speed(cfg,8,&speed) && speed==1200);
    /* Switching editor rounds in its own units; pace changes are exactly 5 s. */
    CHECK(mo_edit_speed(42) == 40 && mo_edit_speed(43) == 45);
    CHECK(mo_edit_speed(1) == 30 && mo_edit_speed(1201) == 1200);
    CHECK(mo_step_speed(400, 1, 0) == 405 && mo_step_speed(405, 0, 0) == 400);
    CHECK(mo_step_speed(400, 1, 1) == 440 && mo_step_speed(405, 0, 1) == 400);
    CHECK(mo_step_speed(1200, 1, 0) == 1200 && mo_step_speed(30, 0, 0) == 30);
    CHECK(mo_edit_pace(100) == 360 && mo_edit_pace(101) == 355);
    CHECK(mo_edit_pace(45) == 800 && mo_edit_pace(1200) == 30);
    CHECK(mo_pace_speed(355) == 101 && mo_pace_speed(800) == 45);
    CHECK(mo_step_pace(355, 1) == 350 && mo_step_pace(355, 0) == 360);
    CHECK(mo_step_pace(30, 1) == 30 && mo_step_pace(1200, 0) == 1200);
    mo_start(&t, &seed, 3200); CHECK(t.distance16 == 0);
    mo_seed_record(&seed, 1, 43); mo_start(&t, &seed, 3200); CHECK(t.distance16 == 1376);
    mo_seed_record(&seed, 0, 43); mo_start(&t, &seed, 3200); CHECK(t.distance16 == 0);
    mo_seed_record(&seed, 1, 100); mo_start(&t, &seed, MO_MAX_LENGTH * 16u); CHECK(t.distance16 == MO_MAX_LENGTH * 16u);
    mo_seed_record(&seed, 1, 101); mo_start(&t, &seed, 3200); CHECK(t.distance16 == 0);
    t.distance16=0; t.playing=1; mo_advance(&t, 10000, 36, mo_total(&m)); CHECK(t.distance16 == 160); /* 3.6 km/h = 1 m/s */
    { MfMap m2 = m; int px, py; m2.scale = 2; CHECK(mo_position(&m2, 1600, &px, &py) && px == 200 * 16 && py == 0); }   /* half of a 200 m + 200 m route, in 2 m units */
    CHECK(mo_route_scale(16000000u, 160u, 16000000u) == 160u);
    CHECK(mo_route_scale(12345678u, 8765432u, 16000000u) == 6763450u);
    { /* Long segments must retain sub-1/256 progress in either direction. */
        md_u8 long_route[] = { 0,0,0,0, 0xd0,0x07,0,0 };
        MfMap lm = {0}; int px, py;
        lm.buf=long_route; lm.nroute=2; lm.length_m=2000; lm.scale=1;
        CHECK(mo_position(&lm, 160, &px, &py) && px >= 150 && px <= 161);
        long_route[0]=0xd0; long_route[1]=0x07; long_route[4]=0; long_route[5]=0;
        CHECK(mo_position(&lm, 160, &px, &py) && px >= 31839 && px <= 31850);
    }
    t.playing=0; mo_advance(&t,10000,36,mo_total(&m)); CHECK(t.distance16==160);
    t.distance16=0; t.rem=0; t.playing=1; mo_advance(&t,1000000u,1200,MO_MAX_LENGTH*16u);
    CHECK(t.distance16==533333u && t.rem==12000u && t.playing);
    t.distance16=0; t.rem=0; t.playing=1; mo_advance(&t,25200000u,1200,MO_MAX_LENGTH*16u);
    CHECK(t.distance16==13440000u && t.rem==0u && t.playing); /* 840 km in seven hours */
    t.distance16=0; t.rem=0; t.playing=1; mo_advance(&t,0xffffffffu,1200,MO_MAX_LENGTH*16u);
    CHECK(t.distance16==MO_MAX_LENGTH*16u && !t.playing);
    t.distance16=0; t.rem=0; t.playing=1; mo_advance(&t,36000,1,MO_MAX_LENGTH*16u);
    CHECK(t.distance16==16 && t.rem==0 && t.playing);
    mo_advance(&t,36000,1201,MO_MAX_LENGTH*16u); CHECK(t.distance16==16);
    t.distance16=0; mo_adjust(&t,mo_total(&m),1); CHECK(t.distance16==16); mo_adjust(&t,mo_total(&m),0); CHECK(t.distance16==0);
    CHECK(mo_position(&m,1600,&x,&y) && x==1600 && y==0);
    CHECK(mo_position(&m,2400,&x,&y) && x==1600 && y==800);
    CHECK(mo_position(&m,3200,&x,&y) && x==1600 && y==1600);
    t.distance16=3190; t.playing=1; mo_advance(&t,10000,36,3200); CHECK(t.distance16==3200 && !t.playing);
    CHECK(mu_hit(4,402,100,100)==MU_SET_TIMEOUT && mu_hit(4,402,100,220)==MU_SET_MUSIC && mu_hit(4,402,100,330)==MU_SET_ALERTS);
    CHECK(mu_hit(4,256,100,100)==MU_SET_TIMEOUT && mu_hit(4,256,100,155)==MU_SET_MUSIC && mu_hit(4,256,100,220)==MU_SET_ALERTS);
    CHECK(mu_hit_offline(2,1,402,36,358)==MU_REVERSE);
    CHECK(mu_hit_offline(2,1,402,97,358)==MU_PLAY);
    CHECK(mu_hit_offline(2,1,402,158,358)==MU_STOP);
    CHECK(mu_hit_offline(2,1,402,219,358)==MU_FORWARD);
    CHECK(mu_hit_offline(3,1,402,36,125)==MU_MODE);
    CHECK(mu_hit_offline(3,1,402,97,300)==MU_PACE_DN);
    CHECK(mu_hit_offline(3,1,402,158,200)==MU_PACE_VAL);
    CHECK(mu_hit_offline(3,1,402,219,300)==MU_PACE_UP);
    CHECK(mu_hit_offline(3,0,402,36,125)==MU_DEAD);
    CHECK(mu_hit_offline(2,0,402,97,358)==MU_DEAD);
    CHECK(mu_hit_offline(0,1,402,36,114)==MU_NONE);
    {
        MoSteps steps = {0}; t.distance16 = 0; t.playing = 1;
        mo_steps_sample(&t, &steps, 1, 100, 75, 3200); CHECK(t.distance16 == 0);
        mo_steps_sample(&t, &steps, 1, 102, 75, 3200); CHECK(t.distance16 == 24);
        t.playing = 0; mo_steps_sample(&t, &steps, 1, 104, 75, 3200); t.playing = 1;
        mo_steps_sample(&t, &steps, 1, 105, 75, 3200); CHECK(t.distance16 == 24);
        mo_steps_sample(&t, &steps, 0, 0, 75, 3200);
        mo_steps_sample(&t, &steps, 1, 110, 75, 3200); CHECK(t.distance16 == 84);
        mo_steps_sample(&t, &steps, 1, 1, 75, 3200); CHECK(t.distance16 == 84);
        mo_steps_sample(&t, &steps, 1, 100002, 75, 3200); CHECK(t.distance16 == 84);
        mo_steps_sample(&t, &steps, 1, 100003, 75, 3200); CHECK(t.distance16 == 96);
        t.distance16=3199; mo_steps_sample(&t, &steps, 1, 100002, 75, 3200);
        mo_steps_sample(&t, &steps, 1, 100003, 75, 3200); CHECK(t.distance16 == 3200 && !t.playing);
    }
    {
        md_u8 data[32] = {0}, b[MS_BYTES]; MsState st = {0}, r = {0}; md_u32 key;
        MfMap route_map = {0}; route_map.buf=data; route_map.route_off=20; route_map.nroute=3; route_map.length_m=200;
        key=ms_route_key(&route_map);
        st.magic=MS_MAGIC; st.key=key; st.t.distance16=120; st.t.rem=35999; st.t.playing=1; st.s.valid=1; st.s.last=123; st.s.rem=7; st.stride=75;
        st.mode=1; st.pace_local=1; st.pace_view=1; st.speed=120; st.pace_s=300; st.tick=0xfffff000u; st.lap=2;
        ms_pack(b,&st); CHECK(MS_BYTES == 68u && b[0]=='M' && b[3]=='2');
        CHECK(ms_unpack(b,key,3200,&r) && r.stride==75 && r.t.distance16==120 && r.t.rem==35999 && r.t.playing && r.s.valid && r.s.last==123 && r.s.rem==7);
        CHECK(r.mode==1 && r.pace_local==1 && r.pace_view==1 && r.speed==120 && r.pace_s==300 && r.tick==0xfffff000u && r.lap==2);
        st.lap=0; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r)); st.lap=10000; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r)); st.lap=2; ms_pack(b,&st);
        r.t.rem=0; mo_steps_sample(&r.t,&r.s,1,10123,75,320000); CHECK(r.t.distance16==120120);
        CHECK(!ms_unpack(b,key+1,3200,&r));
        b[8]^=1; CHECK(!ms_unpack(b,key,3200,&r)); b[8]^=1;
        CHECK(!ms_unpack(b,key,100,&r));                                        /* beyond a shorter route */
        st.speed=MO_MAX_SPEED+1u; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r)); st.speed=120;
        st.mode=2; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r)); st.mode=0;
        st.pace_view=2; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r)); st.pace_view=0;
        st.t.rem=36000; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r)); st.t.rem=0;
        st.t.distance16=3200; ms_pack(b,&st); CHECK(!ms_unpack(b,key,3200,&r));  /* playing at the end is not a state */
        st.t.playing=0; ms_pack(b,&st); CHECK(ms_unpack(b,key,3200,&r) && r.mode==0 && !r.t.playing);
        { md_u8 z[MS_BYTES] = {0}; CHECK(!ms_unpack(z,key,3200,&r)); }        /* the cleared file */
        /* time mode across a close: 10 minutes at 12 km/h is 2 km */
        { MoTrack tt = {0, 0, 1}; mo_advance(&tt, 600000u, 120u, 320000u); CHECK(tt.distance16==32000u); }
        data[24]=1; CHECK(ms_route_key(&route_map)!=key);
        /* time mode across a close: 10 minutes at 12 km/h is 2 km */
    }
    {   /* the gap between the estimate and the GPS at a mark (map_app.c alert_delta_set): fractions of the routes, seconds at the configured pace */
        int late = 9;
        CHECK(mo_delta_s(1600, 3200, 440, 1000, 45, &late) == 48 && late == 1);        /* estimate at 500 m of 1000, GPS at 440: 60 m late at 1.25 m/s */
        CHECK(mo_delta_s(1600, 3200, 560, 1000, 45, &late) == 48 && late == 0);        /* GPS ahead */
        CHECK(mo_delta_s(1600, 3200, 500, 1000, 45, &late) == 0 && late == 0);         /* level */
        CHECK(mo_delta_s(1600, 3200, 250, 500, 45, &late) == 0 && late == 0);          /* a route of half the length, the same fraction */
        CHECK(mo_delta_s(0, 3200, 0, 1000, 45, &late) == 0 && late == 0);              /* both at the start */
        CHECK(mo_delta_s(1600, 0, 440, 1000, 45, &late) == 0 && mo_delta_s(1600, 3200, 440, 0, 45, &late) == 0 && mo_delta_s(1600, 3200, 440, 1000, 0, &late) == 0);
        CHECK(mo_delta_s(3200, 3200, 0, 60000, 30, &late) == 5999 && late == 1);       /* capped */
    }
    puts(fails ? "mapoffline_test FAILED" : "mapoffline_test passed"); return fails != 0;
}
