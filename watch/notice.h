#ifndef FIT3_NOTICE_H
#define FIT3_NOTICE_H
/* Notification-reply transport, the part that runs without firmware (host-tested).

   Route (the same as a stock quick reply, sent by our app instead of the reply page):
     watch: find the companion's current command notice on the band, call the
            firmware's reply sender with its seq_id and the command's quick-reply
            label ("KITCHEN" ...);
     phone: Samsung's plugin hands the text to the companion's RemoteInput,
            which runs the scene and writes its outcome to /user/home_result.bin;
     watch: the app polls that status file for a changed sequence.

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
#define NT_GPS_ON "GPS ON"        /* the Map app's reply text: the companion starts the live position feed (android Notifications.GPS_ON) */
#define NT_GPS_OFF "GPS OFF"      /* stop the companion position feed */
#define NT_LINK_TITLE "Fit 3 Link"
#define NT_GPS_TITLE "GPS transmitting"

/* Why the last command did not go out, or how it ended (for the UI). */
enum { NT_IDLE=0, NT_SENT=1, NT_NO_PHONE=2, NT_NO_NOTICE=3, NT_BUSY=4, NT_BAD=5 };

/* What the last scan of the band's store saw (shown instead of "No notice", nt_diag),
   each count capped at 99: groups, records, records with the companion's package. */
typedef struct { hc_u8 groups, notices, ours, pad; } NtScan;

typedef struct {
    hc_u8 why;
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
/* Only the current command-link and GPS titles accept reply commands. */
static __attribute__((unused)) int nt_is_command(const hc_u8 *rec) {
    const hc_u8 *t=rec+NT_OFF_TITLE;
    unsigned n=nt_field(t, NT_TITLE_MAX);
    return (n==nt_len(NT_LINK_TITLE) && nt_find(t, n, NT_LINK_TITLE)==1) ||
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

typedef struct { hc_u32 seq; int found; } NtLatest;
static __attribute__((unused)) void nt_latest_visit(void *v, const hc_u8 *rec) {
    NtLatest *l=(NtLatest *)v;
    if (nt_is_ours(rec) && nt_is_command(rec) && !nt_is_probe(rec) && (!l->found || nt_after(nt_seq(rec), l->seq))) { l->seq=nt_seq(rec); l->found=1; }
}
/* The newest current companion command notice (largest seq_id): 1 and *seq, or 0. */
static __attribute__((unused)) int nt_latest(const NtStore *st, hc_u8 *rec, hc_u32 *seq, NtScan *sc) {
    NtLatest l; l.seq=0; l.found=0;
    nt_scan(st, rec, sc, nt_latest_visit, &l);
    if (l.found) *seq=l.seq;
    return l.found;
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

/* The companion's status file has one {seq, status} entry for every command ID
   (1..24). The phone advances the sequence after each result; the band never writes it. */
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
#endif
