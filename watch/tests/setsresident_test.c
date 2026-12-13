/* Deterministic worker/GUI protocol tests; firmware threading is checked separately. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../setsresident.h"

int main(void) {
    SetsResident r; SetsState initial, s; unsigned i;
    memset(&r, 0, sizeof r);
    st_init(&r.model, 3, 15); sr_publish(&r);
    st_init(&initial, 2, 15); st_set_work(&initial, 15); st_set_side(&initial, 15, 30);
    assert(sr_send(&r, SR_START, 1000, &initial));
    assert(!sr_step(&r, 1000) && sr_snapshot(&r, &s));
    assert(s.phase==ST_WORK && s.series==1 && !s.side);
    /* No GUI is present: the worker still finishes work and rest and alerts. */
    assert((sr_step(&r, 16000) & SR_TIMED_ALERT) && sr_snapshot(&r, &s));
    assert(s.phase==ST_REST && s.phase_start==16000);
    assert(sr_step(&r, 31000) && sr_snapshot(&r, &s));
    assert(s.phase==ST_READY && !s.side && s.series==1);
    assert(!sr_step(&r, 31001));
    assert(sr_step(&r, 33000)==SR_REPEAT_ALERT);
    /* Reattached GUI starts the second side. */
    assert(sr_send(&r, SR_ACTION, 34000, 0));
    assert(!sr_step(&r, 34000) && sr_snapshot(&r, &s));
    assert(s.phase==ST_WORK && s.side && s.series==1 && s.phase_start==34000);
    assert(sr_step(&r, 64000) && sr_snapshot(&r, &s));
    assert(s.phase==ST_REST && s.side && s.series==1);
    assert(sr_send(&r, SR_STOP, 65000, 0));
    assert(!sr_step(&r, 65000) && sr_snapshot(&r, &s));
    assert(s.phase==ST_SETUP && s.work_s==15 && s.side_work_s==30);
    /* Queue fullness must be reported and must not overwrite unread commands. */
    for (i=0; i<SR_QUEUE; i++) assert(sr_send(&r, SR_STOP, i, 0));
    assert(!sr_send(&r, SR_START, 42, &initial));
    assert(!sr_step(&r, 65001) && r.rd==r.wr);
    assert(sr_send(&r, SR_START, 70000, &initial));
    assert(!sr_step(&r, 70000) && sr_snapshot(&r, &s) && s.phase==ST_WORK);
    /* A tap on the old work screen at expiry must not skip the new rest. */
    assert(sr_send(&r, SR_ACTION, 85000, &s));
    assert(sr_step(&r, 85000) && sr_snapshot(&r, &s));
    assert(s.phase==ST_REST && s.phase_start==85000);
    /* A tap timestamp captured before the new phase must not underflow it. */
    assert(!sr_advance(&r.model, 84999));
    assert(r.model.phase==ST_REST && r.model.phase_start==85000);
    /* A snapshot must not accept a publication in progress. */
    r.seq |= 1u; assert(!sr_snapshot(&r, &s)); r.seq++;
    puts("sets resident tests passed");
    return 0;
}
