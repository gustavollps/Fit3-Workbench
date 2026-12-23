#ifndef FIT3_TODO_H
#define FIT3_TODO_H
/* To-do lists on the band: file formats and model, freestanding (no libc, no
   globals, no 64-bit arithmetic), host-testable. Spec and golden bytes: docs/todo-sync.md.

   todo.dat         phone -> band (in TODO_DIR, watch/tododir.h), one snapshot (little-endian):
     "TDO1" or "TDO2" | u32 snapshot | u8 nlists | u8 0 | u16 nitems | u16 0 | u16 0
     per list: u8 name_len | name | u8 count | [TDO2: u16 open_total | u16 done_total]
     per item: u8 flags(bit0 done) | u8 len(1..160) | text
     u32 CRC-32 (IEEE) of every byte before it
   todo.sav         band -> phone, what was toggled on the band against that snapshot:
     "TDM1" | u32 snapshot | u16 nitems | u16 0 | done bits | changed bits | u32 CRC-32
   Items are numbered across lists in file order (0..nitems-1); bit i is byte i/8, bit i%8.
   `changed` is set only where the band's state differs from the snapshot's, so a
   stale mark can never overwrite a phone-side change the band did not touch.
   Text is UTF-8 without control characters. The parser reads with explicit bounds
   and never trusts a length; a bad file is rejected whole. */
#define TD_FN static __attribute__((unused))
typedef unsigned char td_u8;
typedef unsigned short td_u16;
typedef unsigned int td_u32;
#define TD_MAX_LISTS 8u
#define TD_MAX_ITEMS 600u         /* across all lists: 600 x (2+160 B) + 8 lists x 30 B + 20 B = 97,460 B still fits TD_MAX_FILE with every text at full length */
#define TD_MAX_PER_LIST 200u
#define TD_NAME_MAX 24u
#define TD_TEXT_MAX 160u         /* the full text; the items screen shows the first TD_ROW_MAX bytes and " [...]" */
#define TD_ROW_MAX 40u
#define TD_HEADER 16u
#define TD_MAX_FILE 102400u
#define TD_BITS_BYTES (TD_MAX_ITEMS/8u)
#define TD_MARKS_MAX (12u+2u*TD_BITS_BYTES+4u)

/* Offsets into the caller's buffer; the document borrows it and never copies. */
typedef struct {
    const td_u8 *buf;
    td_u32 snapshot;
    td_u16 nlists, nitems;
    td_u32 list_off[TD_MAX_LISTS];       /* name_len byte of each list (u32: the file is over 64 KB) */
    td_u16 list_first[TD_MAX_LISTS+1];   /* first global item of each list; [nlists] = nitems */
    td_u16 list_open_total[TD_MAX_LISTS], list_done_total[TD_MAX_LISTS];
    td_u32 item_off[TD_MAX_ITEMS];       /* flags byte of each item */
} TodoDoc;
typedef struct { td_u8 done[TD_BITS_BYTES], changed[TD_BITS_BYTES]; } TodoState;

TD_FN td_u32 td_crc32(const td_u8 *p, td_u32 n) {
    td_u32 c=0xFFFFFFFFu, i, k;
    for (i=0; i<n; ++i) { c^=p[i]; for (k=0; k<8; ++k) c=(c>>1)^(0xEDB88320u & (td_u32)-(int)(c&1u)); }
    return ~c;
}
TD_FN td_u32 td_rd32(const td_u8 *p) { return (td_u32)p[0] | ((td_u32)p[1]<<8) | ((td_u32)p[2]<<16) | ((td_u32)p[3]<<24); }
TD_FN td_u16 td_rd16(const td_u8 *p) { return (td_u16)(p[0] | (p[1]<<8)); }
TD_FN void td_wr32(td_u8 *p, td_u32 v) { p[0]=(td_u8)v; p[1]=(td_u8)(v>>8); p[2]=(td_u8)(v>>16); p[3]=(td_u8)(v>>24); }
TD_FN int td_bit(const td_u8 *bits, unsigned i) { return (bits[i>>3]>>(i&7u))&1; }
TD_FN void td_set(td_u8 *bits, unsigned i, int v) { if (v) bits[i>>3]|=(td_u8)(1u<<(i&7u)); else bits[i>>3]&=(td_u8)~(1u<<(i&7u)); }

