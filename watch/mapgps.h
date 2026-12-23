/* GPS acquisition status the companion writes to MAP_DIR "/mapgps.bin" (watch/mapdir.h) while the band's Map app waits for a fix (docs/map-app.md, "GPS status"):
   12 bytes little endian: "GPS1", u32 sequence (bumped on every write, also by the phone's 2 s heartbeat), u8 state (0 idle, 1 acquiring,
   2 unavailable, 3 stopped: the phone's answer to "GPS OFF"), u8 reason (0 none, 1 permission denied, 2 location off, 3 no fix before the phone's timeout, 4 no GPS provider, 5 no route on the phone, 6 start from the phone app, 7 more phone permissions needed), u16 zero.
   A short or foreign read is "no record". The first record read after the app opened is only a baseline (a file left by an earlier session is not shown).
   mg_text decides what the app shows; freestanding, host-tested (watch/tests/mapgps_test.c). */
#ifndef FIT3_MAPGPS_H
#define FIT3_MAPGPS_H
#include "mapdraw.h"

#define MG_BYTES 12u
#define MG_ACQUIRING_LIVE_MS 7000u      /* an "acquiring" record is a 2 s heartbeat: no new one for this long and the phone is gone */
#define MG_UNAVAILABLE_LIVE_MS 30000u   /* legacy heartbeat interval boundary; a received failure is retained until recovery */
#define MG_NOREPLY_MS 30000u            /* after a request on the band: this long with no record at all, then "No reply from phone" */
#define MG_REQUEST_LIVE_MS 90000u       /* the request is forgotten after this */
#define MG_FN static __attribute__((unused))

enum { MG_IDLE = 0, MG_ACQUIRING = 1, MG_UNAVAILABLE = 2, MG_STOPPED = 3 };
enum { MG_R_NONE = 0, MG_R_PERMISSION = 1, MG_R_LOCATION_OFF = 2, MG_R_TIMEOUT = 3, MG_R_PROVIDER = 4, MG_R_NO_ROUTE = 5, MG_R_START_REQUIRED = 6, MG_R_PERMISSIONS = 7 };
enum { MG_SHOW_NONE = 0, MG_SHOW_ACQUIRING = 1, MG_SHOW_UNAVAILABLE = 2, MG_SHOW_NOREPLY = 3, MG_SHOW_REQUESTED = 4 };

typedef struct { md_u32 base, seq, state, reason, t_rec, req, t_req, dismissed, dismissed_reason, stop, t_stop; } MgTrack;   /* base: 0 not polled, 1 polled with no record, 2 baseline taken; t_rec: time the sequence last changed (0 none); req: asked on the band at t_req */

MG_FN md_u32 mg_u32(const md_u8 *p) { return (md_u32)p[0] | ((md_u32)p[1] << 8) | ((md_u32)p[2] << 16) | ((md_u32)p[3] << 24); }

/* 1 and the fields filled when the n bytes read are a whole, known record */
MG_FN int mg_parse(const md_u8 *b, md_u32 n, md_u32 *seq, md_u32 *state, md_u32 *reason) {
    if (n < MG_BYTES || b[0] != 'G' || b[1] != 'P' || b[2] != 'S' || b[3] != '1') return 0;
    if (b[8] > MG_STOPPED || b[9] > MG_R_PERMISSIONS) return 0;
    *seq = mg_u32(b + 4); *state = b[8]; *reason = b[9];
    return 1;
}

/* a record was read at time now */
MG_FN void mg_record(MgTrack *t, md_u32 seq, md_u32 state, md_u32 reason, md_u32 now) {
    if (!t->base) { t->base = 2; t->seq = seq; return; }
    if (t->base == 2 && seq == t->seq) return;
    t->base = 2;
    if (t->state != state || t->reason != reason) t->dismissed = MG_SHOW_NONE;
    t->seq = seq; t->state = state; t->reason = reason; t->t_rec = now ? now : 1u;
}
/* a poll found no record (file missing, short or foreign): the first poll of that kind means a later first record is news, not a baseline */
MG_FN void mg_none(MgTrack *t) { if (!t->base) t->base = 1; }
/* The reply was queued; a later status record confirms that the phone responded. */
MG_FN void mg_request(MgTrack *t, md_u32 now) { t->req = 1; t->t_req = now; t->t_rec = 0; t->state = MG_IDLE; t->dismissed = MG_SHOW_NONE; }
/* "GPS OFF" was sent: the band shows no GPS state and no status label until the phone answers (state STOPPED) or MG_NOREPLY_MS pass. */
MG_FN void mg_stop(MgTrack *t, md_u32 now) { t->stop = 1; t->t_stop = now ? now : 1u; t->req = 0; t->t_rec = 0; t->state = MG_IDLE; t->dismissed = MG_SHOW_NONE; }
/* 0 nothing to report yet (or no stop pending), 1 the phone confirmed, 2 no answer in time. A record from before the request cannot confirm: mg_stop cleared t_rec. */
MG_FN md_u32 mg_stop_check(const MgTrack *t, md_u32 now) {
    if (!t->stop) return 0;
    if (t->t_rec && t->state == MG_STOPPED) return 1;
    return now - t->t_stop >= MG_NOREPLY_MS ? 2u : 0u;
}
MG_FN void mg_stop_done(MgTrack *t) { t->stop = 0; t->t_rec = 0; t->state = MG_IDLE; }
/* Suppress the displayed condition, including identical heartbeats, until its state changes or a new request is made. */
MG_FN void mg_dismiss(MgTrack *t, md_u32 show) { t->dismissed = show; t->dismissed_reason = t->reason; }

