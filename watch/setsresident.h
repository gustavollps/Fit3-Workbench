#ifndef FIT3_SETS_RESIDENT_H
#define FIT3_SETS_RESIDENT_H
/* Single GUI producer, single worker consumer. Worker owns model. Snapshot is
   published with a sequence counter; commands are published before wr. */
#include "sets.h"
#include "gesture.h"
#define SR_QUEUE 8u
#define SR_MAGIC 0x31525353u
#define SR_ABI 7u                     /* 7: pause, and punches */
#define SR_IMAGE_MAX 0x6000u
#define SR_RELOC_MAX 0x200u
#define SR_STACK 4096u
#define SR_SLOT_ADDR 0x200f6becu
#define SR_SLOT_FLASH 0x2c3af908u
#define SR_BARRIER() __sync_synchronize()
#define SR_TIMED_ALERT 1u
#define SR_REPEAT_ALERT 2u
#define SR_EMIL_SHORT 4u
#define SR_EMIL_END 8u
#define SR_EMIL_WAKE 16u
#define SR_EMIL_LOAD_END 32u
#define SR_EMIL_EX_END 64u
#define SR_PUNCH 128u                 /* a double punch was recognised */
/* Double punches (gesture.h, docs/gestures.md "Set timer") */
#define SR_PUNCH_HZ 50u
#define SR_PUNCH_FRESH_MS 2000u       /* longer than a gesture and its delivery: see sr_punch */
#define SR_LISTEN_CAP_MS 900000u      /* a workout nobody touched for 15 min stops listening, to spare the battery; the longest rest is 10 min */
#define SR_DEAF_MS 3000u              /* no sample for this long: subscribe again */
enum { SR_START=1, SR_ACTION=2, SR_STOP=3, SR_EMIL_START=4, SR_EMIL_PAUSE=5, SR_EMIL_STOP=6, SR_EMIL_SKIP=7, SR_FINISH=8, SR_PAUSE=9 };
typedef struct { st_u32 op, now, check; SetsState initial; } SrCommand;
typedef struct { st_u32 started, left; st_u8 running, paused, done, exercise, repetition, rest, preparing; } SrEmil;
typedef struct {
    st_u32 magic, abi, size;
    volatile st_u32 wr, rd, seq;
    SrCommand q[SR_QUEUE];
    SetsState model;
    SrEmil emil, published_emil;
    volatile SetsState published;
    volatile st_u32 wake_seq;
    st_u32 wake_seen, wake_pending, wake_stage, wake_slot, wake_since;
    void *wake_timer;
    void *wake_roots[8];
    void *image, *thread;
    void *volatile signal;
    st_u8 signal_initialized;
    /* The sensor-hub task writes punch, heard, punch_kind and punch_wr while listen is set; the worker owns the rest. */
    GsPunches punch;
    volatile st_u32 listen, heard, active_at, punch_kind, punch_wr;
    st_u32 punch_rd, subscribed;
    st_u32 image_size, reloc_len, app_off;
    struct { const char *name; st_u32 attr_bits; void *cb_mem; st_u32 cb_size; void *stack_mem; st_u32 stack_size; int priority; st_u32 tz_module, reserved; } attr;
} SetsResident;
typedef char sr_size_bound[(sizeof(SetsResident)+SR_IMAGE_MAX+SR_RELOC_MAX+SR_STACK <= 32u*1024u) ? 1 : -1];
/* Command bytes are only reused after rd advances; GUI is the only producer. */
static int sr_send_checked(SetsResident *r, st_u32 op, st_u32 now, const SetsState *initial, st_u32 emil_key) {
    st_u32 w=r->wr; SrCommand *c;
    if (w-r->rd>=SR_QUEUE) return 0;
    c=&r->q[w%SR_QUEUE]; c->op=op; c->now=now; c->check=op==SR_EMIL_SKIP ? emil_key : ((op==SR_ACTION || op==SR_FINISH || op==SR_STOP) && initial!=0);
    if (initial) c->initial=*initial;
    SR_BARRIER(); r->wr=w+1u; return 1;
}
static inline int sr_send(SetsResident *r, st_u32 op, st_u32 now, const SetsState *initial) {
    return sr_send_checked(r,op,now,initial,0);
}
/* Zero means unchecked (host tests); GUI skips name the displayed interval. */
static st_u32 sr_emil_key(unsigned exercise, unsigned repetition, unsigned phase) {
    return 1u+(exercise*6u+repetition)*3u+phase;
}
static void sr_publish(SetsResident *r) {
    r->seq++; SR_BARRIER(); r->published=r->model; SR_BARRIER(); r->seq++;
}
static int sr_snapshot(SetsResident *r, SetsState *out) {
    unsigned i; for (i=0;i<8;i++) { st_u32 a=r->seq, b; if (a&1u) continue;
        SR_BARRIER(); *out=r->published; SR_BARRIER(); b=r->seq;
        if (a==b) return 1;
    } return 0;
}
static int sr_emil_snapshot(SetsResident *r, SrEmil *out) {
    unsigned i; for (i=0;i<8;i++) { st_u32 a=r->seq,b; if (a&1u) continue;
        SR_BARRIER(); *out=r->published_emil; SR_BARRIER(); b=r->seq;
        if (a==b) return 1;
    } return 0;
}
/* Compare the identity of the interval the user actually saw, not just its
   phase: two consecutive series can both be WORK or REST. */
