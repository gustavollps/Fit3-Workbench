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
    /* Full Emil schedule: no GUI, exact boundary cues and no duplicates. */
    memset(&r,0,sizeof r); st_init(&r.model,3,120);
    assert(sr_send(&r,SR_EMIL_START,1000,0));
    assert(sr_step(&r,1000)==(SR_EMIL_SHORT|SR_EMIL_WAKE));
    assert(r.emil.preparing && r.emil.left==5000);
    assert(sr_emil_keep_awake(&r.emil,1000));
    for (i=1;i<5;i++) {
        assert(sr_step(&r,1000+i*1000)==SR_EMIL_SHORT);
        assert(!sr_step(&r,1000+i*1000));
        assert(sr_emil_keep_awake(&r.emil,1000+i*1000));
    }
    assert(sr_step(&r,6000)==SR_EMIL_END);
    assert(!r.emil.preparing && !r.emil.rest && r.emil.left==10000);
    assert(!sr_emil_keep_awake(&r.emil,6000));
    for (i=0;i<20;i++) {
        unsigned j, t=6000+i*30000u;
        assert(!sr_step(&r,t+9999));
        if (i==19) {
            assert(sr_step(&r,t+10000)==(SR_EMIL_LOAD_END|SR_EMIL_WAKE));
            assert(r.emil.done && !r.emil.running && !r.emil.rest && !r.emil.left);
            assert(!sr_step(&r,t+10001));
            break;
        }
        assert(sr_step(&r,t+10000)==(int)((i==5 || i==11 || i==13 || i==15 || i==17) ? SR_EMIL_EX_END : SR_EMIL_LOAD_END));
        assert(!sr_step(&r,t+24999));
        assert(!sr_emil_keep_awake(&r.emil,t+24999));
        for (j=0;j<5;j++) {
            assert(sr_step(&r,t+25000+j*1000)==(int)(SR_EMIL_SHORT | (j==0?SR_EMIL_WAKE:0u)));
            assert(!sr_step(&r,t+25001+j*1000));
            assert(sr_emil_keep_awake(&r.emil,t+25001+j*1000));
        }
        assert(sr_step(&r,t+30000)==SR_EMIL_END);
        assert(!sr_step(&r,t+30000));
        assert(!sr_emil_keep_awake(&r.emil,t+30000));
        if (i==5) assert(r.emil.exercise==1 && r.emil.repetition==0);
        if (i==11) assert(r.emil.exercise==2 && r.emil.repetition==0);
    }
    assert(r.emil.done && !r.emil.running && !r.emil.left);
    assert(!sr_step(&r,586001));
    /* Pause crossing a warning consumes it once; resume preserves time. */
    assert(sr_send(&r,SR_EMIL_START,700000,0)); assert(sr_step(&r,700000)==(SR_EMIL_SHORT|SR_EMIL_WAKE));
    assert(sr_step(&r,705000)==SR_EMIL_END);
    assert(sr_step(&r,715000)==SR_EMIL_LOAD_END);
    assert(sr_send(&r,SR_EMIL_PAUSE,730000,0));
    assert(sr_step(&r,730500)==(SR_EMIL_SHORT|SR_EMIL_WAKE) && r.emil.paused && r.emil.left==5000);
    assert(!sr_step(&r,740000));
    assert(!sr_emil_keep_awake(&r.emil,740000));
    assert(sr_send(&r,SR_EMIL_START,740000,0)); assert(!sr_step(&r,740000));
    assert(!sr_step(&r,740999));
    assert(sr_step(&r,741000)==SR_EMIL_SHORT);
    /* Late sampling coalesces missed short cues, expiry remains distinct. */
    assert(sr_step(&r,744500)==SR_EMIL_SHORT);
    assert(sr_step(&r,745000)==SR_EMIL_END);
    assert(!sr_step(&r,745001));
    /* Stop suppresses a cue crossed by the stop command itself. */
    assert(sr_send(&r,SR_EMIL_STOP,755000,0)); assert(!sr_step(&r,755000));
    assert(!r.emil.running && !r.emil.done);
    /* Pause/resume during preparation does not restart or replay the cue. */
    assert(sr_send(&r,SR_EMIL_START,800000,0));
    assert(sr_step(&r,800000)==(SR_EMIL_SHORT|SR_EMIL_WAKE));
    assert(sr_send(&r,SR_EMIL_PAUSE,801200,0));
    assert(sr_step(&r,801200)==SR_EMIL_SHORT && r.emil.preparing && r.emil.left==3800);
    assert(!sr_emil_keep_awake(&r.emil,801200));
    assert(sr_send(&r,SR_EMIL_START,810000,0));
    assert(!sr_step(&r,810000) && r.emil.preparing && r.emil.left==3800);
    assert(sr_emil_keep_awake(&r.emil,810000));
    assert(sr_step(&r,813800)==SR_EMIL_END && !r.emil.preparing);
    /* Skip is a single phase transition, with a fresh interval and one
       transition alert. Idle holds do nothing; paused holds stay paused. */
    memset(&r,0,sizeof r); st_init(&r.model,3,120);
    assert(sr_send(&r,SR_EMIL_SKIP,1000,0)); assert(!sr_step(&r,1000));
    assert(sr_send(&r,SR_EMIL_START,2000,0));
    assert(sr_step(&r,2000)==(SR_EMIL_SHORT|SR_EMIL_WAKE));
    assert(sr_send(&r,SR_EMIL_SKIP,2500,0)); assert(sr_step(&r,2500)==SR_EMIL_END);
    assert(!r.emil.preparing && !r.emil.rest && r.emil.left==10000);
    assert(!sr_step(&r,2500));
    assert(sr_send(&r,SR_EMIL_SKIP,3000,0)); assert(sr_step(&r,3000)==SR_EMIL_LOAD_END);
    assert(r.emil.rest && r.emil.left==20000);
    assert(sr_send(&r,SR_EMIL_PAUSE,3500,0)); assert(!sr_step(&r,3500));
    assert(sr_send(&r,SR_EMIL_SKIP,4000,0)); assert(sr_step(&r,4000)==SR_EMIL_END);
    assert(r.emil.paused && !r.emil.rest && r.emil.repetition==1 && r.emil.left==10000);
    assert(!sr_step(&r,50000) && r.emil.left==10000);
    assert(sr_send(&r,SR_EMIL_START,50000,0)); assert(!sr_step(&r,50000));
    assert(!r.emil.paused && r.emil.left==10000);
    r.emil.exercise=0; r.emil.repetition=5; r.emil.rest=0;
    assert(sr_send(&r,SR_EMIL_SKIP,50500,0)); assert(sr_step(&r,50500)==SR_EMIL_EX_END);
    assert(r.emil.rest && r.emil.left==20000);
    assert(sr_send(&r,SR_EMIL_SKIP,51000,0)); assert(sr_step(&r,51000)==SR_EMIL_END);
    assert(r.emil.exercise==1 && r.emil.repetition==0 && !r.emil.rest);
    r.emil.exercise=5; r.emil.repetition=1; r.emil.rest=0; r.emil.paused=1;
    assert(sr_send(&r,SR_EMIL_SKIP,52000,0)); assert(sr_step(&r,52000)==(SR_EMIL_LOAD_END|SR_EMIL_WAKE));
    assert(r.emil.done && !r.emil.running && !r.emil.paused && !r.emil.left);
    /* At natural expiry a stale skip must not also skip the next phase. */
    assert(sr_send(&r,SR_EMIL_START,60000,0));
    assert(sr_step(&r,60000)==(SR_EMIL_SHORT|SR_EMIL_WAKE));
    assert(sr_send_checked(&r,SR_EMIL_SKIP,65000,0,sr_emil_key(0,0,2)));
    assert(sr_step(&r,65000)==SR_EMIL_END);
    assert(!r.emil.preparing && !r.emil.rest && r.emil.left==10000);
    /* Wraparound during rest. */
    { SrEmil e={0}; e.running=1; e.rest=1; e.left=6000; e.started=0xfffffff0u;
      assert(sr_emil_advance(&e,e.started+1000)==(SR_EMIL_SHORT|SR_EMIL_WAKE));
      assert(sr_emil_advance(&e,e.started+5000)==SR_EMIL_END); }
    puts("sets resident tests passed");
    return 0;
}
