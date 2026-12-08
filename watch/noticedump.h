#ifndef FIT3_NOTICEDUMP_H
#define FIT3_NOTICEDUMP_H
/* Notice dump: a compact text report of the band's live notice store (host-tested, tests/noticedump_test.c).
   Pure formatting over notice.h's nt_scan; the band app (notice_dump.c) writes the text to /user/noticedump.txt.

   One record is four lines in the file:
     G<group> R<index> t<rec[0] hex> u<rec[1] hex> [PIN] seq=<+0x124> grp=<+0x118 hex>
      k=<rec+3: key string, 48>
      T=<title +0x1b8, 24> X=<text +0x25a, 40>
      P=<package +0x524, 24> A=<app name +0x47c, 16> 6=<tag string +0x128, 24>
   PIN marks the planned face-pin predicate: rec[0]==0x23 and package starts with "dev.fit3.hom" and
   (title or text starts with "GPS ").
   Every text field is printable ASCII: other bytes (control, non-ASCII UTF-8 included) become '?'.
   The file starts with a one-line summary padded to a fixed width, then the records, then "END".
   Freestanding: no libc, no globals, no writable static data. */
#include "notice.h"

#define ND_OFF_KEY 3u
#define ND_OFF_TAG 0x128u          /* the tag6 string, up to the title at +0x1b8 */
#define ND_OFF_APP 0x47cu          /* the app name, up to the package at +0x524 */
#define ND_KEY_LEN 48u
#define ND_TITLE_LEN 24u
#define ND_TEXT_LEN 40u
#define ND_PKG_LEN 24u
#define ND_APP_LEN 16u
#define ND_TAG_LEN 24u
#define ND_PIN_TYPE 0x23u
#define ND_PIN_PKG "dev.fit3.hom"
#define ND_PIN_PREFIX "GPS "
#define ND_HEAD 96u                /* bytes reserved for the summary line, newline included */
#define ND_BUF 12288u              /* report buffer: about 45 records */
#define ND_LINES 48u               /* records kept for the screen */
#define ND_LINE_MAX 28u            /* TXT_MAX of ui.h */

typedef struct {
    char *buf; unsigned cap, len;
    hc_u32 key; unsigned g, r, recs, pins, dropped, started;
    char (*lines)[ND_LINE_MAX]; unsigned nlines;      /* one short line per record, for the screen (may be 0) */
} NdDump;