static int sr_same_interval(const SetsState *a, const SetsState *b) {
    return a->phase==b->phase && a->series==b->series && a->side==b->side && a->phase_start==b->phase_start && a->paused==b->paused;
}
/* The main button: end the set, start the next one, resume, or restart from the done screen. */
static void sr_main_action(SetsState *m, st_u32 now) {
    if (m->paused) st_resume(m,now);
    else if (m->phase==ST_WORK) st_series_done(m,now);
    else if (m->phase==ST_REST) st_skip_rest(m,now);
    else if (m->phase==ST_READY) st_working(m,now);
    else if (m->phase==ST_DONE) st_start(m,now);   /* Again: the same workout from set 1 */
}
/* Side punch: pause. Forward punch: the main button. Nothing stops the workout and nothing happens outside it.
   A punch made just before a timed interval ran out arrives after it; it was not meant for the new interval, so a forward
   punch is ignored that early. READY is the exception: starting the set is what it asked for either way. */
static int sr_punch(SetsState *m, st_u32 kind, st_u32 now) {
    if (!st_active(m) || kind==GS_NONE) return 0;
    if (kind==GS_SIDE) st_pause(m,now);
    else if (m->paused || m->phase==ST_READY || now-m->phase_start>=SR_PUNCH_FRESH_MS) sr_main_action(m,now);
    return (int)SR_PUNCH;
}
static int sr_wants_punches(const SetsResident *r, st_u32 now) {
    return st_active(&r->model) && ((int)(now-r->active_at)<0 || now-r->active_at<SR_LISTEN_CAP_MS);
}
/* One accelerometer sample, on the sensor-hub task. 1: wake the worker. */
static int sr_hear(SetsResident *r, int x, int y, int z, st_u32 now) {
    st_u32 kind;
    if (!r->listen) return 0;
    r->heard=now; kind=gs_punches(&r->punch,x,y,z);
    if (!kind) return 0;
    r->punch_kind=kind; SR_BARRIER(); r->punch_wr++; return 1;
}
static int sr_advance(SetsState *m, st_u32 now) {
    int buzz=0, i;
    if (m->paused) return 0;
    /* A tap can be preempted after reading the clock, while the worker
       advances into a later interval. Do not interpret that old timestamp as
       an unsigned wraparound and immediately expire the new interval. */
    if ((m->phase==ST_WORK || m->phase==ST_REST || m->phase==ST_READY) &&
        (int)(now-m->phase_start)<0) return 0;
    for (i=0;i<4 && st_tick(m,now);i++) buzz |= SR_TIMED_ALERT;
    if (st_alert_due(m,now)) buzz |= SR_REPEAT_ALERT;
    return buzz;
}
/* Emil's routine is also owned by the resident worker. Return the
   alert flags due now: pattern 4 at ordinary loading and rest expiry,
   pattern 8 at exercise boundaries, short at each
   of the last five seconds, and LCD wake at the first countdown cue.
   Late ticks coalesce rather than replay cues. */
static unsigned sr_emil_next(SrEmil *e) {
    unsigned buzz=0;
    if (e->preparing) { e->preparing=0; e->left=10000; buzz|=SR_EMIL_END; }
    else if (!e->rest) {
        if (e->exercise==5 && e->repetition==1) {
            e->running=0; e->paused=0; e->done=1; e->left=0;
            return SR_EMIL_LOAD_END|SR_EMIL_WAKE;
        }
        e->rest=1; e->left=20000;
        buzz|=(e->repetition+1==((e->exercise<2)?6:2)) ? SR_EMIL_EX_END : SR_EMIL_LOAD_END;
    }
    else {
        e->rest=0; buzz|=SR_EMIL_END;
        if (++e->repetition>=((e->exercise<2)?6:2)) {
            e->repetition=0;
            if (++e->exercise>=6) { e->running=0; e->done=1; e->exercise=5; e->repetition=1; e->left=0; return buzz; }
        }
        e->left=10000;
    }
    return buzz;
}
static unsigned sr_emil_advance(SrEmil *e, st_u32 now) {
    unsigned buzz=0; st_u32 elapsed;
    if (!e->running || e->paused) return 0;
    if ((int)(now-e->started)<0) return 0;
    elapsed=now-e->started;
    while (elapsed>=e->left && e->running) {
        elapsed-=e->left;
        buzz|=sr_emil_next(e);
        e->started=now-elapsed;
    }
    if (e->running) {
        /* Compare rounded-up seconds before and after advancing; updating left
           below consumes the crossing, including across pause/resume. */
        st_u32 before=(e->left+999u)/1000u;
        st_u32 after=(e->left-elapsed+999u)/1000u;
        if ((e->rest || e->preparing) && after<=5u && after<before) {
            buzz|=SR_EMIL_SHORT;
            if (before>5u) buzz|=SR_EMIL_WAKE;
        }
        e->left-=elapsed; e->started=now;
    }
    return buzz;
}
/* GUI-side keep-awake policy; no persistent screen-off override. */
static int sr_emil_keep_awake(const SrEmil *e, st_u32 now) {
    st_u32 elapsed;
    if (!e->running || e->paused || (!e->rest && !e->preparing)) return 0;
    elapsed=(int)(now-e->started)>=0 ? now-e->started : 0;
    return elapsed<e->left && e->left-elapsed<=5000u;
}
/* The worker's next wait in ms, or SR_PARK: wait for a GUI command with no timeout (docs/resident-services.md "Park the workers").
   Emil running (not paused): 200 ms, to not skip a second boundary. A timed Sets phase: 1 s (a timed work interval, a rest, READY while its
   repeat alerts last). Everything else parks: setup or done, an untimed work interval, READY past ST_ALERT_CAP_MS (silent until "Working"),
   a paused workout, with Emil stopped, paused or done. Nothing there changes without a command or a punch, and both give the semaphore. */
