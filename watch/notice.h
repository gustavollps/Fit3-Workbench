#ifndef FIT3_NOTICE_H
#define FIT3_NOTICE_H
/* Notification-reply transport, the part that runs without firmware (host-tested).

   Route (the same as a stock quick reply, sent by our app instead of the reply page):
     watch: find the companion's "Fit 3 Companion" notice on the band, call the
            firmware's reply sender with its seq_id and the command's quick-reply
            label ("KITCHEN" ...);
     phone: Samsung's plugin hands the text to the companion's RemoteInput, which
            runs the scene and re-posts the notification with the result
            ("KITCHEN accepted", "Failed/unknown (3); ...");
     watch: the re-posted notice arrives with a newer seq_id; its text becomes the
            8-byte response of protocol/README.md.

   Notice record layout, firmware R390XXU0AZA3 (first-hand report from a watch,
   github.com/yksen/fit3-toolkit/issues/3; seq_id also in toolkit kbd.c):
   +0x124 seq_id (u32), +0x1b8 title, +0x25a text, +0x47c app name, +0x524 package.
   +0x118 group key (u32): firmware disassembly, 0x2c0edbe0 compares it with the
   key argument of the notice fetch; the same field is logged by 0x2c0ecff4.
   Strings are read with explicit bounds; nothing assumes a terminator.

   The band keeps notices in groups (the notice store at 0x2c0edbe0/0x2c0edacc):
     list : 0x2c0eb840(rec, 1, 0, 0, ordinal, &groups) copies the head record of
            the group at list position `ordinal` and counts the groups;
     fetch: 0x2c0eb840(rec, 1, key, 1, index, &n), reached through 0x2c0ed1f8,
            copies record `index` of the group whose +0x118 equals `key`.
   The key is an id the band assigns, not a list position: it is read from the
   head record, never assumed to be small.

   Freestanding: no libc, no globals, no writable static data. */
#include "control.h"

#define NT_PACKAGE "dev.fit3.home"
#define NT_REC_SIZE 0x600u         /* toolkit kbd.c allocates the same for one record */
#define NT_OFF_GROUP 0x118u
#define NT_OFF_SEQ 0x124u
#define NT_OFF_TITLE 0x1b8u
#define NT_OFF_TEXT 0x25au
#define NT_OFF_PKG 0x524u
#define NT_TITLE_MAX (NT_OFF_TEXT - NT_OFF_TITLE)
#define NT_TEXT_MAX (0x47cu - NT_OFF_TEXT)
#define NT_PKG_MAX (NT_REC_SIZE - NT_OFF_PKG)
#define NT_GROUPS 64u              /* cap on groups read (list positions 0..63) */
#define NT_PER_GROUP 16u           /* cap on notices read from one group */
#define NT_POLL_MS 400u
#define NT_PENDING (-1)
#define NT_GPS_ON "GPS ON"        /* the Map app's reply text: the companion starts the live position feed (android Notifications.GPS_ON) */
#define NT_GPS_OFF "GPS OFF"      /* stop the companion position feed */
#define NT_NO_RESULTS "(no results)"  /* legacy companion notification marker */
#define NT_LINK_TITLE "Fit 3 Link"
#define NT_LINK_TITLE_OLD "Fit 3 Companion Link"  /* earlier companions (band apps installed before 2026-12-05 know only this one) */
#define NT_GPS_TITLE "GPS transmitting"

/* BLE reserved-seq command frame (Home controls, docs/band-data-paths.md "Current Home controls contract"): the reply sender is
   called with the reserved seq_id NT_BLE_SEQ (no notice owns it) and a fixed 10-byte ASCII text "F3C1:<ii>:<dd>", <ii> the command
   id as two uppercase hex digits, <dd> the device 1..24 as two decimal digits. The companion's foreground service reads it as a
   second GATT client (docs/ble-reserved-seq-probe.md). 0xFFFFFFFD stays unused. */
#define NT_BLE_SEQ 0xFFFFFFFEu
#define NT_BLE_TAG "F3C1"          /* magic and version */
#define NT_BLE_LEN 10u
/* The same seq_id also carries a text command for the other band apps (GPS ON/OFF, PHOTO ..., WA PHOTO ..., GO ... route requests):
   "F3C2:<ii>:<text>", <ii> as above, <text> 1..NT_BLE_TEXT_MAX printable ASCII bytes (0x20..0x7E) exactly as the notification route
   sent it. Total NT_BLE_TEXT_HEAD + length bytes. The companion runs the same handlers for it as it ran for a notification reply. */
