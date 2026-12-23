#ifndef FIT3_SETS_H
#define FIT3_SETS_H
/* Sets and rest timer model. A series has first-side work and, when configured,
   an inter-side rest and second-side work. Rest countdowns wait for confirmation;
   zero inter-side rest starts side two immediately. The last set also ends in a
   rest (before the next exercise), which runs out into DONE; st_finish skips it.
   WORK, REST and READY can be paused: the clock stands still until st_resume.
   Times use wrapping ticks. */
typedef unsigned char st_u8;
typedef unsigned short st_u16;
typedef unsigned int st_u32;
enum { ST_SETUP=0, ST_WORK=1, ST_REST=2, ST_DONE=3, ST_READY=4 };
#define ST_SERIES_MIN 1u
#define ST_SERIES_MAX 20u
#define ST_REST_MIN 15u   /* seconds */
#define ST_REST_MAX 600u
#define ST_REST_STEP 15u
#define ST_WORK_MIN 15u   /* seconds; 0 = Off */
#define ST_WORK_MAX 600u
#define ST_WORK_STEP 15u
#define ST_WORK_DEFAULT 30u   /* first + from Off */
/* READY alert: a vibration burst when the rest runs out, then one every
   ST_ALERT_PERIOD_MS until the user taps Working. After ST_ALERT_CAP_MS in READY
   the band stops vibrating (a forgotten band must not buzz for hours); the screen
   keeps waiting for Working, silently. 30 s / 2 s = 15 bursts at most. */
#define ST_ALERT_PERIOD_MS 2000u
#define ST_ALERT_CAP_MS 30000u
typedef struct {
    st_u8 total, series, phase, alerts;   /* alerts: bursts given in READY */
    st_u16 rest_s, work_s, side_rest_s, side_work_s;
    st_u8 side; /* 0: first side, 1: second side */
    st_u8 paused;
    st_u32 paused_at;
    /* work_s: 0 = untimed */
    st_u32 phase_start, started, finished;   /* READY: phase_start = when the rest ran out */
} SetsState;
static void st_init(SetsState *s, st_u8 total, st_u16 rest_s) {
    s->phase=ST_SETUP; s->series=0; s->alerts=0; s->work_s=0;
    s->side=0; s->side_rest_s=0; s->side_work_s=0;
    s->total=(total<ST_SERIES_MIN || total>ST_SERIES_MAX) ? 3 : total;
    s->rest_s=(rest_s<ST_REST_MIN || rest_s>ST_REST_MAX || rest_s%ST_REST_STEP) ? 120 : rest_s;
    s->phase_start=0; s->started=0; s->finished=0; s->paused=0; s->paused_at=0;
}
/* Setup adjustments; only in SETUP. Return 1 when the value changed. */
static int st_series_add(SetsState *s, int d) {
    int n=(int)s->total+d;
    if (s->phase!=ST_SETUP || n<(int)ST_SERIES_MIN || n>(int)ST_SERIES_MAX) return 0;
    s->total=(st_u8)n; return 1;
}
static int st_rest_add(SetsState *s, int d) {
    int n=(int)s->rest_s+d*(int)ST_REST_STEP;
    if (s->phase!=ST_SETUP || n<(int)ST_REST_MIN || n>(int)ST_REST_MAX) return 0;
    s->rest_s=(st_u16)n; return 1;
}
/* Work time: 0 (Off), then 15 s steps up to 10:00. + from Off gives 30 s, - from 15 s gives Off. */
static int st_work_add(SetsState *s, int d) {
    int n=(int)s->work_s;
    if (s->phase!=ST_SETUP) return 0;
    if (n==0) { if (d<=0) return 0; n=(int)ST_WORK_DEFAULT; }
    else { n+=d*(int)ST_WORK_STEP; if (n<(int)ST_WORK_MIN) n=0; }
    if (n>(int)ST_WORK_MAX) return 0;
    s->work_s=(st_u16)n; return 1;
}
/* Restore a saved work time; anything off the grid becomes Off. */
static void st_set_work(SetsState *s, st_u32 w) {
    s->work_s=(st_u16)((w>=ST_WORK_MIN && w<=ST_WORK_MAX && w%ST_WORK_STEP==0) ? w : 0);
}
/* Optional side intervals use zero to skip the interval. */
static int st_side_add(SetsState *s, int work, int d) {
    st_u16 *v=work ? &s->side_work_s : &s->side_rest_s;
    int n=(int)*v+d*(int)ST_WORK_STEP;
    if (s->phase!=ST_SETUP || n<0 || n>(int)ST_WORK_MAX) return 0;
    *v=(st_u16)n; return 1;
}
static void st_set_side(SetsState *s, st_u32 rest, st_u32 work) {
    s->side_rest_s=(st_u16)((rest<=ST_WORK_MAX && rest%ST_WORK_STEP==0) ? rest : 0);
    s->side_work_s=(st_u16)((work<=ST_WORK_MAX && work%ST_WORK_STEP==0) ? work : 0);
}
static st_u32 st_current_work(const SetsState *s) { return s->side ? s->side_work_s : s->work_s; }
static st_u32 st_current_rest(const SetsState *s) { return (!s->side && s->side_work_s) ? s->side_rest_s : s->rest_s; }
/* The workout's last work interval, or the rest after it. */
static int st_last(const SetsState *s) { return s->series>=s->total && (s->side || !s->side_work_s); }
static int st_active(const SetsState *s) { return s->phase==ST_WORK || s->phase==ST_REST || s->phase==ST_READY; }
/* The time the workout's clock shows. */
static st_u32 st_now(const SetsState *s, st_u32 now) { return s->paused ? s->paused_at : now; }
static int st_pause(SetsState *s, st_u32 now) {
    if (!st_active(s) || s->paused) return 0;
    if ((int)(now-s->phase_start)<0) now=s->phase_start;   /* a tap read just before the interval began */
    s->paused=1; s->paused_at=now; return 1;
}
/* Paused time is not workout time; in the rest after the last set that time is already final. */
static int st_resume(SetsState *s, st_u32 now) {
    st_u32 d=now-s->paused_at;
    if (!s->paused) return 0;
    s->paused=0; s->phase_start+=d;
    if (s->phase!=ST_REST || !st_last(s)) s->started+=d;
    return 1;
}
static void st_next_work(SetsState *s, st_u32 now) {
    if (!s->side && s->side_work_s) s->side=1;
    else { s->side=0; s->series++; }
    s->phase=ST_WORK; s->phase_start=now; s->alerts=0;
}
static int st_start(SetsState *s, st_u32 now) {
    if (s->phase!=ST_SETUP && s->phase!=ST_DONE) return 0;
    s->phase=ST_WORK; s->series=1; s->side=0; s->phase_start=now; s->started=now; s->finished=0; s->alerts=0; s->paused=0; return 1;
}
/* End work: move to the second side or the set rest. The workout time stops at the end of the last work. */
static int st_series_done(SetsState *s, st_u32 now) {
    if (s->phase!=ST_WORK || s->paused) return 0;
    if (!s->side && s->side_work_s) {
        if (!s->side_rest_s) st_next_work(s, now);
        else { s->phase=ST_REST; s->phase_start=now; }
        return 1;
    }
    if (st_last(s)) s->finished=now;
    s->phase=ST_REST; s->phase_start=now; return 1;
}
/* End the last work interval, paused or not, without the rest after it. */
static int st_finish(SetsState *s, st_u32 now) {
    if (s->phase!=ST_WORK || !st_last(s)) return 0;
    s->phase=ST_DONE; s->finished=st_now(s,now); s->paused=0; return 1;
}
/* End the rest early: start the next work interval, or finish after the last set. */
static int st_skip_rest(SetsState *s, st_u32 now) {
    if (s->phase!=ST_REST || s->paused) return 0;
    if (st_last(s)) { s->phase=ST_DONE; return 1; }
    st_next_work(s, now); return 1;
}
/* Returns 1 each time a phase ends by the clock (the caller gives a vibration burst):
   a timed WORK runs out -> REST, the next phase starting at the exact end, not at
   the tick; or a rest runs out: REST -> READY (DONE after the last set).
   A very late tick can finish a work time and then the rest: call again until 0. */