/* A newly received failure is useful even while an older position is still on screen.
   Old-session files are excluded by the baseline; retain a received failure until recovery. */
MG_FN md_u32 mg_show_raw(const MgTrack *t, int has_pos, md_u32 now) {
    md_u32 age;
    if (t->stop) return MG_SHOW_NONE;
    if (has_pos && !(t->t_rec && t->state == MG_UNAVAILABLE)) return MG_SHOW_NONE;
    if (t->t_rec) {
        age = now - t->t_rec;
        if (t->state == MG_ACQUIRING) return age <= MG_ACQUIRING_LIVE_MS ? MG_SHOW_ACQUIRING : MG_SHOW_NOREPLY;
        if (t->state == MG_UNAVAILABLE) return MG_SHOW_UNAVAILABLE;
        if (t->state == MG_IDLE || t->state == MG_STOPPED) return MG_SHOW_NONE;
    }
    if (t->req) {
        age = now - t->t_req;
        if (age >= MG_REQUEST_LIVE_MS) return MG_SHOW_NONE;
        if (t->t_rec && t->t_rec >= t->t_req) return MG_SHOW_NONE;      /* answered, and the answer has gone stale */
        return age < MG_NOREPLY_MS ? MG_SHOW_REQUESTED : MG_SHOW_NOREPLY;
    }
    return MG_SHOW_NONE;
}

MG_FN md_u32 mg_show(const MgTrack *t, int has_pos, md_u32 now) {
    md_u32 show = mg_show_raw(t, has_pos, now);
    return show == t->dismissed && (show != MG_SHOW_UNAVAILABLE || t->reason == t->dismissed_reason) ? MG_SHOW_NONE : show;
}

/* the phone's GPS feed is on as far as the band can tell: a real position is shown (`real_pos`: not an offline estimate), or a start was asked and is still
   being waited for ("Requested GPS..." / "Acquiring GPS..."). Then a hold on the re-centre button offers to disable it, otherwise to enable it
   (also after a failure or a missing reply: a new request is the retry). */
MG_FN int mg_feed_on(const MgTrack *t, int real_pos, md_u32 now) {
    md_u32 show;
    if (real_pos) return 1;
    show = mg_show_raw(t, 0, now);
    return show == MG_SHOW_ACQUIRING || show == MG_SHOW_REQUESTED;
}

MG_FN const char *mg_title(md_u32 show) { return show == MG_SHOW_REQUESTED ? "Requested GPS..." : show == MG_SHOW_ACQUIRING ? "Acquiring GPS..." : show == MG_SHOW_UNAVAILABLE ? "GPS unavailable" : show == MG_SHOW_NOREPLY ? "No reply from phone" : ""; }
MG_FN const char *mg_detail(md_u32 show, md_u32 reason) {
    if (show == MG_SHOW_NOREPLY) return "Check phone app";
    if (show == MG_SHOW_REQUESTED) return "Waiting for phone";
    if (show == MG_SHOW_ACQUIRING) return "Waiting for a fix";
    if (show != MG_SHOW_UNAVAILABLE) return "";
    return reason == MG_R_PERMISSION ? "Location permission\ndenied" : reason == MG_R_LOCATION_OFF ? "Location is off" : reason == MG_R_TIMEOUT ? "No fix (timed out)" :
           reason == MG_R_PROVIDER ? "No GPS on the phone" : reason == MG_R_NO_ROUTE ? "No route on the phone" : reason == MG_R_START_REQUIRED ? "Open phone app\nto start GPS" :
           reason == MG_R_PERMISSIONS ? "Phone needs more\npermissions" : "";
}
#endif