#define NT_BLE_TEXT_TAG "F3C2"
#define NT_BLE_TEXT_HEAD 8u
#define NT_BLE_TEXT_MAX 64u

/* Why the last command did not go out, or how it ended (for the UI). */
enum { NT_IDLE=0, NT_SENT=1, NT_NO_PHONE=2, NT_NO_NOTICE=3, NT_BUSY=4, NT_BAD=5, NT_SENT_QUIET=6 };

/* What the last scan of the band's store saw (shown instead of "No notice", nt_diag),
   each count capped at 99: groups, records, records with the companion's package. */
typedef struct { hc_u8 groups, notices, ours, pad; } NtScan;

typedef struct {
    hc_u32 seq0;          /* seq_id of the notice we replied to */
    hc_u32 last_poll;
    hc_u8 active, device, req_lo, req_hi, why, ble_id, pad[2];   /* ble_id: the next NT_BLE frame's command id */
    NtScan scan;
} NtState;

/* Both fill rec (NT_REC_SIZE bytes, zeroed by the callee first).
   list : the head record of the group at list position `ordinal`; returns the number of groups.
   fetch: record `index` of the group with key `key`; returns the number of records in it. */
typedef unsigned (*nt_list_fn)(void *ctx, hc_u8 *rec, hc_u32 ordinal);
typedef unsigned (*nt_fetch_fn)(void *ctx, hc_u8 *rec, hc_u32 key, hc_u32 index);
typedef struct { nt_list_fn list; nt_fetch_fn fetch; void *ctx; } NtStore;

/* The companion's default quick-reply labels (android Backend.kt defaultLabels),
   in logical ID order 1..8. The companion accepts only an exact label match. */
static __attribute__((unused)) const char *nt_label(hc_u8 device) {
    switch (device) {
    case 1: return "KITCHEN"; case 2: return "LIVING"; case 3: return "CLIMB";
    case 4: return "PORCH";   case 5: return "POOL";   case 6: return "OFFICE";
    case 7: return "BED";     case 8: return "ALL OFF";
    case 9: return "HOME 09"; case 10: return "HOME 10"; case 11: return "HOME 11"; case 12: return "HOME 12";
    case 13: return "HOME 13"; case 14: return "HOME 14"; case 15: return "HOME 15"; case 16: return "HOME 16";
    case 17: return "HOME 17"; case 18: return "HOME 18"; case 19: return "HOME 19"; case 20: return "HOME 20";
    case 21: return "HOME 21"; case 22: return "HOME 22"; case 23: return "HOME 23"; case 24: return "HOME 24"; default: return 0;
    }
}
static __attribute__((unused)) unsigned nt_len(const char *s) { unsigned n=0; while (s[n]) ++n; return n; }
static __attribute__((unused)) hc_u32 nt_u32(const hc_u8 *p) { return (hc_u32)p[0] | ((hc_u32)p[1]<<8) | ((hc_u32)p[2]<<16) | ((hc_u32)p[3]<<24); }
static __attribute__((unused)) hc_u32 nt_seq(const hc_u8 *rec) { return nt_u32(rec+NT_OFF_SEQ); }
/* Length of a bounded field: up to the first zero byte or `max`. */
static __attribute__((unused)) unsigned nt_field(const hc_u8 *f, unsigned max) { unsigned n=0; while (n<max && f[n]) ++n; return n; }
/* Position of `needle` in f[0..n) plus one, or 0. */
static __attribute__((unused)) unsigned nt_find(const hc_u8 *f, unsigned n, const char *needle) {
    unsigned k=nt_len(needle), i, j;
    if (!k || k>n) return 0;
    for (i=0; i+k<=n; ++i) { for (j=0; j<k && f[i+j]==(hc_u8)needle[j]; ++j) {} if (j==k) return i+1; }
    return 0;
}
static __attribute__((unused)) int nt_is_ours(const hc_u8 *rec) {
    const hc_u8 *p=rec+NT_OFF_PKG; unsigned k=nt_len(NT_PACKAGE);
    return nt_field(p, NT_PKG_MAX)==k && nt_find(p, k, NT_PACKAGE)==1;
}
/* The companion's separate safe PING test notice: never a command target. */
static __attribute__((unused)) int nt_is_probe(const hc_u8 *rec) {
    const hc_u8 *t=rec+NT_OFF_TITLE, *x=rec+NT_OFF_TEXT;
    return nt_find(t, nt_field(t, NT_TITLE_MAX), "PING")!=0 || nt_find(x, nt_field(x, NT_TEXT_MAX), "PING")!=0;
}
static __attribute__((unused)) int nt_after(hc_u32 seq, hc_u32 ref) { return (int)(seq-ref)>0; }   /* wrap-safe */
static __attribute__((unused)) int nt_upper(hc_u8 c) { return c>='A' && c<='Z'; }

