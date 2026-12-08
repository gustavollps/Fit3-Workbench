#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../notice.h"
/* A fake band notice store: groups of records laid out like the firmware's. Groups
   are listed in order of first appearance; a group is found by its key, which the
   band assigns (any u32, here mostly far above 63), never by its list position. */
typedef struct { unsigned group, seq; const char *pkg, *title, *text; } Fake;
typedef struct { Fake n[12]; unsigned count, calls, lists; } Store;
static void put_str(hc_u8 *rec, unsigned off, unsigned max, const char *s) { size_t k=strlen(s); assert(k<=max); memcpy(rec+off, s, k); }
static void put_u32(hc_u8 *rec, unsigned off, unsigned v) { rec[off]=(hc_u8)v; rec[off+1]=(hc_u8)(v>>8); rec[off+2]=(hc_u8)(v>>16); rec[off+3]=(hc_u8)(v>>24); }
static void put_rec(hc_u8 *rec, const Fake *f) {
    put_u32(rec, NT_OFF_GROUP, f->group); put_u32(rec, NT_OFF_SEQ, f->seq);
    put_str(rec, NT_OFF_PKG, NT_PKG_MAX, f->pkg); put_str(rec, NT_OFF_TITLE, NT_TITLE_MAX, f->title); put_str(rec, NT_OFF_TEXT, NT_TEXT_MAX, f->text);
}
static int first_of_group(const Store *st, unsigned i) { unsigned j; for (j=0; j<i; ++j) if (st->n[j].group==st->n[i].group) return 0; return 1; }
static unsigned list(void *ctx, hc_u8 *rec, hc_u32 ordinal) {
    Store *st=(Store *)ctx; unsigned i, groups=0;
    memset(rec, 0, NT_REC_SIZE); st->lists++;
    for (i=0; i<st->count; ++i) if (first_of_group(st, i)) { if (groups==ordinal) put_rec(rec, &st->n[i]); groups++; }
    return groups;
}
static unsigned fetch(void *ctx, hc_u8 *rec, hc_u32 key, hc_u32 index) {
    Store *st=(Store *)ctx; unsigned i, seen=0, total=0; const Fake *hit=0;
    memset(rec, 0, NT_REC_SIZE); st->calls++;
    assert(index<NT_PER_GROUP);
    for (i=0; i<st->count; ++i) if (st->n[i].group==key) { if (seen++==index) hit=&st->n[i]; total++; }
    if (hit) put_rec(rec, hit);
    return total;
}
static void add(Store *st, unsigned group, unsigned seq, const char *pkg, const char *title, const char *text) {
    Fake f; f.group=group; f.seq=seq; f.pkg=pkg; f.title=title; f.text=text; st->n[st->count++]=f;
}
int main(void) {
    Store st; NtStore ns; NtScan sc; char diag[12]; hc_u8 rec[NT_REC_SIZE]; hc_u32 seq=0;
    ns.list=list; ns.fetch=fetch; ns.ctx=&st;
    assert(!strcmp(nt_label(1), "KITCHEN") && !strcmp(nt_label(3), "CLIMB") && !strcmp(nt_label(7), "BED") && !strcmp(nt_label(8), "ALL OFF") && !strcmp(nt_label(9), "HOME 09") && !strcmp(nt_label(24), "HOME 24") && !nt_label(0) && !nt_label(25));
    assert(!strcmp(NT_GPS_ON, "GPS ON"));
    /* Only exact package and current titles are command targets. */
    memset(&st, 0, sizeof st);
    assert(!nt_latest(&ns, rec, &seq, &sc));
    add(&st, 3, 50, "com.example.other", NT_LINK_TITLE, "");
    add(&st, 70009, 40, "dev.fit3.home", NT_LINK_TITLE, "");
    add(&st, 70009, 70, "dev.fit3.home", "Fit3 safe PING test", "On the Fit3, reply PING.");
    add(&st, 70009, 45, "dev.fit3.homey", NT_LINK_TITLE, "");
    add(&st, 1063, 44, "dev.fit3.home", NT_GPS_TITLE, "");
    assert(nt_latest(&ns, rec, &seq, &sc) && seq==44);
    st.n[4].seq=30; assert(nt_latest(&ns, rec, &seq, &sc) && seq==40);
    add(&st, 1063, 100, "dev.fit3.home", "Fit 3 Link failed", "");
    assert(nt_latest(&ns, rec, &seq, &sc) && seq==40);
    st.n[5].title=NT_LINK_TITLE; st.n[5].text="PING";
    assert(nt_latest(&ns, rec, &seq, &sc) && seq==40);
    st.n[5].text="";
    assert(nt_latest(&ns, rec, &seq, &sc) && seq==100);
    /* Bounded title fields reject unterminated or extended names. */
    memset(rec, 0, sizeof rec); memset(rec+NT_OFF_TITLE, 'A', NT_TITLE_MAX);
    assert(!nt_is_command(rec));
    /* Status file the companion writes after each command: {seq, status} per device. */
    {   hc_u8 raw[NT_RESULT_SIZE]={0}; HcSlot a1={0}, a2={0}; int n;
        assert(nt_file_status(raw, 1, 0)==0 && nt_file_status(raw, 8, 0)==0);          /* empty file */
        assert(nt_file_status(raw, 0, 0)==0 && nt_file_status(raw, 25, 0)==0);
        raw[46]=1; raw[47]=HC_ACCEPTED; assert(nt_file_status(raw, 24, 0)==HC_ACCEPTED);
        assert(hc_slot_begin(&a1, nt_file_seq(raw, 1), 1000) && hc_slot_begin(&a2, nt_file_seq(raw, 2), 1200));
        assert(!hc_slot_begin(&a1, 0, 1300));                                           /* same button still waiting */
        raw[2*1]=7; raw[2*1+1]=HC_ACCEPTED;                                             /* device 2 answers first */
        assert(nt_file_status(raw, 1, a1.seq0)==0 && nt_file_status(raw, 2, a2.seq0)==HC_ACCEPTED);
        hc_slot_end(&a2, HC_ACCEPTED); assert(!a2.pending && a2.status==HC_ACCEPTED && a1.pending);
        raw[0]=3; raw[1]=HC_BACKEND; assert((n=nt_file_status(raw, 1, a1.seq0))==HC_BACKEND);
        raw[0]=3; raw[1]=HC_OK; assert(nt_file_status(raw, 1, 0)==0);                  /* HC_OK is not a trigger status */
        raw[1]=HC_ACCEPTED+1; assert(nt_file_status(raw, 1, 0)==0);
        raw[0]=0; raw[1]=HC_ACCEPTED; assert(nt_file_status(raw, 1, 0)==0);            /* same seq as at press: old answer */
        assert(!hc_slot_tick(&a1, 1, 1000+HC_TIMEOUT_MS-1) && hc_slot_tick(&a1, 1, 1000+HC_TIMEOUT_MS) && a1.status==HC_TIMEOUT && !a1.pending);
        assert(hc_slot_begin(&a1, 0, 5000) && !hc_slot_tick(&a1, HC_ALL_OFF, 5000+HC_TIMEOUT_MS) && hc_slot_tick(&a1, HC_ALL_OFF, 5000+HC_ALL_OFF_TIMEOUT_MS));
    }
    assert(nt_after(5u, 0xfffffff0u) && !nt_after(0xfffffff0u, 5u));
    /* Each group is listed once and read by its key, not list position. */
    st.calls=0; st.lists=0; nt_latest(&ns, rec, &seq, &sc);
    assert(st.lists==3 && st.calls==st.count && sc.groups==3 && sc.notices==st.count);
    assert(sc.ours==st.count-2);
    nt_diag(&sc, diag); assert(!strcmp(diag, "3/6/4"));
    { Store o; NtStore on; memset(&o, 0, sizeof o); on.list=list; on.fetch=fetch; on.ctx=&o;
      assert(!nt_latest(&on, rec, &seq, &sc)); nt_diag(&sc, diag); assert(!strcmp(diag, "0/0/0"));
      add(&o, 4000000000u, 5, "com.example.other", NT_LINK_TITLE, "");
      add(&o, 77, 6, "dev.fit3.home", "Fit3 safe PING test", "PING");
      assert(!nt_latest(&on, rec, &seq, &sc)); nt_diag(&sc, diag); assert(!strcmp(diag, "2/2/1"));
      sc.groups=99; sc.notices=10; sc.ours=0; nt_diag(&sc, diag); assert(!strcmp(diag, "99/10/0"));
    }
    puts("notice transport tests passed"); return 0;
}