/* 1 when s[0..n) is well-formed UTF-8 (no overlongs, surrogates, > U+10FFFF) with no control characters. */
TD_FN int td_text_ok(const td_u8 *s, unsigned n) {
    unsigned i=0, need, k; td_u32 cp, min;
    while (i<n) {
        td_u8 c=s[i++];
        if (c<0x20 || c==0x7f) return 0;
        if (c<0x80) continue;
        if (c>=0xC2 && c<=0xDF) { need=1; cp=c&0x1Fu; min=0x80u; }
        else if (c>=0xE0 && c<=0xEF) { need=2; cp=c&0x0Fu; min=0x800u; }
        else if (c>=0xF0 && c<=0xF4) { need=3; cp=c&0x07u; min=0x10000u; }
        else return 0;
        if (i+need>n) return 0;
        for (k=0; k<need; ++k) { if ((s[i]&0xC0u)!=0x80u) return 0; cp=(cp<<6)|(s[i]&0x3Fu); ++i; }
        if (cp<min || cp>0x10FFFFu || (cp>=0xD800u && cp<=0xDFFFu)) return 0;
        if (cp>=0x80u && cp<=0x9Fu) return 0;   /* C1 controls */
    }
    return 1;
}

/* Validates the whole file and fills doc; 1 on success, 0 (doc unusable) otherwise. */
TD_FN int td_parse(TodoDoc *doc, const td_u8 *buf, td_u32 len) {
    td_u32 at, l, i, total=0, body;
    if (!buf || len<TD_HEADER+4u || len>TD_MAX_FILE) return 0;
    if (buf[0]!='T' || buf[1]!='D' || buf[2]!='O' || (buf[3]!='1' && buf[3]!='2')) return 0;
    body=len-4u;
    if (td_crc32(buf, body)!=td_rd32(buf+body)) return 0;
    if (buf[9]!=0 || td_rd16(buf+12)!=0 || td_rd16(buf+14)!=0) return 0;
    doc->buf=buf; doc->snapshot=td_rd32(buf+4); doc->nlists=buf[8]; doc->nitems=td_rd16(buf+10);
    if (doc->nlists>TD_MAX_LISTS || doc->nitems>TD_MAX_ITEMS) return 0;
    at=TD_HEADER;
    for (l=0; l<doc->nlists; ++l) {
        td_u32 nl, cnt, selected_open=0, selected_done=0;
        if (at+1u>body) return 0;
        nl=buf[at];
        if (nl<1u || nl>TD_NAME_MAX || at+1u+nl+1u>body || !td_text_ok(buf+at+1u, nl)) return 0;
        doc->list_off[l]=at; doc->list_first[l]=(td_u16)total;
        cnt=buf[at+1u+nl]; at+=2u+nl;
        if (cnt>TD_MAX_PER_LIST || total+cnt>doc->nitems) return 0;
        if (buf[3]=='2') {
            if (at+4u>body) return 0;
            doc->list_open_total[l]=td_rd16(buf+at); doc->list_done_total[l]=td_rd16(buf+at+2u); at+=4u;
        }
        for (i=0; i<cnt; ++i) {
            td_u32 tl;
            if (at+2u>body || (buf[at]&0xFEu)) return 0;
            tl=buf[at+1u];
            if (tl<1u || tl>TD_TEXT_MAX || at+2u+tl>body || !td_text_ok(buf+at+2u, tl)) return 0;
            if (buf[at]&1u) ++selected_done; else ++selected_open;
            doc->item_off[total++]=at; at+=2u+tl;
        }
        if (buf[3]=='1') { doc->list_open_total[l]=(td_u16)selected_open; doc->list_done_total[l]=(td_u16)selected_done; }
        else if (doc->list_open_total[l]<selected_open || doc->list_done_total[l]<selected_done) return 0;
    }
    doc->list_first[doc->nlists]=(td_u16)total;
    return at==body && total==doc->nitems;
}
/* Name of list l: pointer and length (not terminated). */
TD_FN const td_u8 *td_list_name(const TodoDoc *d, unsigned l, unsigned *len) {
    const td_u8 *p=d->buf+d->list_off[l]; *len=p[0]; return p+1;
}
TD_FN unsigned td_list_count(const TodoDoc *d, unsigned l) { return d->list_first[l+1]-d->list_first[l]; }
/* Text of global item i; *snap_done is the snapshot's own state. */
TD_FN const td_u8 *td_item_text(const TodoDoc *d, unsigned i, unsigned *len, int *snap_done) {
    const td_u8 *p=d->buf+d->item_off[i]; *snap_done=p[0]&1; *len=p[1]; return p+2;
}

/* How many bytes of an n-byte item text the items screen shows: n when it fits in max, else a cut that
   ends on a character boundary, at the last space in the second half of the window when there is one
   (no half word before the " [...]"), with trailing spaces dropped. Always >= 1 for n >= 1. */