static int st_tick(SetsState *s, st_u32 now) {
    st_u32 rest=st_current_rest(s)*1000u, work=st_current_work(s)*1000u;
    if (s->paused) return 0;
    if (s->phase==ST_WORK && work && now-s->phase_start>=work) {
        st_u32 end=s->phase_start+work;
        st_series_done(s, end);
        return 1;
    }
    if (s->phase!=ST_REST || now-s->phase_start<rest) return 0;
    if (st_last(s)) { s->phase=ST_DONE; return 1; }
    s->phase=ST_READY; s->phase_start+=rest;
    rest=now-s->phase_start;   /* overrun so far; a very late tick is clamped to the cap */
    if (rest>ST_ALERT_CAP_MS) rest=ST_ALERT_CAP_MS;
    s->alerts=(st_u8)(rest/ST_ALERT_PERIOD_MS+1u);   /* this burst counts */
    return 1;
}
/* While READY: 1 when the caller should give another burst now. One burst per
   period; a late tick gives one burst, not a catch-up. Silent from the cap on. */
static int st_alert_due(SetsState *s, st_u32 now) {
    st_u32 over=now-s->phase_start;
    if (s->phase!=ST_READY || s->paused || over>=ST_ALERT_CAP_MS || over<(st_u32)s->alerts*ST_ALERT_PERIOD_MS) return 0;
    s->alerts=(st_u8)(over/ST_ALERT_PERIOD_MS+1u); return 1;
}
/* "Working" after a rest ran out starts the next work interval. */
static int st_working(SetsState *s, st_u32 now) {
    if (s->phase!=ST_READY || s->paused) return 0;
    st_next_work(s, now); return 1;
}
/* Seconds since the rest ran out (READY), else 0. */
static st_u32 st_overrun(const SetsState *s, st_u32 now) {
    return s->phase==ST_READY ? (st_now(s,now)-s->phase_start)/1000u : 0;
}
/* Rest seconds left, rounded up (2:00 shows until the first full second passes). */
static st_u32 st_rest_left(const SetsState *s, st_u32 now) {
    st_u32 total=st_current_rest(s)*1000u, gone=st_now(s,now)-s->phase_start;
    if (s->phase!=ST_REST || gone>=total) return 0;
    return (total-gone+999u)/1000u;
}
/* Timed WORK: seconds left, rounded up; 0 when untimed or not working. */
static st_u32 st_work_left(const SetsState *s, st_u32 now) {
    st_u32 total=st_current_work(s)*1000u, gone=st_now(s,now)-s->phase_start;
    if (s->phase!=ST_WORK || !total || gone>=total) return 0;
    return (total-gone+999u)/1000u;
}
/* Seconds in the current series (WORK), or the whole workout (DONE). */
static st_u32 st_elapsed(const SetsState *s, st_u32 now) {
    if (s->phase==ST_WORK) return (st_now(s,now)-s->phase_start)/1000u;
    if (s->phase==ST_DONE) return (s->finished-s->started)/1000u;
    return 0;
}
static void st_reset(SetsState *s) { s->phase=ST_SETUP; s->series=0; s->alerts=0; s->paused=0; }
#endif
