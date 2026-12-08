#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../noticedump.h"
/* A fake store like notice_test.c's, with the extra fields the dump reads. */
typedef struct { unsigned group, seq, type, unread; const char *pkg, *title, *text, *key, *tag, *app; } Fake;
typedef struct { Fake n[80]; unsigned count; } Store;
static void put_str(hc_u8 *rec, unsigned off, const char *s) { memcpy(rec+off, s, strlen(s)); }
static void put_u32(hc_u8 *rec, unsigned off, unsigned v) { rec[off]=(hc_u8)v; rec[off+1]=(hc_u8)(v>>8); rec[off+2]=(hc_u8)(v>>16); rec[off+3]=(hc_u8)(v>>24); }
static void put_rec(hc_u8 *rec, const Fake *f) {
    rec[0]=(hc_u8)f->type; rec[1]=(hc_u8)f->unread;
    put_u32(rec, NT_OFF_GROUP, f->group); put_u32(rec, NT_OFF_SEQ, f->seq);
    put_str(rec, NT_OFF_PKG, f->pkg); put_str(rec, NT_OFF_TITLE, f->title); put_str(rec, NT_OFF_TEXT, f->text);
    put_str(rec, ND_OFF_KEY, f->key); put_str(rec, ND_OFF_TAG, f->tag); put_str(rec, ND_OFF_APP, f->app);
}
static int first_of_group(const Store *st, unsigned i) { unsigned j; for (j=0; j<i; ++j) if (st->n[j].group==st->n[i].group) return 0; return 1; }
static unsigned list(void *ctx, hc_u8 *rec, hc_u32 ordinal) {
    Store *st=(Store *)ctx; unsigned i, groups=0;
    memset(rec, 0, NT_REC_SIZE);
    for (i=0; i<st->count; ++i) if (first_of_group(st, i)) { if (groups==ordinal) put_rec(rec, &st->n[i]); groups++; }
    return groups;
}
static unsigned fetch(void *ctx, hc_u8 *rec, hc_u32 key, hc_u32 index) {
    Store *st=(Store *)ctx; unsigned i, seen=0, total=0; const Fake *hit=0;
    memset(rec, 0, NT_REC_SIZE);
    for (i=0; i<st->count; ++i) if (st->n[i].group==key) { if (seen++==index) hit=&st->n[i]; total++; }
    if (hit) put_rec(rec, hit);
    return total;
}
static void add(Store *st, unsigned group, unsigned seq, unsigned type, unsigned unread, const char *pkg, const char *title, const char *text) {
    Fake f; f.group=group; f.seq=seq; f.type=type; f.unread=unread; f.pkg=pkg; f.title=title; f.text=text;
    f.key="m|35|abc123|0x11tag"; f.tag="tag6str"; f.app="Fit3"; st->n[st->count++]=f;
}
static char buf[ND_BUF];
static char lines[ND_LINES][ND_LINE_MAX];
static unsigned run(Store *st, NdDump *d, NtScan *sc) {
    NtStore ns; static hc_u8 rec[NT_REC_SIZE];
    ns.list=list; ns.fetch=fetch; ns.ctx=st;
    memset(buf, 0, sizeof buf); nd_init(d, buf, ND_BUF); d->lines=lines;
    nt_scan(&ns, rec, sc, nd_visit, d);
    return nd_finish(d, sc);
}
int main(void) {
    Store st; NdDump d; NtScan sc; hc_u8 rec[NT_REC_SIZE]; unsigned n; char *p; char out[ND_LINE_MAX];
    /* Face-pin predicate: type 0x23, package prefix, "GPS " in title or text. */
    memset(rec, 0, sizeof rec); rec[0]=0x23; put_str(rec, NT_OFF_PKG, "dev.fit3.home"); put_str(rec, NT_OFF_TEXT, "GPS transmitting");
    assert(nd_pin(rec));
    put_str(rec, NT_OFF_TITLE, "GPS x"); assert(nd_pin(rec));
    rec[0]=0x22; assert(!nd_pin(rec)); rec[0]=0x23;
    memset(rec+NT_OFF_PKG, 0, 16); put_str(rec, NT_OFF_PKG, "dev.fit3.ho"); assert(!nd_pin(rec));
    memset(rec+NT_OFF_PKG, 0, 16); put_str(rec, NT_OFF_PKG, "dev.fit3.homey"); assert(nd_pin(rec));      /* prefix, as planned */
    memset(rec+NT_OFF_TITLE, 0, 20); memset(rec+NT_OFF_TEXT, 0, 20); put_str(rec, NT_OFF_TEXT, "GPSx"); assert(!nd_pin(rec));
    memset(rec+NT_OFF_TEXT, 0, 20); put_str(rec, NT_OFF_TEXT, "my GPS "); assert(!nd_pin(rec));         /* prefix only */
    /* Empty store. */
    memset(&st, 0, sizeof st); n=run(&st, &d, &sc);
    assert(!strncmp(buf, "NDUMP1 g=0 n=0 ours=0 pin=0 dropped=0 ", 36) && buf[ND_HEAD-1]=='\n' && !strcmp(buf+ND_HEAD, "END\n") && n==ND_HEAD+4 && d.nlines==0);
    /* A store: two groups, a pin record, non-ASCII and control bytes, long fields. */
    add(&st, 70009, 11, 0x23, 1, "dev.fit3.home", "GPS transmitting", "Tap to stop");
    add(&st, 70009, 12, 0x23, 0, "dev.fit3.home", "Fit3 Home Control", "Control lights");
    add(&st, 5, 3, 0x20, 1, "com.whatsapp", "Ana\xc3\xa9\x01Z", "0123456789012345678901234567890123456789ABCDEFGH");
    n=run(&st, &d, &sc);
    assert(n==strlen(buf+ND_HEAD)+ND_HEAD);       /* the report text is dense after the head */
    assert(!strncmp(buf, "NDUMP1 g=2 n=3 ours=2 pin=1 dropped=0 ", 38));
    assert(strstr(buf, "G0 R0 t23 u01 PIN seq=11 grp=11179\n"));
    assert(strstr(buf, "G0 R1 t23 u00 seq=12 grp=11179\n"));
    assert(strstr(buf, "G1 R0 t20 u01 seq=3 grp=5\n"));
    assert(strstr(buf, " k=m|35|abc123|0x11tag\n"));
    assert(strstr(buf, " T=GPS transmitting X=Tap to stop\n"));
    assert(strstr(buf, " P=dev.fit3.home A=Fit3 6=tag6str\n"));
    assert(strstr(buf, " T=Ana???Z X=0123456789012345678901234567890123456789\n"));   /* UTF-8 bytes and the control byte are '?', text cut at 40 */
    assert(!strstr(buf, "ABCDEFGH"));
    for (p=buf; *p; ++p) assert(*p=='\n' || (*p>=0x20 && *p<0x7f));
    assert(strlen(buf+ND_HEAD)+ND_HEAD==n && !memcmp(buf+n-4, "END\n", 4));
    assert(d.nlines==3);
    nd_short(out, 0, 0, rec); assert(strlen(out)<ND_LINE_MAX);
    assert(!strcmp(lines[0], "0.0 231* GPS transmitting"));
    assert(!strcmp(lines[1], "0.1 230 Fit3 Home Control"));
    assert(!strncmp(lines[2], "1.0 201 Ana???Z", 15));
    /* Fields filling their whole bound without a terminator are read within it. */
    memset(&st, 0, sizeof st); add(&st, 1, 1, 0x23, 1, "dev.fit3.home", "t", "x");
    { NtStore ns; static hc_u8 big[NT_REC_SIZE]; ns.list=list; ns.fetch=fetch; ns.ctx=&st; (void)ns; memset(big, 'A', sizeof big); big[0]=0x10; big[1]=1;
      nd_init(&d, buf, ND_BUF); nd_visit(&d, big); n=nd_finish(&d, &sc);
      assert(n<ND_HEAD+400u && strstr(buf, " k=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\n")); }
    /* Overflow: records beyond the buffer are counted as dropped, never overrun, END stays. */
    memset(&st, 0, sizeof st);
    for (n=0; n<70; ++n) add(&st, 100+n/5, 1000+n, 0x23, 1, "dev.fit3.home", "GPS fill title that is long", "GPS text text text text text text text text text");
    for (n=0; n<st.count; ++n) { st.n[n].key="m|35|0123456789012345678901234567890123456789012345678901234567890123456789"; st.n[n].tag="tag6tag6tag6tag6tag6tag6tag6tag6tag6"; st.n[n].app="AppNameAppNameAppNameAppName"; st.n[n].pkg="dev.fit3.home.package.long.name"; }
    memset(buf, 0x7e, sizeof buf); n=run(&st, &d, &sc);
    assert(n<=ND_BUF && d.dropped>0 && d.recs==70 && d.nlines==ND_LINES && !memcmp(buf+n-4, "END\n", 4));
    { char head[80]; sprintf(head, "NDUMP1 g=14 n=70 ours=0 pin=70 dropped=%u ", d.dropped); assert(!strncmp(buf, head, strlen(head))); }
    printf("noticedump_test ok\n");
    return 0;
}
