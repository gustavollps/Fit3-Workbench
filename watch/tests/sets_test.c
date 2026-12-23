#include <assert.h>
#include <stdio.h>
#include "../sets.h"
int main(void) {
    SetsState s; unsigned i, n;
    st_init(&s, 0, 7); assert(s.total==3 && s.rest_s==120 && s.phase==ST_SETUP); /* invalid saved values fall back */
    st_init(&s, 3, 120);
    assert(!st_series_add(&s, -3) && st_series_add(&s, -2) && s.total==1 && !st_series_add(&s, -1));
    for (i=1; i<ST_SERIES_MAX; ++i) assert(st_series_add(&s, 1));
    assert(s.total==20 && !st_series_add(&s, 1));
    st_init(&s, 3, 15); assert(!st_rest_add(&s, -1));
    st_init(&s, 3, 600); assert(!st_rest_add(&s, 1) && st_rest_add(&s, -1) && s.rest_s==585);
    /* 3 series, 2:00 rest. */
    st_init(&s, 3, 120);
    assert(!st_series_done(&s, 0) && !st_skip_rest(&s, 0) && !st_tick(&s, 999999));
    assert(st_start(&s, 1000) && s.phase==ST_WORK && s.series==1);
    assert(!st_series_add(&s, 1) && !st_rest_add(&s, 1) && !st_start(&s, 1000)); /* locked while running */
    assert(st_elapsed(&s, 46500)==45);
    assert(st_series_done(&s, 50000) && s.phase==ST_REST && s.series==1);
    assert(st_rest_left(&s, 50000)==120 && st_rest_left(&s, 50001)==120 && st_rest_left(&s, 51000)==119);
    assert(!st_tick(&s, 50000+119999) && st_rest_left(&s, 50000+119999)==1);
    /* Rest runs out: READY (not WORK), st_tick fires once, nothing advances by itself. */
    assert(!st_working(&s, 169000)); /* Working only after the rest ran out */
    assert(st_tick(&s, 170000) && s.phase==ST_READY && s.series==1 && s.phase_start==170000 && s.alerts==1);
    assert(!st_tick(&s, 170001) && !st_tick(&s, 170000+3600000u) && s.phase==ST_READY && s.series==1);
    assert(st_rest_left(&s, 171000)==0 && st_elapsed(&s, 171000)==0 && st_overrun(&s, 205999)==35);
    assert(!st_skip_rest(&s, 171000) && !st_series_done(&s, 171000) && !st_start(&s, 171000) && s.phase==ST_READY);
    /* Alert cadence: the entry burst covers [0, 2 s); then one per 2 s, no catch-up. */
    assert(!st_alert_due(&s, 170000) && !st_alert_due(&s, 171999));
    assert(st_alert_due(&s, 172000) && !st_alert_due(&s, 172000) && !st_alert_due(&s, 173999));
    assert(st_alert_due(&s, 174100) && !st_alert_due(&s, 175000));
    assert(st_alert_due(&s, 181000) && !st_alert_due(&s, 181500) && !st_alert_due(&s, 181999)); /* late tick: one burst */
    assert(st_alert_due(&s, 182000));
    for (i=0, n=0; i<=ST_ALERT_CAP_MS+60000u; i+=200) n+=(unsigned)st_alert_due(&s, 170000+i);
    assert(n==(ST_ALERT_CAP_MS-14000u)/ST_ALERT_PERIOD_MS); /* bursts from 14 s to the last before the cap, then silent */
    assert(!st_alert_due(&s, 170000+ST_ALERT_CAP_MS) && !st_alert_due(&s, 170000+ST_ALERT_CAP_MS+5000000u));
    assert(s.phase==ST_READY && s.series==1 && st_overrun(&s, 170000+ST_ALERT_CAP_MS+60000u)==(ST_ALERT_CAP_MS+60000u)/1000u);
    /* Working: series 2 starts at the tap, timed from it exactly like before. */
    assert(st_working(&s, 600000) && s.phase==ST_WORK && s.series==2 && s.phase_start==600000 && s.alerts==0);
    assert(st_elapsed(&s, 600000)==0 && st_elapsed(&s, 610500)==10 && !st_working(&s, 610000) && !st_alert_due(&s, 612000));
    assert(!st_tick(&s, 900000)); /* no rest while working */
    /* Skip rest unchanged: straight to WORK, no READY, no alerts. */
    assert(st_series_done(&s, 620000) && st_skip_rest(&s, 630000) && s.series==3 && s.phase==ST_WORK && s.phase_start==630000);
    assert(!st_tick(&s, 999999) && !st_alert_due(&s, 999999));
    s.phase_start=200000; /* keep the old totals below */
    assert(st_finish(&s, 250000) && s.phase==ST_DONE && s.series==3);
    assert(st_elapsed(&s, 999999)==249 && !st_series_done(&s, 260000) && !st_tick(&s, 999999));
    assert(st_start(&s, 300000) && s.series==1); /* Again */
    st_reset(&s); assert(s.phase==ST_SETUP);
    /* Last series after a READY still finishes to DONE; Back/reset from READY. */
    st_init(&s, 2, 15);
    assert(st_start(&s, 0) && st_series_done(&s, 10000) && st_tick(&s, 25000) && s.phase==ST_READY);
    assert(st_working(&s, 40000) && s.series==2 && st_finish(&s, 70000) && s.phase==ST_DONE);
    assert(st_elapsed(&s, 0)==70 && !st_tick(&s, 999999) && !st_alert_due(&s, 999999));
    st_init(&s, 3, 15);
    assert(st_start(&s, 0) && st_series_done(&s, 1000) && st_tick(&s, 16000) && s.phase==ST_READY);
    st_reset(&s); assert(s.phase==ST_SETUP && s.series==0 && s.alerts==0);
    assert(!st_working(&s, 20000) && !st_alert_due(&s, 20000) && st_series_add(&s, 1) && st_start(&s, 30000) && s.series==1);
    /* Single series finishes without a rest; tick wrap-around. */
    st_init(&s, 1, 60);
    assert(st_start(&s, 0xfffff000u) && st_finish(&s, 0x10u) && s.phase==ST_DONE && st_elapsed(&s, 0)==4);
    st_init(&s, 2, 60);
    assert(st_start(&s, 0xffff0000u) && st_series_done(&s, 0xffffff00u));
    assert(!st_tick(&s, 0xffffff00u+59999u) && st_tick(&s, 0xffffff00u+60000u) && s.phase==ST_READY && s.series==1);
    assert(s.phase_start==0xffffff00u+60000u && st_overrun(&s, 0xffffff00u+65000u)==5);
    /* Rest end across the wrap; READY starts at the exact rest end, not at the tick. */
    st_init(&s, 2, 15);
    assert(st_start(&s, 0xffff0000u) && st_series_done(&s, 0xffffd000u));     /* rest ends at 0x0a98 */
    assert(st_tick(&s, 0x0b00u) && s.phase_start==0xffffd000u+15000u && s.alerts==1);
    assert(!st_alert_due(&s, 0xffffd000u+16999u) && st_alert_due(&s, 0xffffd000u+17000u));
    assert(!st_alert_due(&s, 0xffffd000u+15000u+ST_ALERT_CAP_MS));
    assert(st_working(&s, 0x9000u) && s.series==2 && st_elapsed(&s, 0x9000u+3000u)==3);
    st_init(&s, 2, 15); /* very late tick (past the cap): READY, first burst only */
    assert(st_start(&s, 0) && st_series_done(&s, 0) && st_tick(&s, 15000u+ST_ALERT_CAP_MS+7000u) && s.alerts==ST_ALERT_CAP_MS/ST_ALERT_PERIOD_MS+1u);
    assert(!st_alert_due(&s, 15000u+ST_ALERT_CAP_MS+9000u));
    /* Timed work: 0 = Off; first + gives 30 s; 15 s steps; - from 15 s gives Off. */
    st_init(&s, 3, 60); assert(s.work_s==0 && !st_work_add(&s, -1) && st_work_add(&s, 1) && s.work_s==30);
    assert(st_work_add(&s, 1) && s.work_s==45 && st_work_add(&s, -1) && st_work_add(&s, -1) && s.work_s==15);
    assert(st_work_add(&s, -1) && s.work_s==0);
    s.work_s=600; assert(!st_work_add(&s, 1) && s.work_s==600);
    st_set_work(&s, 45); assert(s.work_s==45); st_set_work(&s, 50); assert(s.work_s==0); st_set_work(&s, 615); assert(s.work_s==0);
    st_set_work(&s, 0xffffffffu); assert(s.work_s==0);
    /* Timed series: counts down, ends by itself into REST, rest then READY; exact boundaries. */
    st_init(&s, 2, 15); st_set_work(&s, 30);
    assert(st_start(&s, 1000) && !st_work_add(&s, 1) && st_work_left(&s, 1000)==30 && st_work_left(&s, 1001)==30 && st_work_left(&s, 2000)==29);
    assert(!st_tick(&s, 1000+29999u) && st_work_left(&s, 1000+29999u)==1 && s.phase==ST_WORK);
    assert(st_tick(&s, 1000+30200u) && s.phase==ST_REST && s.series==1 && s.phase_start==31000u && st_work_left(&s, 40000)==0);
    assert(st_rest_left(&s, 31200u)==15 && !st_tick(&s, 31000u+14999u));
    assert(st_tick(&s, 46000u) && s.phase==ST_READY && s.series==1);
    assert(st_working(&s, 50000u) && st_work_left(&s, 50000u)==30 && st_tick(&s, 50000u+30000u) && s.phase==ST_REST && s.finished==80000u);
    /* Last timed series ends by itself in its rest, then DONE; the workout time ends at the exact work end. */
    st_init(&s, 1, 15); st_set_work(&s, 15);
    assert(st_start(&s, 0) && st_tick(&s, 15300u) && s.phase==ST_REST && s.finished==15000u && !st_tick(&s, 29999u) && st_tick(&s, 30000u) && s.phase==ST_DONE && st_elapsed(&s, 99999u)==15 && !st_tick(&s, 99999u));
    /* Manual end during a timed series still works (Rest early). */
    st_init(&s, 2, 15); st_set_work(&s, 60);
    assert(st_start(&s, 0) && st_series_done(&s, 10000u) && s.phase==ST_REST && st_work_left(&s, 10000u)==0);
    /* A very late tick finishes the work time, then the rest, one call each. */
    st_init(&s, 2, 15); st_set_work(&s, 15);
    assert(st_start(&s, 0) && st_tick(&s, 100000u) && s.phase==ST_REST && s.phase_start==15000u);
    assert(st_tick(&s, 100000u) && s.phase==ST_READY && s.phase_start==30000u && !st_tick(&s, 100000u));
    /* Untimed series never ends by the clock; wrap-around of a timed one. */
    st_init(&s, 2, 15); assert(st_start(&s, 0) && !st_tick(&s, 0x80000000u) && s.phase==ST_WORK);
    st_init(&s, 2, 15); st_set_work(&s, 30);
    assert(st_start(&s, 0xffffff00u) && !st_tick(&s, 0xffffff00u+29999u) && st_tick(&s, 0xffffff00u+30000u) && s.phase==ST_REST && s.phase_start==0xffffff00u+30000u);
    /* Reset keeps the choice. */
    st_reset(&s); assert(s.phase==ST_SETUP && s.work_s==30);
    /* Optional second side, with a rest and READY confirmation. */
    st_init(&s, 2, 30); st_set_work(&s, 15); st_set_side(&s, 15, 30);
    assert(st_start(&s, 0) && st_tick(&s, 15000) && s.phase==ST_REST && !s.side);
    assert(st_rest_left(&s, 15000)==15 && st_tick(&s, 30000) && s.phase==ST_READY);
    assert(st_working(&s, 35000) && s.side && s.series==1 && st_work_left(&s, 35000)==30);
    assert(st_tick(&s, 65000) && s.phase==ST_REST && st_rest_left(&s, 65000)==30);
    assert(st_skip_rest(&s, 70000) && !s.side && s.series==2);
    assert(st_series_done(&s, 71000) && st_skip_rest(&s, 72000) && s.side);
    assert(st_series_done(&s, 73000) && s.phase==ST_REST && st_rest_left(&s, 73000)==30 && st_skip_rest(&s, 74000) && s.phase==ST_DONE && s.finished==73000);
    /* Zero rest goes straight to side two; zero side time skips both side rows. */
    st_init(&s, 1, 15); st_set_work(&s, 15); st_set_side(&s, 0, 15);
    assert(st_start(&s, 0) && st_tick(&s, 15000) && s.phase==ST_WORK && s.side);
    assert(st_tick(&s, 30000) && s.phase==ST_REST && st_tick(&s, 45000) && s.phase==ST_DONE && s.finished==30000);
    st_init(&s, 1, 15); st_set_side(&s, 15, 0);
    assert(st_start(&s, 0) && st_finish(&s, 1000) && s.phase==ST_DONE);
    st_reset(&s); assert(st_side_add(&s, 1, 1) && s.side_work_s==15);
    assert(st_side_add(&s, 0, -1) && s.side_rest_s==0 && !st_side_add(&s, 0, -1));
    st_set_side(&s, 16, 0xffffffffu); assert(!s.side_rest_s && !s.side_work_s);
    /* After the last set: Finish ends at once; Rest counts the set rest down, then DONE with one alert, never READY. */
    st_init(&s, 2, 15);
    assert(st_start(&s, 0) && !st_last(&s) && !st_finish(&s, 1000) && s.phase==ST_WORK);           /* only on the last set */
    assert(st_series_done(&s, 1000) && !st_finish(&s, 2000) && st_skip_rest(&s, 2000) && st_last(&s));
    assert(st_series_done(&s, 10000) && s.phase==ST_REST && s.series==2 && st_rest_left(&s, 10000)==15);
    assert(!st_tick(&s, 24999) && st_tick(&s, 25000) && s.phase==ST_DONE && !st_tick(&s, 99999) && !st_alert_due(&s, 27000));
    assert(st_elapsed(&s, 99999)==10 && st_start(&s, 100000) && s.series==1 && !s.finished);        /* the rest is not workout time */
    st_init(&s, 1, 15); st_set_side(&s, 15, 15);                                                  /* side 1 of the last set is not the end */
    assert(st_start(&s, 0) && !st_last(&s) && !st_finish(&s, 500) && st_series_done(&s, 1000) && !st_last(&s));
    assert(st_tick(&s, 16000) && s.phase==ST_READY && st_working(&s, 17000) && s.side && st_last(&s) && st_finish(&s, 18000) && s.phase==ST_DONE);
    /* Pause: every clock stands still, and paused time is not workout time. */
    st_init(&s, 2, 30); st_set_work(&s, 60); assert(!st_pause(&s, 0));
    assert(st_start(&s, 1000) && st_pause(&s, 11000) && !st_pause(&s, 12000) && st_work_left(&s, 500000u)==50 && st_elapsed(&s, 500000u)==10);
    assert(!st_tick(&s, 500000u) && !st_series_done(&s, 500000u) && !st_skip_rest(&s, 500000u) && !st_working(&s, 500000u) && s.phase==ST_WORK);
    assert(st_resume(&s, 101000) && !st_resume(&s, 101000) && st_work_left(&s, 101000)==50 && st_tick(&s, 151000) && s.phase==ST_REST);
    assert(st_pause(&s, 161000) && st_rest_left(&s, 900000u)==20 && st_resume(&s, 171000) && !st_tick(&s, 190999) && st_tick(&s, 191000) && s.phase==ST_READY);
    assert(st_pause(&s, 191500) && !st_alert_due(&s, 195000) && st_overrun(&s, 195000)==0 && st_resume(&s, 201000) && st_working(&s, 202000));
    assert(st_series_done(&s, 212000) && st_last(&s) && s.phase==ST_REST && st_pause(&s, 213000) && st_resume(&s, 313000));
    assert(st_tick(&s, 342000) && s.phase==ST_DONE && !st_pause(&s, 342000) && st_elapsed(&s, 999999)==(212000-1000-90000-10000-9500)/1000);
    st_init(&s, 1, 30); assert(st_start(&s, 0) && st_pause(&s, 5000) && st_finish(&s, 90000) && s.phase==ST_DONE && !s.paused && st_elapsed(&s, 99000)==5);
    st_init(&s, 1, 30); assert(st_start(&s, 1000) && st_pause(&s, 990) && st_elapsed(&s, 5000)==0);
    puts("sets timer tests passed"); return 0;
}
