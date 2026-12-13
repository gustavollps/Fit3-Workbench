#ifndef FIT3_SETS_RESIDENT_H
#define FIT3_SETS_RESIDENT_H
/* Single GUI producer, single worker consumer. Worker owns model. Snapshot is
   published with a sequence counter; commands are published before wr. */
#include "sets.h"
#define SR_QUEUE 8u
#define SR_MAGIC 0x31525353u
#define SR_ABI 1u
#define SR_IMAGE_MAX 0x3000u
#define SR_RELOC_MAX 0x800u
#define SR_STACK 4096u
#define SR_SLOT_ADDR 0x200f6becu
#define SR_SLOT_FLASH 0x2c3af908u
#define SR_BARRIER() __sync_synchronize()
#define SR_TIMED_ALERT 1u
#define SR_REPEAT_ALERT 2u
enum { SR_START=1, SR_ACTION=2, SR_STOP=3 };
typedef struct { st_u32 op, now, check; SetsState initial; } SrCommand;
typedef struct {
    st_u32 magic, abi, size;
    volatile st_u32 wr, rd, seq;
    SrCommand q[SR_QUEUE];
    SetsState model;
    volatile SetsState published;
    volatile st_u32 wake_seq;
    st_u32 wake_seen, wake_pending, wake_stage, wake_slot, wake_since;
    void *wake_timer;
    void *wake_roots[8];
    void *image, *thread;
    st_u32 image_size, reloc_len, app_off;
    struct { const char *name; st_u32 attr_bits; void *cb_mem; st_u32 cb_size; void *stack_mem; st_u32 stack_size; int priority; st_u32 tz_module, reserved; } attr;
} SetsResident;
typedef char sr_size_bound[(sizeof(SetsResident)+SR_IMAGE_MAX+SR_RELOC_MAX+SR_STACK <= 20u*1024u) ? 1 : -1];
/* Command bytes are only reused after rd advances; GUI is the only producer. */
static int sr_send(SetsResident *r, st_u32 op, st_u32 now, const SetsState *initial) {
    st_u32 w=r->wr; SrCommand *c;
    if (w-r->rd>=SR_QUEUE) return 0;
    c=&r->q[w%SR_QUEUE]; c->op=op; c->now=now; c->check=(op==SR_ACTION && initial!=0);
    if (initial) c->initial=*initial;
    SR_BARRIER(); r->wr=w+1u; return 1;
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
/* Compare the identity of the interval the user actually saw, not just its
   phase: two consecutive series can both be WORK or REST. */
static int sr_same_interval(const SetsState *a, const SetsState *b) {
    return a->phase==b->phase && a->series==b->series && a->side==b->side && a->phase_start==b->phase_start;
}
static int sr_advance(SetsState *m, st_u32 now) {
    int buzz=0, i;
    /* A tap can be preempted after reading the clock, while the worker
       advances into a later interval. Do not interpret that old timestamp as
       an unsigned wraparound and immediately expire the new interval. */
    if ((m->phase==ST_WORK || m->phase==ST_REST || m->phase==ST_READY) &&
        (int)(now-m->phase_start)<0) return 0;
    for (i=0;i<4 && st_tick(m,now);i++) buzz |= SR_TIMED_ALERT;
    if (st_alert_due(m,now)) buzz |= SR_REPEAT_ALERT;
    return buzz;
}
/* At most SR_QUEUE commands: the producer may post more while this runs.
   Advance to each tap first, and reject a stale ACTION at a phase boundary. */
static int sr_step(SetsResident *r, st_u32 now) {
    int buzz=0; st_u32 rd=r->rd, end=r->wr;
    if (end-rd>SR_QUEUE) { r->rd=end; return 0; }
    while (rd!=end) {
        SrCommand *c=&r->q[rd%SR_QUEUE]; SR_BARRIER();
        if ((int)(c->now-now)>0) now=c->now; /* producer may preempt after now was read */
        buzz |= sr_advance(&r->model,c->now);
        if (c->op==SR_START && (r->model.phase==ST_SETUP || r->model.phase==ST_DONE)) {
            r->model=c->initial; st_start(&r->model,c->now);
        } else if (c->op==SR_STOP) { st_reset(&r->model); buzz=0; }
        else if (c->op==SR_ACTION && (!c->check || sr_same_interval(&r->model,&c->initial))) {
            if (r->model.phase==ST_WORK) st_series_done(&r->model,c->now);
            else if (r->model.phase==ST_REST) st_skip_rest(&r->model,c->now);
            else if (r->model.phase==ST_READY) st_working(&r->model,c->now);
            else if (r->model.phase==ST_DONE) st_reset(&r->model);
        }
        rd++;
    }
    buzz |= sr_advance(&r->model,now);
    sr_publish(r); SR_BARRIER(); r->rd=rd; return buzz;
}
#endif