TD_FN unsigned td_preview_len(const td_u8 *s, unsigned n, unsigned max) {
    unsigned k, sp;
    if (n<=max) return n;
    k=max; while (k>1u && (s[k]&0xC0u)==0x80u) --k;            /* s[k] starts the first character left out */
    for (sp=k; sp>max/2u && s[sp]!=' '; --sp) { }
    if (sp>max/2u) k=sp;
    while (k>1u && s[k-1u]==' ') --k;
    return k;
}

/* The band's state starts equal to the snapshot, nothing changed. */
TD_FN void td_state_init(const TodoDoc *d, TodoState *s) {
    unsigned i;
    for (i=0; i<TD_BITS_BYTES; ++i) { s->done[i]=0; s->changed[i]=0; }
    for (i=0; i<d->nitems; ++i) td_set(s->done, i, d->buf[d->item_off[i]]&1);
}
/* Toggle item i; returns its new done state, or -1 for a bad index. Flipping back
   to the snapshot's state clears `changed`. */
TD_FN int td_toggle(const TodoDoc *d, TodoState *s, unsigned i) {
    int now, was;
    if (i>=d->nitems) return -1;
    now=!td_bit(s->done, i); was=d->buf[d->item_off[i]]&1;
    td_set(s->done, i, now); td_set(s->changed, i, now!=was);
    return now;
}
TD_FN unsigned td_changed_count(const TodoDoc *d, const TodoState *s) {
    unsigned i, n=0;
    for (i=0; i<d->nitems; ++i) n+=(unsigned)td_bit(s->changed, i);
    return n;
}
TD_FN td_u32 td_list_total(const TodoDoc *d, unsigned l) { return (td_u32)d->list_open_total[l]+d->list_done_total[l]; }
TD_FN td_u32 td_list_done(const TodoDoc *d, const TodoState *s, unsigned l) {
    unsigned i; td_u32 n=d->list_done_total[l];
    for (i=d->list_first[l]; i<d->list_first[l+1]; ++i) {
        int now=td_bit(s->done, i), was=d->buf[d->item_off[i]]&1;
        if (now && !was) ++n; else if (!now && was) --n;
    }
    return n;
}
TD_FN unsigned td_list_open(const TodoDoc *d, const TodoState *s, unsigned l) { return td_list_total(d,l)-td_list_done(d,s,l); }

/* Marks file for `s`; returns its length, 0 when cap is too small. */
TD_FN unsigned td_marks_encode(const TodoDoc *d, const TodoState *s, td_u8 *out, unsigned cap) {
    unsigned nb=((unsigned)d->nitems+7u)/8u, n=12u+2u*nb+4u, i;
    if (cap<n) return 0;
    out[0]='T'; out[1]='D'; out[2]='M'; out[3]='1'; td_wr32(out+4, d->snapshot);
    out[8]=(td_u8)d->nitems; out[9]=(td_u8)(d->nitems>>8); out[10]=0; out[11]=0;
    for (i=0; i<nb; ++i) { out[12+i]=s->done[i]; out[12+nb+i]=s->changed[i]; }
    td_wr32(out+12u+2u*nb, td_crc32(out, 12u+2u*nb));
    return n;
}
/* Loads earlier marks into s when they belong to this very snapshot (same id and
   item count) and are intact; 1 on success, else s is untouched. Bits past nitems must be 0. */
TD_FN int td_marks_load(const TodoDoc *d, TodoState *s, const td_u8 *buf, unsigned len) {
    unsigned nb=((unsigned)d->nitems+7u)/8u, n=12u+2u*nb+4u, i;
    TodoState t;
    if (!buf || len!=n || buf[0]!='T' || buf[1]!='D' || buf[2]!='M' || buf[3]!='1') return 0;
    if (td_crc32(buf, n-4u)!=td_rd32(buf+n-4u) || td_rd32(buf+4)!=d->snapshot || td_rd16(buf+8)!=d->nitems || td_rd16(buf+10)!=0) return 0;
    for (i=0; i<TD_BITS_BYTES; ++i) { t.done[i]=0; t.changed[i]=0; }
    for (i=0; i<nb; ++i) { t.done[i]=buf[12+i]; t.changed[i]=buf[12+nb+i]; }
    for (i=d->nitems; i<nb*8u; ++i) if (td_bit(t.done, i) || td_bit(t.changed, i)) return 0;
    for (i=0; i<d->nitems; ++i)   /* internally consistent: changed <=> done differs from the snapshot */
        if (td_bit(t.changed, i)!=(td_bit(t.done, i)!=(d->buf[d->item_off[i]]&1))) return 0;
    for (i=0; i<TD_BITS_BYTES; ++i) { s->done[i]=t.done[i]; s->changed[i]=t.changed[i]; }   /* not `*s=t`: the compiler would call memcpy, which the band does not have */
    return 1;
}
#endif
