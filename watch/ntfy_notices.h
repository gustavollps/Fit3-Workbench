#ifndef FIT3_NTFY_NOTICES_H
#define FIT3_NTFY_NOTICES_H
/* The ntfy Android app's notifications that are alive on the phone now, listed by the ntfy viewer: the companion reads them (notification listener)
   and writes them to NY_LIVE_PATH when the band asks ("NTFY LIST"); the band's own notice store is not used. */
#include "whatsapp_notices.h"
#include "ntfydir.h"
#define NY_MAX 10u
#define NY_STATUS_PATH NTFY_DIR "/status.bin"
#define NY_PHOTO_PATH NTFY_DIR "/photo.bin"        /* the one file the companion writes an ntfy picture to */
/* "NTFY PHOTO <time ms> <title hash> <text hash>": wa_command's numbers behind another verb (11 + 20 + 18 bytes at most, below the 64 of a text frame). */
static __attribute__((unused)) int ny_command(char *out, hc_u32 hi, hc_u32 lo, hc_u32 title, hc_u32 text) {
    char t[48]; const char *p, *s=t+9; char *o=out; /* skip "WA PHOTO " */
    if (!wa_command(t,hi,lo,title,text)) { *out=0; return 0; }
    for (p="NTFY PHOTO "; *p; ) *o++=*p++;
    while (*s) *o++=*s++;
    *o=0; return 1;
}
/* The live list the companion writes: "NLV1", the request's 16-bit nonce (LE), the count, a flag byte (1: the companion has no notification
   access), then NY_ITEM_BYTES per notification, newest first. Anything else (wrong nonce, wrong length) is rejected, so a stale file never shows. */
#define NY_LIVE_PATH NTFY_DIR "/live.bin"
#define NY_LABEL 40u
#define NY_ITEM_BYTES (16u + NY_LABEL)       /* time lo, time hi, title hash, text hash (u32 LE each), label (NUL-padded ASCII) */
#define NY_LIVE_MAX (8u + NY_MAX * NY_ITEM_BYTES)
typedef struct { hc_u32 lo, hi, title_hash, text_hash; char label[NY_LABEL]; } NyItem;
typedef struct { NyItem item[NY_MAX]; unsigned count, no_access; } NyLive;
/* "NTFY LIST <nonce as 4 hex digits>" */
static __attribute__((unused)) void ny_list_command(char *out, unsigned nonce) {
    const char *p="NTFY LIST "; unsigned i;
    while (*p) *out++=*p++;
    for (i=0; i<4; ++i) { unsigned d=(nonce>>(12u-4u*i))&15u; *out++=(char)(d<10u ? '0'+d : 'a'+d-10u); }
    *out=0;
}
/* Parse a live list; 0 when it is incomplete, longer than any list, or another request's. */
static __attribute__((unused)) int ny_live_parse(NyLive *w, const hc_u8 *b, unsigned n, unsigned nonce) {
    unsigned i, j, c;
    if (n<8u || b[0]!='N' || b[1]!='L' || b[2]!='V' || b[3]!='1' || (unsigned)(b[4] | (b[5]<<8))!=(nonce & 0xffffu)) return 0;
    c=b[6]; if (c>NY_MAX || n!=8u+c*NY_ITEM_BYTES) return 0;
    w->count=c; w->no_access=b[7]!=0;
    for (i=0; i<c; ++i) {
        const hc_u8 *r=b+8u+i*NY_ITEM_BYTES; NyItem *it=&w->item[i];
        it->lo=nt_u32(r); it->hi=nt_u32(r+4); it->title_hash=nt_u32(r+8); it->text_hash=nt_u32(r+12);
        for (j=0; j<NY_LABEL-1u; ++j) { hc_u8 ch=r[16u+j]; if (!ch) break; it->label[j]=(ch>=32 && ch<127) ? (char)ch : '?'; }
        it->label[j]=0;
    }
    return 1;
}
#endif