static __attribute__((unused)) char *nd_put(char *o, const char *end, const char *s) { while (*s && o<end) *o++=*s++; return o; }
static __attribute__((unused)) char *nd_num(char *o, const char *end, hc_u32 v, unsigned base, unsigned pad) {
    char t[11]; unsigned n=0;
    do { unsigned d=v%base; t[n++]=(char)(d<10 ? '0'+d : 'a'+d-10); v/=base; } while (v && n<10);
    while (n<pad && n<10) t[n++]='0';
    while (n && o<end) *o++=t[--n];
    return o;
}
/* Copies up to `max` printable ASCII bytes of f[0..bound) (stops at a zero byte), other bytes as '?'. */
static __attribute__((unused)) char *nd_copy(char *o, const char *end, const hc_u8 *f, unsigned bound, unsigned max) {
    unsigned n=nt_field(f, bound), i;
    if (n>max) n=max;
    for (i=0; i<n && o<end; ++i) *o++=(char)((f[i]>=0x20 && f[i]<0x7f) ? f[i] : '?');
    return o;
}
static __attribute__((unused)) int nd_prefix(const hc_u8 *f, unsigned bound, const char *p) {
    unsigned k=nt_len(p);
    return nt_field(f, bound)>=k && nt_find(f, k, p)==1;
}
/* The planned face-pin predicate. */
static __attribute__((unused)) int nd_pin(const hc_u8 *rec) {
    return rec[0]==ND_PIN_TYPE && nd_prefix(rec+NT_OFF_PKG, NT_PKG_MAX, ND_PIN_PKG) &&
           (nd_prefix(rec+NT_OFF_TITLE, NT_TITLE_MAX, ND_PIN_PREFIX) || nd_prefix(rec+NT_OFF_TEXT, NT_TEXT_MAX, ND_PIN_PREFIX));
}
static __attribute__((unused)) void nd_init(NdDump *d, char *buf, unsigned cap) {
    d->buf=buf; d->cap=cap; d->len=ND_HEAD; d->key=0; d->g=0; d->r=0; d->recs=0; d->pins=0; d->dropped=0; d->started=0;
    d->lines=0; d->nlines=0;
}
/* "g.r 23u1* title": the screen's line for one record (at most ND_LINE_MAX-1 characters). */
static __attribute__((unused)) void nd_short(char out[ND_LINE_MAX], unsigned g, unsigned r, const hc_u8 *rec) {
    char *o=out; const char *end=out+ND_LINE_MAX-1;
    o=nd_num(o, end, g, 10, 1); o=nd_put(o, end, "."); o=nd_num(o, end, r, 10, 1); o=nd_put(o, end, " ");
    o=nd_num(o, end, rec[0], 16, 2); o=nd_num(o, end, rec[1], 16, 1); o=nd_put(o, end, nd_pin(rec) ? "* " : " ");
    o=nd_copy(o, end, rec+NT_OFF_TITLE, NT_TITLE_MAX, (unsigned)(end-o));
    *o=0;
}
/* nt_scan visitor: appends one record (or counts it as dropped when the buffer is full). */
static __attribute__((unused)) void nd_visit(void *v, const hc_u8 *rec) {
    NdDump *d=(NdDump *)v; char *o, *e; hc_u32 key=nt_u32(rec+NT_OFF_GROUP); unsigned start;
    if (!d->started || key!=d->key) { if (d->started) { d->g++; } d->r=0; d->key=key; d->started=1; } else d->r++;
    d->recs++;
    if (nd_pin(rec)) d->pins++;
    if (d->lines && d->nlines<ND_LINES) nd_short(d->lines[d->nlines++], d->g, d->r, rec);
    if (d->len+400u>d->cap-8u) { d->dropped++; return; }   /* a record needs at most ~330 bytes; "END" fits after the last */
    start=d->len; o=d->buf+start; e=d->buf+d->cap-8u;
    o=nd_put(o, e, "G"); o=nd_num(o, e, d->g, 10, 1); o=nd_put(o, e, " R"); o=nd_num(o, e, d->r, 10, 1);
    o=nd_put(o, e, " t"); o=nd_num(o, e, rec[0], 16, 2); o=nd_put(o, e, " u"); o=nd_num(o, e, rec[1], 16, 2);
    if (nd_pin(rec)) o=nd_put(o, e, " PIN");
    o=nd_put(o, e, " seq="); o=nd_num(o, e, nt_seq(rec), 10, 1);
    o=nd_put(o, e, " grp="); o=nd_num(o, e, key, 16, 1); o=nd_put(o, e, "\n");
    o=nd_put(o, e, " k="); o=nd_copy(o, e, rec+ND_OFF_KEY, NT_OFF_GROUP-ND_OFF_KEY, ND_KEY_LEN); o=nd_put(o, e, "\n");
    o=nd_put(o, e, " T="); o=nd_copy(o, e, rec+NT_OFF_TITLE, NT_TITLE_MAX, ND_TITLE_LEN);
    o=nd_put(o, e, " X="); o=nd_copy(o, e, rec+NT_OFF_TEXT, NT_TEXT_MAX, ND_TEXT_LEN); o=nd_put(o, e, "\n");
    o=nd_put(o, e, " P="); o=nd_copy(o, e, rec+NT_OFF_PKG, NT_PKG_MAX, ND_PKG_LEN);
    o=nd_put(o, e, " A="); o=nd_copy(o, e, rec+ND_OFF_APP, NT_OFF_PKG-ND_OFF_APP, ND_APP_LEN);
    o=nd_put(o, e, " 6="); o=nd_copy(o, e, rec+ND_OFF_TAG, NT_OFF_TITLE-ND_OFF_TAG, ND_TAG_LEN); o=nd_put(o, e, "\n");
    d->len=(unsigned)(o-d->buf);
}
/* Writes the summary line into the reserved head (space padded) and appends "END\n"; returns the file length.
   nt_scan caps its own counts at 99, so groups and records are counted here too (`recs`, `g+1`). */
static __attribute__((unused)) unsigned nd_finish(NdDump *d, const NtScan *sc) {
    char *o=d->buf, *e=d->buf+ND_HEAD-1; unsigned groups=d->started ? d->g+1 : 0;
    o=nd_put(o, e, "NDUMP1 g="); o=nd_num(o, e, groups, 10, 1); o=nd_put(o, e, " n="); o=nd_num(o, e, d->recs, 10, 1);
    o=nd_put(o, e, " ours="); o=nd_num(o, e, sc->ours, 10, 1); o=nd_put(o, e, " pin="); o=nd_num(o, e, d->pins, 10, 1);
    o=nd_put(o, e, " dropped="); o=nd_num(o, e, d->dropped, 10, 1);
    while (o<e) *o++=' ';
    *o++='\n';
    d->buf[d->len++]='E'; d->buf[d->len++]='N'; d->buf[d->len++]='D'; d->buf[d->len++]='\n';
    return d->len;
}
#endif