/* What a companion notice text says about the command for `device`:
   an HC_* status, or NT_PENDING when it is not a final result for it.
   Strings follow android CommandJob.kt / Notifications.kt. */
static __attribute__((unused)) int nt_result(const hc_u8 *rec, hc_u8 device, hc_u8 *why) {
    const hc_u8 *x=rec+NT_OFF_TEXT; unsigned n=nt_field(x, NT_TEXT_MAX), at, i, k;
    const char *label=nt_label(device);
    *why=NT_SENT;
    if (!label) return NT_PENDING;
    k=nt_len(label);
    for (i=0; i+k<=n; ++i)                          /* "<label> accepted", label not the tail of a longer word */
        if (nt_find(x+i, k, label)==1 && (i==0 || !nt_upper(x[i-1])) && nt_find(x+i+k, n-i-k, " accepted")==1) return HC_ACCEPTED;
    at=nt_find(x, n, "Failed/unknown (");
    if (!at && device==HC_ALL_OFF) at=nt_find(x, n, "ALL OFF failed (");
    if (at) {
        unsigned d=at-1; while (d<n && x[d]!='(') ++d;
        if (d+2<n && x[d+1]>='1' && x[d+1]<='4' && x[d+2]==')') return x[d+1]-'0';
        return HC_BACKEND;
    }
    if (nt_find(x, n, "Busy") || nt_find(x, n, "Unable to queue")) { *why=NT_BUSY; return HC_UNAVAILABLE; }
    if (nt_find(x, n, "Expired") || nt_find(x, n, "interrupted") || nt_find(x, n, "Previously dispatched")) return HC_TIMEOUT;
    return NT_PENDING;                              /* "Queued: ...", another label's result, the idle text */
}

/* Current title-only notices use the status file; retain old marker compatibility. */
static __attribute__((unused)) int nt_quiet(const hc_u8 *rec) {
    const hc_u8 *x=rec+NT_OFF_TEXT, *t=rec+NT_OFF_TITLE;
    unsigned n=nt_field(t, NT_TITLE_MAX);
    return nt_find(x, nt_field(x, NT_TEXT_MAX), NT_NO_RESULTS)!=0 ||
        (n==nt_len(NT_LINK_TITLE) && nt_find(t, n, NT_LINK_TITLE)==1) ||
        (n==nt_len(NT_LINK_TITLE_OLD) && nt_find(t, n, NT_LINK_TITLE_OLD)==1) ||
        (n==nt_len(NT_GPS_TITLE) && nt_find(t, n, NT_GPS_TITLE)==1);
}
static __attribute__((unused)) void nt_bump(hc_u8 *c) { if (*c<99) ++*c; }
typedef void (*nt_visit_fn)(void *v, const hc_u8 *rec);
/* Visits every record in the store: each listed group (at most NT_GROUPS), by the
   key in its head record, at most NT_PER_GROUP records per group. */
static __attribute__((unused)) void nt_scan(const NtStore *st, hc_u8 *rec, NtScan *sc, nt_visit_fn visit, void *v) {
    hc_u32 o, i, groups, count, key;
    sc->groups=sc->notices=sc->ours=0;
    groups=st->list(st->ctx, rec, 0);
    if (groups>NT_GROUPS) groups=NT_GROUPS;
    for (o=0; o<groups; ++o) {
        if (o) st->list(st->ctx, rec, o);
        key=nt_u32(rec+NT_OFF_GROUP);
        nt_bump(&sc->groups);
        count=st->fetch(st->ctx, rec, key, 0);
        if (count>NT_PER_GROUP) count=NT_PER_GROUP;
        for (i=0; i<count; ++i) {
            if (i) st->fetch(st->ctx, rec, key, i);
            nt_bump(&sc->notices);
            if (nt_is_ours(rec)) nt_bump(&sc->ours);
            visit(v, rec);
        }
    }
}