#define SR_PARK 0xffffffffu
static st_u32 sr_period_ms(const SetsState *m, const SrEmil *e, st_u32 now) {
    if (e->running && !e->paused) return 200u;
    if (m->paused) return SR_PARK;
    if (m->phase==ST_REST) return 1000u;
    if (m->phase==ST_WORK && st_current_work(m)) return 1000u;
    if (m->phase==ST_READY && ((int)(now-m->phase_start)<0 || now-m->phase_start<ST_ALERT_CAP_MS)) return 1000u;
    return SR_PARK;
}
static void sr_publish_all(SetsResident *r) {
    r->seq++; SR_BARRIER(); r->published=r->model; r->published_emil=r->emil; SR_BARRIER(); r->seq++;
}
/* At most SR_QUEUE commands: the producer may post more while this runs.
   Advance to each tap first, and reject a stale ACTION at a phase boundary. */
static int sr_step(SetsResident *r, st_u32 now) {
    int buzz=0; unsigned ebuzz=0; st_u32 rd=r->rd, end=r->wr;
    if (end-rd>SR_QUEUE) { r->rd=end; return 0; }
    if (rd!=end) r->active_at=now;
    while (rd!=end) {
        SrCommand *c=&r->q[rd%SR_QUEUE]; SR_BARRIER();
        if ((int)(c->now-now)>0) now=c->now; /* producer may preempt after now was read */
        buzz |= sr_advance(&r->model,c->now);
        ebuzz |= sr_emil_advance(&r->emil,c->now);
        if (c->op==SR_START && (r->model.phase==ST_SETUP || r->model.phase==ST_DONE)) {
            r->model=c->initial; st_start(&r->model,c->now);
        } else if (c->op==SR_STOP) { if (!c->check || sr_same_interval(&r->model,&c->initial)) { st_reset(&r->model); buzz=0; } }
        else if (c->op==SR_PAUSE) st_pause(&r->model,c->now);
        else if (c->op==SR_EMIL_START) {
            if (r->emil.done || (!r->emil.running && !r->emil.paused)) { r->emil.started=0; r->emil.left=5000u; r->emil.running=0; r->emil.paused=0; r->emil.done=0; r->emil.exercise=0; r->emil.repetition=0; r->emil.rest=0; r->emil.preparing=1; ebuzz|=SR_EMIL_SHORT|SR_EMIL_WAKE; }
            if (!r->emil.running || r->emil.paused) { r->emil.running=1; r->emil.paused=0; r->emil.started=c->now; }
        } else if (c->op==SR_EMIL_PAUSE) {
            if (r->emil.running && !r->emil.paused) r->emil.paused=1;
        } else if (c->op==SR_EMIL_SKIP) {
            if (r->emil.running && (!c->check || c->check==sr_emil_key(r->emil.exercise,r->emil.repetition,r->emil.preparing?2:r->emil.rest))) {
                ebuzz=sr_emil_next(&r->emil);
                r->emil.started=c->now;
                if (!r->emil.running) r->emil.paused=0;
            }
        } else if (c->op==SR_EMIL_STOP) { ebuzz=0; r->emil.started=0; r->emil.left=10000u; r->emil.running=0; r->emil.paused=0; r->emil.done=0; r->emil.exercise=0; r->emil.repetition=0; r->emil.rest=0; r->emil.preparing=0; }
        else if (c->op==SR_ACTION && (!c->check || sr_same_interval(&r->model,&c->initial))) sr_main_action(&r->model,c->now);
        else if (c->op==SR_FINISH && (!c->check || sr_same_interval(&r->model,&c->initial))) st_finish(&r->model,c->now);
        rd++;
    }
    buzz |= sr_advance(&r->model,now);
    if (r->punch_wr!=r->punch_rd) {
        r->punch_rd=r->punch_wr; SR_BARRIER();
        buzz |= sr_punch(&r->model,r->punch_kind,now);
    }
    if (buzz) r->active_at=now;
    ebuzz|=sr_emil_advance(&r->emil,now);
    sr_publish_all(r); SR_BARRIER(); r->rd=rd; return buzz | (int)ebuzz;
}
#endif
