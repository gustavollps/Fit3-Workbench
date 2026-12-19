/* Host test of mapgps.h: the record the companion writes (android GpsStatus codec, same layout) and what the Map app shows from it. */
#include <assert.h>
#include <string.h>
#include "../mapgps.h"

static void rec(md_u8 *b, md_u32 seq, md_u8 st, md_u8 re) {
    memset(b, 0, 12); memcpy(b, "GPS1", 4);
    b[4] = (md_u8)seq; b[5] = (md_u8)(seq >> 8); b[6] = (md_u8)(seq >> 16); b[7] = (md_u8)(seq >> 24); b[8] = st; b[9] = re;
}
static void feed(MgTrack *t, md_u32 seq, md_u8 st, md_u8 re, md_u32 now) {
    md_u8 b[12]; md_u32 s, a, r; rec(b, seq, st, re);
    assert(mg_parse(b, 12, &s, &a, &r)); mg_record(t, s, a, r, now);
}
int main(void) {
    md_u8 b[12]; md_u32 s, a, r, n; MgTrack t;
    rec(b, 0x01020304u, 2, 3); assert(mg_parse(b, 12, &s, &a, &r) && s == 0x01020304u && a == MG_UNAVAILABLE && r == MG_R_TIMEOUT);
    for (n = 0; n < 12; n++) assert(!mg_parse(b, n, &s, &a, &r));
    rec(b, 1, 4, 0); assert(!mg_parse(b, 12, &s, &a, &r));
    rec(b, 1, 1, 8); assert(!mg_parse(b, 12, &s, &a, &r));
    rec(b, 1, 1, 0); b[0] = 'X'; assert(!mg_parse(b, 12, &s, &a, &r));

    /* nothing at all: nothing shown */
    memset(&t, 0, sizeof t); assert(mg_show(&t, 0, 1000) == MG_SHOW_NONE);

    /* a record from an old session is only the baseline */
    memset(&t, 0, sizeof t); feed(&t, 7, 1, 0, 100); assert(mg_show(&t, 0, 200) == MG_SHOW_NONE);
    feed(&t, 7, 1, 0, 2100); assert(mg_show(&t, 0, 2100) == MG_SHOW_NONE);                  /* same sequence: still the old file */
    feed(&t, 8, 1, 0, 3000); assert(mg_show(&t, 0, 3000) == MG_SHOW_ACQUIRING);             /* the phone's heartbeat */
    assert(mg_show(&t, 0, 3000 + MG_ACQUIRING_LIVE_MS) == MG_SHOW_ACQUIRING);
    assert(mg_show(&t, 0, 3001 + MG_ACQUIRING_LIVE_MS) == MG_SHOW_NOREPLY);                 /* phone went quiet: retain a useful failure */
    assert(mg_show(&t, 1, 3000) == MG_SHOW_NONE);                                           /* a position wins */
    feed(&t, 9, 2, MG_R_LOCATION_OFF, 4000); assert(mg_show(&t, 0, 4000) == MG_SHOW_UNAVAILABLE);
    assert(mg_show(&t, 1, 4000) == MG_SHOW_UNAVAILABLE); /* failure must not be hidden by an older dot */
    assert(!strcmp(mg_title(MG_SHOW_UNAVAILABLE), "GPS unavailable") && !strcmp(mg_detail(MG_SHOW_UNAVAILABLE, t.reason), "Location is off"));
    assert(mg_show(&t, 0, 4000 + MG_UNAVAILABLE_LIVE_MS) == MG_SHOW_UNAVAILABLE && mg_show(&t, 0, 4001 + MG_UNAVAILABLE_LIVE_MS) == MG_SHOW_UNAVAILABLE);
    mg_dismiss(&t, MG_SHOW_UNAVAILABLE);
    assert(mg_show(&t, 0, 4100) == MG_SHOW_NONE);
    feed(&t, 10, 2, MG_R_LOCATION_OFF, 4200); /* identical heartbeat must not revive a dismissed card */
    assert(mg_show(&t, 0, 4200) == MG_SHOW_NONE);
    feed(&t, 11, 2, MG_R_PERMISSION, 4300); /* a different failure is new information */
    assert(mg_show(&t, 0, 4300) == MG_SHOW_UNAVAILABLE);
    mg_dismiss(&t, MG_SHOW_UNAVAILABLE); mg_request(&t, 4400);
    assert(mg_show(&t, 0, 4400) == MG_SHOW_REQUESTED);
    feed(&t, 12, 0, 0, 5000); assert(mg_show(&t, 0, 5000) == MG_SHOW_NONE);                 /* idle: the position file speaks */
    assert(!strcmp(mg_detail(MG_SHOW_UNAVAILABLE, MG_R_PERMISSION), "Location permission\ndenied"));
    assert(!strcmp(mg_detail(MG_SHOW_UNAVAILABLE, MG_R_TIMEOUT), "No fix (timed out)"));
    assert(!strcmp(mg_detail(MG_SHOW_UNAVAILABLE, MG_R_PROVIDER), "No GPS on the phone"));
    assert(!strcmp(mg_detail(MG_SHOW_UNAVAILABLE, MG_R_NO_ROUTE), "No route on the phone"));
    assert(!strcmp(mg_detail(MG_SHOW_UNAVAILABLE, MG_R_START_REQUIRED), "Open phone app\nto start GPS"));
    assert(!strcmp(mg_detail(MG_SHOW_UNAVAILABLE, MG_R_PERMISSIONS), "Phone needs more\npermissions"));
    rec(b, 1, 2, MG_R_PERMISSIONS); assert(mg_parse(b, 12, &s, &a, &r) && r == MG_R_PERMISSIONS);
    rec(b, 1, 2, MG_R_PERMISSIONS + 1); assert(!mg_parse(b, 12, &s, &a, &r));
    assert(!strcmp(mg_title(MG_SHOW_ACQUIRING), "Acquiring GPS..."));
    assert(!strcmp(mg_title(MG_SHOW_REQUESTED), "Requested GPS...") && !strcmp(mg_detail(MG_SHOW_REQUESTED, 0), "Waiting for phone"));

    /* A queued request is not acquisition: the phone's answer replaces it. */
    memset(&t, 0, sizeof t); mg_none(&t);                                                    /* file missing at open */
    mg_request(&t, 10000);
    assert(mg_show(&t, 0, 10000) == MG_SHOW_REQUESTED && mg_show(&t, 0, 10000 + MG_NOREPLY_MS - 1) == MG_SHOW_REQUESTED);
    assert(mg_show(&t, 0, 10000 + MG_NOREPLY_MS) == MG_SHOW_NOREPLY);
    assert(mg_show(&t, 0, 10000 + MG_REQUEST_LIVE_MS) == MG_SHOW_NONE);
    feed(&t, 55, 2, MG_R_PERMISSION, 12000);                                                 /* first ever record is news, not a baseline */
    assert(mg_show(&t, 0, 12000) == MG_SHOW_UNAVAILABLE);
    assert(mg_show(&t, 0, 12000 + MG_UNAVAILABLE_LIVE_MS + 1) == MG_SHOW_UNAVAILABLE);       /* keep a one-off failure until a new status/fix */

    /* a request with an old file on the band: the old record is the baseline, only a new sequence answers */
    memset(&t, 0, sizeof t); feed(&t, 5, 2, MG_R_TIMEOUT, 100); mg_request(&t, 1000);
    assert(mg_show(&t, 0, 1000) == MG_SHOW_REQUESTED);
    feed(&t, 5, 2, MG_R_TIMEOUT, 1500); assert(mg_show(&t, 0, 1500) == MG_SHOW_REQUESTED);
    feed(&t, 6, 1, 0, 3000); assert(mg_show(&t, 0, 3000) == MG_SHOW_ACQUIRING);
    feed(&t, 7, 0, 0, 6000); assert(mg_show(&t, 0, 6000) == MG_SHOW_NONE);

    /* GPS OFF: nothing is shown (not even the quiet acquiring heartbeat's "No reply") until the phone's STOPPED record or the timeout */
    memset(&t, 0, sizeof t); feed(&t, 1, 1, 0, 100); feed(&t, 2, 1, 0, 2000); assert(mg_show(&t, 0, 2000) == MG_SHOW_ACQUIRING);
    mg_stop(&t, 3000);
    assert(mg_show(&t, 0, 3000) == MG_SHOW_NONE && mg_show(&t, 0, 3000 + MG_ACQUIRING_LIVE_MS + 1) == MG_SHOW_NONE && mg_stop_check(&t, 4000) == 0);
    feed(&t, 3, 1, 0, 4000); assert(mg_stop_check(&t, 4000) == 0);                           /* a heartbeat sent before the phone stopped */
    feed(&t, 4, MG_STOPPED, 0, 5000); assert(mg_stop_check(&t, 5000) == 1);
    mg_stop_done(&t); assert(!t.stop && mg_show(&t, 0, 6000) == MG_SHOW_NONE && mg_stop_check(&t, 6000) == 0);
    mg_stop(&t, 10000); assert(mg_stop_check(&t, 10000 + MG_NOREPLY_MS - 1) == 0 && mg_stop_check(&t, 10000 + MG_NOREPLY_MS) == 2);

    /* the re-centre button's hold: disable when a real position is shown or a start is awaited, else enable (failure, no reply, stopped, estimate) */
    memset(&t, 0, sizeof t); feed(&t, 1, 0, 0, 100);
    assert(!mg_feed_on(&t, 0, 200) && mg_feed_on(&t, 1, 200));                                   /* idle: enable; a real fix: disable */
    mg_request(&t, 1000); assert(mg_feed_on(&t, 0, 1000) && mg_feed_on(&t, 0, 1000 + MG_NOREPLY_MS - 1));
    assert(!mg_feed_on(&t, 0, 1000 + MG_NOREPLY_MS));                                            /* no reply: ask again */
    feed(&t, 2, 1, 0, 2000); assert(mg_feed_on(&t, 0, 2000) && !mg_feed_on(&t, 0, 2000 + MG_ACQUIRING_LIVE_MS + 1));
    feed(&t, 3, 2, MG_R_PERMISSION, 3000); assert(!mg_feed_on(&t, 0, 3000));                     /* failed: enable again */
    mg_stop(&t, 4000); assert(!mg_feed_on(&t, 0, 4000));
    return 0;
}
