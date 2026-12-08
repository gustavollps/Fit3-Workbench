/* Four bounded map slots; phone owns the manifest, band owns the selection. */
#ifndef FIT3_MAPSLOTS_H
#define FIT3_MAPSLOTS_H
#include "mapdraw.h"
#define MLS_COUNT 4u
#define MLS_BYTES (4u + 36u * MLS_COUNT)
#define MLS_ACTIVE_BYTES 12u
#define MLS_FN static __attribute__((unused))
typedef struct { md_u32 crc, size, refs_crc; char name[25]; } MlSlot;
MLS_FN md_u32 ml_u32(const md_u8 *p) { return (md_u32)p[0] | (md_u32)p[1]<<8 | (md_u32)p[2]<<16 | (md_u32)p[3]<<24; }
MLS_FN void ml_put(md_u8 *p, md_u32 v) { p[0]=(md_u8)v; p[1]=(md_u8)(v>>8); p[2]=(md_u8)(v>>16); p[3]=(md_u8)(v>>24); }
MLS_FN md_u32 ml_crc(const md_u8 *p, md_u32 n) {
    md_u32 c=0xffffffffu, i, k;
    for (i=0;i<n;i++) { c ^= p[i]; for(k=0;k<8;k++) c=(c>>1) ^ (0xedb88320u & (0u-(c&1u))); }
    return c ^ 0xffffffffu;
}
MLS_FN int ml_manifest(const md_u8 *p, md_u32 n, MlSlot *slots) {
    md_u32 i,j;
    if(n != MLS_BYTES || p[0]!='M'||p[1]!='S'||p[2]!='L'||p[3]!='1') return 0;
    for(i=0;i<MLS_COUNT;i++) { const md_u8 *q=p+4+i*36; MlSlot *s=&slots[i];
        s->crc=ml_u32(q); s->size=ml_u32(q+4); s->refs_crc=ml_u32(q+8);
        for(j=0;j<24;j++) { if(q[12+j] && (q[12+j]<32 || q[12+j]>126)) return 0; s->name[j]=(char)q[12+j]; }
        s->name[24]=0;
        if(s->name[0] && (!s->size || s->size>512u*1024u)) return 0;
    }
    return 1;
}
MLS_FN void ml_active(md_u8 *p, md_u32 slot, md_u32 crc) { p[0]='M';p[1]='A';p[2]='S';p[3]='1';ml_put(p+4,slot);ml_put(p+8,crc); }
#endif
