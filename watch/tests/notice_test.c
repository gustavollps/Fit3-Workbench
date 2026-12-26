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
static int result(const char *text, hc_u8 device, hc_u8 *why) {
    static hc_u8 rec[NT_REC_SIZE]; memset(rec, 0, sizeof rec); put_str(rec, NT_OFF_TEXT, NT_TEXT_MAX, text);
    return nt_result(rec, device, why);
}
int main(void) {
    Store st; NtStore ns; NtScan sc; char diag[12]; hc_u8 rec[NT_REC_SIZE], why, out[8]; hc_u32 seq=0; int quiet=0; NtState t; HcState m; hc_u8 frame[6]; int i;
    ns.list=list; ns.fetch=fetch; ns.ctx=&st;
    /* Labels: the companion's defaults, logical ID order. */
    assert(!strcmp(nt_label(1), "KITCHEN") && !strcmp(nt_label(3), "CLIMB") && !strcmp(nt_label(7), "BED") && !strcmp(nt_label(8), "ALL OFF") && !strcmp(nt_label(9), "HOME 09") && !strcmp(nt_label(24), "HOME 24") && !nt_label(0) && !nt_label(25));
    assert(!strcmp(NT_GPS_ON, "GPS ON"));          /* the Map app's reply text; android Notifications.GPS_ON must equal it */
    /* Result texts (android CommandJob.kt). */
    assert(result("KITCHEN accepted", 1, &why)==HC_ACCEPTED && why==NT_SENT);
    assert(result("Home controls: KITCHEN accepted", 1, &why)==HC_ACCEPTED);
    assert(result("KITCHEN accepted", 2, &why)==NT_PENDING);            /* another control's result */
    assert(result("BED accepted", 7, &why)==HC_ACCEPTED && result("XBED accepted", 7, &why)==NT_PENDING);
    assert(result("ALL OFF accepted", 8, &why)==HC_ACCEPTED);
    assert(result("KITCHEN acceptedness", 1, &why)==HC_ACCEPTED);       /* prefix match is enough: text is the companion's */
    assert(result("Failed/unknown (3); do not retry blindly", 4, &why)==HC_BACKEND);
    assert(result("Failed/unknown (4); do not retry blindly", 4, &why)==HC_TIMEOUT);
    assert(result("Failed/unknown (2); do not retry blindly", 4, &why)==HC_UNAVAILABLE);
    assert(result("Failed/unknown (9); do not retry blindly", 4, &why)==HC_BACKEND);
    assert(result("ALL OFF failed (3); lights unchanged or partly changed. Safe to run ALL OFF again", 8, &why)==HC_BACKEND);
    assert(result("ALL OFF failed (3); lights unchanged", 1, &why)==NT_PENDING);
    assert(result("Busy; verify device before reissuing before another command", 2, &why)==HC_UNAVAILABLE && why==NT_BUSY);
    assert(result("Unable to queue; try again", 2, &why)==HC_UNAVAILABLE && why==NT_BUSY);
    assert(result("Expired command discarded; verify device before reissuing", 2, &why)==HC_TIMEOUT);
    assert(result("Command interrupted/unknown; verify device before reissuing", 2, &why)==HC_TIMEOUT);
    assert(result("Previously dispatched scene is unknown; not retried", 2, &why)==HC_TIMEOUT);
    assert(result("Queued: LIVING (waiting for network)", 2, &why)==NT_PENDING);
    assert(result("Control lights", 2, &why)==NT_PENDING);
    { /* Unterminated text filling the whole field is read with its bound. */
        memset(rec, 0, sizeof rec); memset(rec+NT_OFF_TEXT, 'A', NT_TEXT_MAX); rec[NT_OFF_TEXT+NT_TEXT_MAX]='K';
        assert(nt_result(rec, 1, &why)==NT_PENDING);
    }
    /* Target: newest companion notice, never the PING test, never another app. */
    memset(&st, 0, sizeof st);
    assert(!nt_latest(&ns, rec, &seq, &quiet, &sc));
    add(&st, 3, 50, "com.whatsapp", "Alice", "KITCHEN accepted");
    add(&st, 70009, 40, "dev.fit3.home", "Fit3 Home Control", "Control lights");
    add(&st, 70009, 70, "dev.fit3.home", "Fit3 safe PING test", "On the Fit3, reply PING.");
    add(&st, 70009, 45, "dev.fit3.homey", "Fake", "Control lights");
    add(&st, 1063, 44, "dev.fit3.home", "Fit3 Home Control", "Earlier");
    assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && seq==44);
    st.n[4].seq=30; assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && seq==40);
    assert(!quiet);
    add(&st, 8164, 41, "dev.fit3.home", "Fit3 Home Control", "Control lights (no results)");
    assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && seq==41 && quiet);
    st.count--;                                                          /* results back on */
    add(&st, 8164, 41, "dev.fit3.home", NT_LINK_TITLE, "");
    assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && seq==41 && quiet);
    st.n[st.count-1].title=NT_LINK_TITLE_OLD;
    assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && quiet);
    st.n[st.count-1].title=NT_GPS_TITLE;
    assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && quiet);
    st.n[st.count-1].title="Fit 3 Link failed";
    assert(nt_latest(&ns, rec, &seq, &quiet, &sc) && !quiet);
    st.count--;
    /* End to end with the control model: Kitchen. */
    hc_init(&m); memset(&t, 0, sizeof t);
    assert(hc_begin(&m, 1, HC_TRIGGER, 0, 0, frame) && nt_accepts(frame));
    t.seq0=40; t.device=frame[2]; t.req_lo=frame[4]; t.req_hi=frame[5]; t.active=1;
    assert(nt_poll(&ns, rec, &t, &why)==NT_PENDING);            /* only the old notice */
    add(&st, 70009, 71, "dev.fit3.home", "Fit3 Home Control", "Queued: KITCHEN (waiting for network)");
    assert(nt_poll(&ns, rec, &t, &why)==NT_PENDING);
    add(&st, 70009, 72, "dev.fit3.home", "Fit3 Home Control", "KITCHEN accepted");
    i=nt_poll(&ns, rec, &t, &why); assert(i==HC_ACCEPTED);
    nt_response(&t, i, out); assert(hc_receive(&m, out, 8) && m.status==HC_ACCEPTED && !m.pending);
    /* Same command again: the old "KITCHEN accepted" (seq 72) is not the new answer. */
    assert(hc_begin(&m, 1, HC_TRIGGER, 0, 1000, frame)); t.seq0=72; t.req_lo=frame[4]; t.req_hi=frame[5];
    assert(nt_poll(&ns, rec, &t, &why)==NT_PENDING);
    add(&st, 70009, 73, "dev.fit3.home", "Fit3 Home Control", "Failed/unknown (3); do not retry blindly");
    add(&st, 70009, 74, "dev.fit3.home", "Fit3 Home Control", "KITCHEN accepted");   /* newest final notice wins */
    i=nt_poll(&ns, rec, &t, &why); assert(i==HC_ACCEPTED);
    nt_response(&t, i, out); assert(hc_receive(&m, out, 8));
    /* Status file the companion writes when it sends no result notice: {seq, status} per device. */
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
        {   /* interim "phone has it", then the outcome */
            HcSlot p={0}; hc_u8 f[NT_RESULT_SIZE]={0};
            f[2]=255; assert(hc_slot_begin(&p, nt_file_seq(f, 2), 100) && !p.phone && !nt_slot_file(&p, f, 2));
            f[2]=1; f[3]=HC_PHONE; assert(nt_file_status(f, 2, 255)==0);           /* a build without HC_PHONE keeps waiting */
            assert(nt_slot_file(&p, f, 2) && p.pending && p.phone && p.seq0==1 && !nt_slot_file(&p, f, 2));
            f[2]=2; f[3]=HC_ACCEPTED; assert(nt_slot_file(&p, f, 2) && !p.pending && p.status==HC_ACCEPTED);
            assert(!nt_slot_file(&p, f, 2));                                       /* no longer waiting */
            assert(hc_slot_begin(&p, 2, 200) && !p.phone);
            f[2]=4; f[3]=HC_BACKEND; assert(nt_slot_file(&p, f, 2) && p.status==HC_BACKEND);  /* interim never seen */
            assert(hc_slot_begin(&p, 4, 300)); f[2]=5; f[3]=HC_PHONE; assert(nt_slot_file(&p, f, 2));
            assert(hc_slot_tick(&p, 2, 300+HC_TIMEOUT_MS) && p.status==HC_TIMEOUT && p.phone);
            assert(hc_slot_begin(&p, 5, 400) && !nt_slot_file(&p, f, 2) && !nt_slot_file(&p, f, 0) && !nt_slot_file(&p, f, 25));
        }
        raw[0]=0; raw[1]=HC_ACCEPTED; assert(nt_file_status(raw, 1, 0)==0);            /* same seq as at press: old answer */
        assert(!hc_slot_tick(&a1, 1, 1000+HC_TIMEOUT_MS-1) && hc_slot_tick(&a1, 1, 1000+HC_TIMEOUT_MS) && a1.status==HC_TIMEOUT && !a1.pending);
        assert(hc_slot_begin(&a1, 0, 5000) && !hc_slot_tick(&a1, HC_ALL_OFF, 5000+HC_TIMEOUT_MS-1) && hc_slot_tick(&a1, HC_ALL_OFF, 5000+HC_TIMEOUT_MS));
    }
    /* A response for an old request id is refused by the model. */
    assert(hc_begin(&m, 2, HC_TRIGGER, 0, 2000, frame)); out[2]=2; assert(!hc_receive(&m, out, 8));
    /* seq_id wrap-around. */
    assert(nt_after(5u, 0xfffffff0u) && !nt_after(0xfffffff0u, 5u));
    /* Frame checks: TRIGGER 1..8 only. */
    { hc_u8 f[6]={1,3,8,0,1,0}; assert(nt_accepts(f)); f[1]=1; assert(!nt_accepts(f)); f[1]=3; f[2]=9; assert(!nt_accepts(f)); f[2]=1; f[4]=0; assert(!nt_accepts(f)); }
    /* The scan lists every group once, then reads each group by its key, capped at NT_PER_GROUP. */
    st.calls=0; st.lists=0; nt_latest(&ns, rec, &seq, &quiet, &sc);
    assert(st.lists==3 && st.calls==st.count && sc.groups==3 && sc.notices==st.count);   /* 3 groups hold notices */
    assert(sc.ours==st.count-2);                                         /* not WhatsApp, not the look-alike package */
    nt_diag(&sc, diag); assert(!strcmp(diag, "3/9/7"));
    { /* No companion notice: the diagnostics say what was seen. */
        Store o; NtStore on; memset(&o, 0, sizeof o); on.list=list; on.fetch=fetch; on.ctx=&o;
        assert(!nt_latest(&on, rec, &seq, &quiet, &sc)); nt_diag(&sc, diag); assert(!strcmp(diag, "0/0/0"));
        add(&o, 4000000000u, 5, "com.whatsapp", "Alice", "Hi"); add(&o, 77, 6, "dev.fit3.home", "Fit3 safe PING test", "PING");
        assert(!nt_latest(&on, rec, &seq, &quiet, &sc)); nt_diag(&sc, diag); assert(!strcmp(diag, "2/2/1"));
        sc.groups=99; sc.notices=10; sc.ours=0; nt_diag(&sc, diag); assert(!strcmp(diag, "99/10/0"));
    }
    hc_unavailable(&m); assert(m.status==HC_UNAVAILABLE && !hc_tick(&m, 99999));
    assert(hc_begin(&m, 4, HC_TRIGGER, 0, 0, frame)); hc_sent(&m); assert(!m.pending && m.status==HC_SENT && !hc_tick(&m, 99999) && !hc_receive(&m, out, 8));
    { /* BLE reserved-seq frame "F3C1:<ii>:<dd>" (contract: notice.h NT_BLE_*). */
        char b[24]; unsigned i, id, dev; hc_u8 n;
        assert(NT_BLE_SEQ==0xFFFFFFFEu && NT_BLE_LEN==10u && !strcmp(NT_BLE_TAG, "F3C1"));
        /* golden strings */
        memset(b, 0x55, sizeof b); assert(nt_ble_format(b, 7, 3)==10 && !memcmp(b, "F3C1:07:03", 10));
        assert(nt_ble_format(b, 0, 1)==10 && !memcmp(b, "F3C1:00:01", 10));
        assert(nt_ble_format(b, 0xFF, 24)==10 && !memcmp(b, "F3C1:FF:24", 10));
        assert(nt_ble_format(b, 0xA5, 9)==10 && !memcmp(b, "F3C1:A5:09", 10));
        assert(nt_ble_format(b, 0x1E, 10)==10 && !memcmp(b, "F3C1:1E:10", 10));
        /* every id and device: always 10 bytes, uppercase hex id, two decimal digits, nothing written past byte 10 */
        for (id=0; id<256; ++id) for (dev=1; dev<=24; ++dev) {
            char want[11]; static const char hex[]="0123456789ABCDEF";
            memset(b, 0xAA, sizeof b);
            assert(nt_ble_format(b+3, (hc_u8)id, (hc_u8)dev)==10);
            for (i=0; i<3; ++i) assert((unsigned char)b[i]==0xAA);                 /* nothing before */
            for (i=13; i<sizeof b; ++i) assert((unsigned char)b[i]==0xAA);         /* nothing after: no overflow, no terminator */
            sprintf(want, "F3C1:%c%c:%02u", hex[id>>4], hex[id&15], dev);
            assert(!memcmp(b+3, want, 10));
        }
        /* device bounds: 0 and 25..255 write nothing and return 0; a null buffer is refused */
        for (dev=0; dev<256; ++dev) if (dev<1 || dev>24) {
            memset(b, 0xAA, sizeof b); assert(nt_ble_format(b, 1, (hc_u8)dev)==0);
            for (i=0; i<sizeof b; ++i) assert((unsigned char)b[i]==0xAA);
        }
        assert(nt_ble_format(0, 1, 1)==0);
        /* the id is a u8 that wraps: 0xFF is followed by 00 */
        n=0xFF; n=(hc_u8)(n+1); nt_ble_format(b, n, 5); assert(!memcmp(b, "F3C1:00:05", 10));
    }
    { /* BLE text frame "F3C2:<ii>:<text>" (notice.h nt_ble_text_format). */
        char b[NT_BLE_TEXT_HEAD+NT_BLE_TEXT_MAX+8]; char t[NT_BLE_TEXT_MAX+4]; unsigned i;
        assert(!strcmp(NT_BLE_TEXT_TAG, "F3C2") && NT_BLE_TEXT_HEAD==8u && NT_BLE_TEXT_MAX==64u);
        memset(b, 0x55, sizeof b); assert(nt_ble_text_format(b, 0x0A, "GPS ON")==14 && !memcmp(b, "F3C2:0A:GPS ON", 14) && (unsigned char)b[14]==0x55);
        assert(nt_ble_text_format(b, 0xFF, "PHOTO NEW 1")==19 && !memcmp(b, "F3C2:FF:PHOTO NEW 1", 19));
        assert(nt_ble_text_format(b, 0, "WA PHOTO 1766300000000 0123abcd 89ef0123")==48 && !memcmp(b, "F3C2:00:WA PHOTO 1766300000000 0123abcd 89ef0123", 48));
        for (i=0; i<NT_BLE_TEXT_MAX; ++i) t[i]='x';
        t[NT_BLE_TEXT_MAX]=0;
        assert(nt_ble_text_format(b, 1, t)==NT_BLE_TEXT_HEAD+NT_BLE_TEXT_MAX);
        t[NT_BLE_TEXT_MAX]='x'; t[NT_BLE_TEXT_MAX+1]=0;
        memset(b, 0xAA, sizeof b); assert(nt_ble_text_format(b, 1, t)==0 && (unsigned char)b[0]==0xAA);
        assert(nt_ble_text_format(b, 1, "")==0 && nt_ble_text_format(b, 1, 0)==0 && nt_ble_text_format(0, 1, "A")==0);
        assert(nt_ble_text_format(b, 1, "a\nb")==0 && nt_ble_text_format(b, 1, "a\x7f")==0 && nt_ble_text_format(b, 1, "\xc3\xa9")==0);
    }
    puts("notice transport tests passed"); return 0;
}
