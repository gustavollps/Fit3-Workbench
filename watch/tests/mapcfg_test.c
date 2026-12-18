#include <stdio.h>
#include "../mapcfg.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main(void) {
    md_u8 ok[8] = {'M','C','F','1', 30, 0, 0, 0}; md_u32 s = 99;
    CHECK(mc_parse(ok, 8, &s) && s == 30);
    ok[4] = 0; CHECK(mc_parse(ok, 8, &s) && s == 0);
    ok[4] = 0x10; ok[5] = 0x0e; CHECK(mc_parse(ok, 8, &s) && s == 3600);
    ok[4] = 0x11; CHECK(!mc_parse(ok, 8, &s) && s == 3600);          /* above the cap: ignored, s untouched */
    ok[4] = 5; ok[5] = 0; CHECK(!mc_parse(ok, 0, &s) && !mc_parse(ok, 7, &s));
    ok[0] = 'X'; CHECK(!mc_parse(ok, 8, &s));
    ok[0] = 'M'; ok[6] = 0xb0; ok[7] = 0x04;
    CHECK(mc_speed(ok, 8, &s) && s == 1200);
    ok[6] = 0xb1; CHECK(!mc_speed(ok, 8, &s) && s == 1200);
    {
        md_u8 ext[12] = {'M','C','F','1', 0,0,45,0, 1,0,80,0}; md_u32 mode=9, stride=9;
        CHECK(mc_offline(ext, 8, &mode, &stride) && mode == 0 && stride == 75);
        CHECK(!mc_offline(ext, 10, &mode, &stride) && mode == 0 && stride == 75);
        CHECK(mc_offline(ext, 12, &mode, &stride) && mode == 1 && stride == 80);
        ext[8]=2; CHECK(!mc_offline(ext, 12, &mode, &stride) && mode == 1);
        ext[8]=1; ext[10]=19; CHECK(!mc_offline(ext, 12, &mode, &stride));
        ext[10]=201; CHECK(!mc_offline(ext, 12, &mode, &stride));
    }
    {
        md_u8 ext[14] = {'M','C','F','1', 0,0,45,0, 0,0,75,0, 1,0}; md_u32 enabled=9;
        CHECK(mc_music_route_only(ext, 8, &enabled) && enabled == 1);
        CHECK(mc_music_route_only(ext, 12, &enabled) && enabled == 1);
        CHECK(!mc_music_route_only(ext, 13, &enabled) && enabled == 1);
        ext[12]=0; CHECK(mc_music_route_only(ext, 14, &enabled) && enabled == 0);
        ext[12]=1; CHECK(mc_music_route_only(ext, 14, &enabled) && enabled == 1);
        ext[12]=2; CHECK(!mc_music_route_only(ext, 14, &enabled) && enabled == 1);
    }
    {
        md_u8 ext[22] = {'M','C','F','1', 0,0,45,0, 0,0,75,0, 1,0}; md_u32 enabled=9, p=9, t=9, f=9;   /* mc_patch writes MC_BYTES */
        CHECK(mc_alerts(ext, 8, &p, &t, &f) && p == 25 && t == 5 && f == 3);          /* shorter records: the defaults */
        CHECK(mc_alerts(ext, 14, &p, &t, &f) && p == 25 && t == 5 && f == 3);
        ext[14]=0; ext[16]=0; CHECK(!mc_alerts(ext, 20, &p, &t, &f));                  /* seconds 0 is out of range */
        ext[14]=0; ext[16]=10; ext[18]=2; CHECK(mc_alerts(ext, 20, &p, &t, &f) && p == 0 && t == 10 && f == 2);
        ext[14]=51; CHECK(!mc_alerts(ext, 20, &p, &t, &f) && p == 0);
        ext[14]=33; ext[16]=11; CHECK(!mc_alerts(ext, 20, &p, &t, &f));
        ext[16]=3; ext[18]=8; CHECK(!mc_alerts(ext, 20, &p, &t, &f));
        ext[18]=7; CHECK(mc_alerts(ext, 20, &p, &t, &f) && f == 7);                     /* MC_F_PACE is a valid flag */
        ext[14]=25; ext[16]=3; ext[18]=3; ext[12]=1;
        CHECK(mc_patch(ext,20,0,120)); CHECK(ext[4]==120 && ext[6]==45 && ext[10]==75 && ext[12]==1 && ext[14]==25 && ext[16]==3 && ext[18]==3);
        CHECK(mc_patch(ext,20,1,0)); CHECK(ext[4]==120 && ext[12]==0 && ext[14]==25 && ext[18]==3);
        CHECK(!mc_patch(ext,20,1,2));
        ext[14]=50; ext[16]=7; ext[18]=1; CHECK(mc_patch(ext,20,0,30)); CHECK(ext[4]==30 && ext[14]==50 && ext[16]==7 && ext[18]==1);
        { md_u8 old[22] = {'M','C','F','1', 0,0,45,0, 0,0,75,0, 1,0};                  /* an old record grows to 22 bytes with the defaults */
          CHECK(mc_patch(old,14,0,30)); CHECK(old[4]==30 && old[14]==25 && old[16]==5 && old[18]==3 && old[19]==0 && old[20]==0 && old[21]==0); }
        CHECK(mc_music_route_only(ext, 20, &enabled) && enabled == 0);
    }
    {   /* the alert distance (22-byte record) */
        md_u8 r[22] = {'M','C','F','1', 0,0,45,0, 0,0,75,0, 0,0, 25,0, 3,0, 3,0, 0,0}; md_u32 m = 9;
        CHECK(mc_alert_m(r, 20, &m) && m == 0);                                         /* shorter: percent mode */
        CHECK(mc_alert_m(r, 21, &m) && m == 0);
        CHECK(mc_alert_m(r, 22, &m) && m == 0);
        r[20]=50; CHECK(mc_alert_m(r, 22, &m) && m == 50);
        r[20]=49; CHECK(!mc_alert_m(r, 22, &m) && m == 50);                             /* below 50 m: rejected */
        r[20]=0x50; r[21]=0xc3; CHECK(mc_alert_m(r, 22, &m) && m == 50000);
        r[20]=0x51; CHECK(!mc_alert_m(r, 22, &m));                                      /* above 50 km */
        r[20]=0xe8; r[21]=0x03; CHECK(mc_patch(r,22,0,60) && r[20]==0xe8 && r[21]==0x03);   /* a patch keeps the distance */
        r[20]=0x51; r[21]=0xc3; CHECK(!mc_patch(r,22,0,60));                            /* a patch never rewrites an invalid record */
    }
    {   /* the band's pace edits (Pace tab): speed, mode, stride and the min/km view, each kept by the others */
        md_u8 r[22] = {'M','C','F','1', 30,0, 45,0, 0,0, 75,0, 1,0, 25,0, 3,0, 3,0, 0xe8,0x03}; md_u32 v = 0, mode = 9, stride = 9, p, t, f, m;
        CHECK(mc_patch(r,22,MC_FIELD_SPEED,62) && mc_speed(r,22,&v) && v == 62);
        CHECK(!mc_patch(r,22,MC_FIELD_SPEED,0) && !mc_patch(r,22,MC_FIELD_SPEED,1201) && mc_speed(r,22,&v) && v == 62);
        CHECK(mc_patch(r,22,MC_FIELD_MODE,1) && mc_patch(r,22,MC_FIELD_STRIDE,90) && mc_offline(r,22,&mode,&stride) && mode == 1 && stride == 90);
        CHECK(!mc_patch(r,22,MC_FIELD_MODE,2) && !mc_patch(r,22,MC_FIELD_STRIDE,19) && !mc_patch(r,22,MC_FIELD_STRIDE,201));
        CHECK(mc_patch(r,22,MC_FIELD_PACE_VIEW,1) && mc_alerts(r,22,&p,&t,&f) && f == (MC_F_ALL | MC_F_PACE));
        CHECK(mc_patch(r,22,MC_FIELD_PACE_VIEW,0) && mc_alerts(r,22,&p,&t,&f) && f == MC_F_ALL && !mc_patch(r,22,MC_FIELD_PACE_VIEW,2));
        CHECK(mc_parse(r,22,&v) && v == 30 && mc_music_route_only(r,22,&v) && v == 1 && p == 25 && t == 3 && mc_alert_m(r,22,&m) && m == 1000);
        CHECK(mc_patch(r,22,MC_FIELD_ALERTS,0) && mc_alerts(r,22,&p,&t,&f) && f == MC_F_LAPS);
        CHECK(mc_patch(r,22,MC_FIELD_ALERTS,1) && mc_alerts(r,22,&p,&t,&f) && f == MC_F_ALL);
        CHECK(!mc_patch(r,22,MC_FIELD_ALERTS,2) && !mc_patch(r,22,7,0));
    }
    puts(fails ? "mapcfg_test FAILED" : "mapcfg_test passed");
    return fails != 0;
}