typedef struct { hc_u32 seq; int quiet, found; } NtLatest;
static __attribute__((unused)) void nt_latest_visit(void *v, const hc_u8 *rec) {
    NtLatest *l=(NtLatest *)v;
    if (nt_is_ours(rec) && !nt_is_probe(rec) && (!l->found || nt_after(nt_seq(rec), l->seq))) { l->seq=nt_seq(rec); l->quiet=nt_quiet(rec); l->found=1; }
}
/* The newest companion command notice (largest seq_id): 1, *seq and *quiet, or 0. */
static __attribute__((unused)) int nt_latest(const NtStore *st, hc_u8 *rec, hc_u32 *seq, int *quiet, NtScan *sc) {
    NtLatest l; l.seq=0; l.quiet=0; l.found=0;
    nt_scan(st, rec, sc, nt_latest_visit, &l);
    if (l.found) { *seq=l.seq; *quiet=l.quiet; }
    return l.found;
}

typedef struct { const NtState *t; hc_u32 best; int status; hc_u8 why; } NtPoll;
static __attribute__((unused)) void nt_poll_visit(void *v, const hc_u8 *rec) {
    NtPoll *p=(NtPoll *)v; int r; hc_u8 w;
    if (!nt_is_ours(rec) || nt_is_probe(rec) || !nt_after(nt_seq(rec), p->t->seq0)) return;
    if (p->status!=NT_PENDING && !nt_after(nt_seq(rec), p->best)) return;
    r=nt_result(rec, p->t->device, &w);
    if (r!=NT_PENDING) { p->status=r; p->best=nt_seq(rec); p->why=w; }
}
/* A final result for the pending command in a companion notice newer than seq0:
   HC_* status (newest such notice wins), or NT_PENDING. */
static __attribute__((unused)) int nt_poll(const NtStore *st, hc_u8 *rec, const NtState *t, hc_u8 *why) {
    NtPoll p; NtScan sc; p.t=t; p.best=0; p.status=NT_PENDING; p.why=NT_SENT;
    nt_scan(st, rec, &sc, nt_poll_visit, &p);
    if (p.status!=NT_PENDING) *why=p.why;
    return p.status;
}

/* "3/7/0": groups, records and companion records the last scan saw (each 0..99),
   shown in place of "No notice" (the button line fits no more).
   No local arrays: freestanding code must not need memcpy for initialisers. */
static __attribute__((unused)) unsigned nt_diag_part(char *out, unsigned n, hc_u8 v) {
    if (v>=10) out[n++]=(char)('0'+v/10);
    out[n++]=(char)('0'+v%10);
    return n;
}
static __attribute__((unused)) void nt_diag(const NtScan *sc, char out[12]) {
    unsigned n=nt_diag_part(out, 0, sc->groups);
    out[n++]='/'; n=nt_diag_part(out, n, sc->notices);
    out[n++]='/'; n=nt_diag_part(out, n, sc->ours);
    out[n]=0;
}

/* The 8-byte response for a TRIGGER result (state unknown, protocol/README.md). */
static __attribute__((unused)) void nt_response(const NtState *t, int status, hc_u8 out[8]) {
    out[0]=1; out[1]=HC_TRIGGER|0x80; out[2]=t->device; out[3]=HC_UNKNOWN;
    out[4]=t->req_lo; out[5]=t->req_hi; out[6]=(hc_u8)status; out[7]=0;
}
/* The companion's status reply for a command it sent no notice about: a 16-byte file written over the band's file
   service (RFCOMM) after the command ran (android BandResult.kt). Entry d-1 (device d, 1..8) is {seq, status}: the
   companion bumps seq (1..255, never 0) and sets status 1..5 each time a command for that device finishes, and may first
   do the same with HC_PHONE when it has the command (nt_slot_file). The watch
   remembers the seq it saw when it sent a command and takes the first different one as the answer; it never writes
   the file, so several commands can be in flight. */
