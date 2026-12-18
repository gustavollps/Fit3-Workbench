#ifndef MUSIC_BT_NAME_H
#define MUSIC_BT_NAME_H
#include <stddef.h>
#include <stdint.h>
/* Preserve valid UTF-8; replace controls, malformed and truncated sequences. */
static inline void music_bt_name(char *out, size_t cap, const uint8_t *src, size_t n) {
    size_t i=0, o=0, k, len; uint32_t cp, min;
    if(!cap) return;
    while(i<n && o+1<cap) {
        uint8_t c=src[i];
        if(c<0x80) { out[o++]=(c>=32 && c!=127)?(char)c:'?'; i++; continue; }
        if(c>=0xc2 && c<=0xdf) {len=2; cp=c&31u; min=0x80;}
        else if(c>=0xe0 && c<=0xef) {len=3; cp=c&15u; min=0x800;}
        else if(c>=0xf0 && c<=0xf4) {len=4; cp=c&7u; min=0x10000;}
        else {out[o++]='?'; i++; continue;}
        if(len>n-i) {out[o++]='?'; break;}
        for(k=1;k<len;k++) { if((src[i+k]&0xc0)!=0x80) break; cp=(cp<<6)|(src[i+k]&63u); }
        if(k!=len || cp<min || cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff) || (cp>=0x80 && cp<=0x9f)) {out[o++]='?'; i++; continue;}
        if(o+len>=cap) break;
        for(k=0;k<len;k++) out[o++]=(char)src[i++];
    }
    out[o]=0;
}
#endif
