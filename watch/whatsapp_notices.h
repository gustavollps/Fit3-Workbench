#ifndef FIT3_WHATSAPP_NOTICES_H
#define FIT3_WHATSAPP_NOTICES_H
/* Live band notification candidates; with images_only they are the ones whose text starts a picture message (camera emoji). */
#include "notice.h"
#include "whatsappdir.h"
#define WA_MAX 10u
#define WA_TITLE 28u
#define WA_STATUS_PATH WHATSAPP_DIR "/waphotost.bin"
#define WA_PHOTO_PATH WHATSAPP_DIR "/waphoto.bin"       /* the one file the companion writes a WhatsApp picture to (never a camera ring slot) */
#define WA_STATUS_BYTES 16u
/* PST1 plus timestamp; reject incomplete, invalid or another request's reply. */
static __attribute__((unused)) int wa_status(const hc_u8 *b, unsigned n, hc_u32 lo, hc_u32 hi) {
    return n==WA_STATUS_BYTES && b[0]=='P' && b[1]=='S' && b[2]=='T' && b[3]=='1' && b[4] && b[6]<10u && b[7]<=10u && nt_u32(b+8)==lo && nt_u32(b+12)==hi;
}
typedef struct { hc_u32 seq, key_hash, tag_hash, time_lo, time_hi, title_hash, text_hash; unsigned key_len, tag_len; char title[WA_TITLE]; } WaNotice;
/* images_only: wa_visit keeps only notifications whose text carries the camera emoji WhatsApp puts in front of a picture message. */
typedef struct { WaNotice item[WA_MAX]; unsigned count; unsigned images_only; } WaNotices;
/* Format the raw 64-bit timestamp without compiler 64-bit division helpers.
   20 digits cover UINT64_MAX; caller supplies at least 48 bytes including the hashes. */
static __attribute__((unused)) int wa_command(char *out, hc_u32 hi, hc_u32 lo, hc_u32 title, hc_u32 text) {
    unsigned char d[20]; unsigned i, j, carry, n=0; char *p=out;
    /* the band image has no libc: a plain zeroing loop or initializer may become a memset call */
    for (j=0; j<20; ++j) { d[j]=0; __asm__ volatile("" ::: "memory"); }
    if (!hi && !lo) { *out=0; return 0; }
    for (i=0; i<64; ++i) {
        carry = i<32 ? ((hi >> (31u-i)) & 1u) : ((lo >> (63u-i)) & 1u);
        for (j=0; j<20; ++j) { unsigned v=(unsigned)d[j]*2u+carry; d[j]=(unsigned char)(v%10u); carry=v/10u; }
    }
    { const char *s="WA PHOTO "; while (*s) *p++=*s++; }
    for (i=20; i; --i) if (d[i-1] || n) { *p++=(char)('0'+d[i-1]); ++n; }
    { const char *hex="0123456789abcdef"; hc_u32 hashes[2]; hashes[0]=title; hashes[1]=text;
      for (j=0;j<2;++j) { *p++=' '; for (i=0;i<8;++i) *p++=hex[(hashes[j]>>(28u-4u*i))&15u]; } }
    *p=0; return 1;
}
/* FNV-1a 32 of an explicitly bounded byte span. */
static __attribute__((unused)) hc_u32 wa_hash(const hc_u8 *p, unsigned n) {
    hc_u32 h=2166136261u; unsigned i;
    for (i=0;i<n;++i) h=(h^p[i])*16777619u;
    return h;
}
/* First 40 UTF-8 code points, including all bytes of the last complete point.
   A truncated multibyte point at the record boundary is not included. */
static __attribute__((unused)) unsigned wa_text_prefix(const hc_u8 *p, unsigned n) {
    unsigned i=0, count=0;
    while (i<n && count<40u) {
        unsigned j, len=1; hc_u8 c=p[i];
        if (c>=0xc2u && c<=0xdfu) len=2;
        else if (c>=0xe0u && c<=0xefu) len=3;
        else if (c>=0xf0u && c<=0xf4u) len=4;
        if (len>n-i) break;
        for (j=1; j<len; ++j) if ((p[i+j]&0xc0u)!=0x80u) break;
        if (j<len) len=1; /* malformed input: count the offending byte */
        i+=len; ++count;
    }
    return i;
}
/* U+1F4F7 (F0 9F 93 B7) anywhere in the n text bytes. A message that really contains the emoji also passes: accepted. */
static __attribute__((unused)) int wa_has_camera(const hc_u8 *p, unsigned n) {
    unsigned i;
    for (i=0; i+3u<n; ++i) if (p[i]==0xf0u && p[i+1]==0x9fu && p[i+2]==0x93u && p[i+3]==0xb7u) return 1;
    return 0;
}
static __attribute__((unused)) int wa_package(const hc_u8 *r, const char *pkg) {
    unsigned n=nt_len(pkg);
    return nt_field(r+NT_OFF_PKG, NT_PKG_MAX)==n && nt_find(r+NT_OFF_PKG,n,pkg)==1;
}
static __attribute__((unused)) void wa_visit(void *v, const hc_u8 *r) {
    WaNotices *w=(WaNotices *)v; unsigned i, j, n; hc_u32 seq=nt_seq(r);
    if (!wa_package(r,"com.whatsapp") && !wa_package(r,"com.whatsapp.w4b")) return;
    if (w->images_only && !wa_has_camera(r+NT_OFF_TEXT,nt_field(r+NT_OFF_TEXT,NT_TEXT_MAX))) return;
    for (i=0; i<w->count; ++i) {
        if (w->item[i].seq==seq) return;
        if (nt_after(seq,w->item[i].seq)) break;
    }
    if (i>=WA_MAX) return;
    if (w->count<WA_MAX) ++w->count;
    for (j=w->count-1; j>i; --j) w->item[j]=w->item[j-1];
    w->item[i].seq=seq;
    /* Raw candidate timestamp, little-endian words. Its meaning is not yet verified. */
    w->item[i].time_lo=nt_u32(r+0x1b0u);
    w->item[i].time_hi=nt_u32(r+0x1b4u);
    w->item[i].key_len=nt_field(r+3,NT_OFF_GROUP-3u);
    w->item[i].tag_len=nt_field(r+0x128u,NT_OFF_TITLE-0x128u);
    w->item[i].key_hash=wa_hash(r+3,w->item[i].key_len);
    w->item[i].tag_hash=wa_hash(r+0x128u,w->item[i].tag_len);
    w->item[i].title_hash=wa_hash(r+NT_OFF_TITLE,nt_field(r+NT_OFF_TITLE,NT_TITLE_MAX));
    n=nt_field(r+NT_OFF_TEXT,NT_TEXT_MAX);
    w->item[i].text_hash=wa_hash(r+NT_OFF_TEXT,wa_text_prefix(r+NT_OFF_TEXT,n));
    n=nt_field(r+NT_OFF_TITLE,NT_TITLE_MAX); if (n>=WA_TITLE) n=WA_TITLE-1;
    for (j=0; j<n; ++j) { hc_u8 c=r[NT_OFF_TITLE+j]; w->item[i].title[j]=(c>=32 && c<127) ? (char)c : '?'; }
    w->item[i].title[n]=0;
}
#endif