#define NT_RESULT_PATH "/user/home_result.bin"
#define NT_RESULT_SIZE 48u
static __attribute__((unused)) hc_u8 nt_file_seq(const hc_u8 raw[NT_RESULT_SIZE], hc_u8 device) { return raw[2u*(device-1u)]; }
/* The status in `raw` for `device` if it is newer than `seq0`: 1..5, else 0. */
static __attribute__((unused)) int nt_file_status(const hc_u8 raw[NT_RESULT_SIZE], hc_u8 device, hc_u8 seq0) {
    hc_u8 st;
    if (device<1 || device>24) return 0;
    st=raw[2u*(device-1u)+1u];
    return (nt_file_seq(raw, device)!=seq0 && st>=HC_INVALID && st<=HC_ACCEPTED) ? st : 0;
}
/* Applies `raw` to a waiting slot; 1 when it changed. HC_PHONE keeps the slot waiting and moves seq0 on, so the outcome is
   the next different seq; an outcome that overwrote HC_PHONE before a poll saw it is taken directly. */
static __attribute__((unused)) int nt_slot_file(HcSlot *s, const hc_u8 raw[NT_RESULT_SIZE], hc_u8 device) {
    int st;
    if (!s->pending || device<1 || device>24) return 0;
    if (nt_file_seq(raw, device)!=s->seq0 && raw[2u*(device-1u)+1u]==HC_PHONE) { s->seq0=nt_file_seq(raw, device); s->phone=1; return 1; }
    st=nt_file_status(raw, device, s->seq0);
    if (!st) return 0;
    s->phone=1; hc_slot_end(s, (hc_u8)st); return 1;
}
/* Writes the NT_BLE_LEN bytes of the frame for command `id`, device `dev` to out (no terminator, nothing else is touched).
   Returns NT_BLE_LEN, or 0 and writes nothing when out is null or dev is not 1..24. */
static __attribute__((unused)) unsigned nt_ble_format(char *out, hc_u8 id, hc_u8 dev) {
    unsigned i, hi=(unsigned)(id>>4), lo=(unsigned)(id&15u);
    if (!out || dev<1 || dev>24) return 0;
    for (i=0; i<4; ++i) out[i]=NT_BLE_TAG[i];
    out[4]=':';
    out[5]=(char)(hi<10 ? '0'+hi : 'A'+hi-10);
    out[6]=(char)(lo<10 ? '0'+lo : 'A'+lo-10);
    out[7]=':';
    out[8]=(char)('0'+dev/10u);
    out[9]=(char)('0'+dev%10u);
    return NT_BLE_LEN;
}
/* Writes "F3C2:<ii>:<text>" to out (room for NT_BLE_TEXT_HEAD + NT_BLE_TEXT_MAX bytes, no terminator). Returns the frame length, or 0 and
   writes nothing when out or text is null, text is empty or longer than NT_BLE_TEXT_MAX, or has a byte outside 0x20..0x7E. */
static __attribute__((unused)) unsigned nt_ble_text_format(char *out, hc_u8 id, const char *text) {
    unsigned i, n=0, hi=(unsigned)(id>>4), lo=(unsigned)(id&15u);
    if (!out || !text) return 0;
    while (text[n]) { if ((unsigned char)text[n]<0x20u || (unsigned char)text[n]>0x7Eu || ++n>NT_BLE_TEXT_MAX) return 0; }
    if (n==0) return 0;
    for (i=0; i<4; ++i) out[i]=NT_BLE_TEXT_TAG[i];
    out[4]=':';
    out[5]=(char)(hi<10 ? '0'+hi : 'A'+hi-10);
    out[6]=(char)(lo<10 ? '0'+lo : 'A'+lo-10);
    out[7]=':';
    for (i=0; i<n; ++i) out[NT_BLE_TEXT_HEAD+i]=text[i];
    return NT_BLE_TEXT_HEAD+n;
}
/* Validates a request frame for this route: TRIGGER on IDs 1..8 only. */
static __attribute__((unused)) int nt_accepts(const hc_u8 f[6]) {
    return f[0]==1 && f[1]==HC_TRIGGER && f[2]>=1 && f[2]<=HC_ALL_OFF && f[3]==0 && (f[4] || f[5]);
}
#endif
