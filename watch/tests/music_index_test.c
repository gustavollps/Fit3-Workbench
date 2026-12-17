#pragma GCC diagnostic ignored "-Wunused-function"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../musicindex.h"

typedef struct { const uint8_t *p; unsigned n, at, chunk; int fail; } Reader;
static int take(void *ctx, uint8_t *p, unsigned n) {
    Reader *r = ctx;
    if (r->fail && r->at >= 80) return -1;
    if (n > r->chunk) n = r->chunk;
    if (n > r->n-r->at) n = r->n-r->at;
    memcpy(p, r->p+r->at, n); r->at += n; return (int)n;
}
static void header(uint8_t *p) {
    memset(p,0,80); memcpy(p,"F3SB",4); p[4]=1; p[5]=0xbd; p[6]=35; p[8]=10; p[12]=83;
    memcpy(p+16,"Index song",10); memcpy(p+48,"Artist",6);
}
int main(int argc, char **argv) {
    uint8_t p[MI_BYTES], song[5000], hdr[80], *r; Reader io; unsigned i; uint32_t a,b,c;
    const uint8_t token[MI_TOKEN_BYTES] = {1,2,3,4,5,6,7,8};
    mi_begin(p); assert(p[4] == MI_VERSION && !memcmp(p+8, "\0\0\0\0\0\0\0\0", 8));
    mi_token(p, token); assert(!memcmp(p+8, token, sizeof token));
    for (i=0;i<MP_SLOTS;++i) mi_set(mi_record(p,i), MI_UNKNOWN, MI_UNKNOWN_SIZE,0,0,0,0);
    memset(song,0xa5,sizeof song); header(song);
    io=(Reader){song,sizeof song,0,17,0}; r=mi_record(p,200);
    assert(mi_inspect(r,take,&io,hdr,MI_UNKNOWN_SIZE)); assert(io.at==4096 && r[0]==MI_HEADER_OK && r[1]==1 && sbf_get32(r+4)==MI_UNKNOWN_SIZE);
    ml_hash(song,4096,&a,&b); assert(sbf_get32(r+88)==a && sbf_get32(r+92)==b && !memcmp(r+8,song,80));
    io=(Reader){song,910,0,67,0}; r=mi_record(p,1); assert(mi_inspect(r,take,&io,hdr,910)); assert(sbf_get32(r+4)==910);
    io=(Reader){song,90,0,67,0}; r=mi_record(p,2); assert(!mi_inspect(r,take,&io,hdr,90) && r[0]==MI_OTHER);
    io=(Reader){(const uint8_t *)"F3SB-GON",8,0,3,0}; r=mi_record(p,3); assert(!mi_inspect(r,take,&io,hdr,8) && r[0]==MI_TOMBSTONE);
    io=(Reader){song,0,0,9,0}; r=mi_record(p,4); assert(!mi_inspect(r,take,&io,hdr,MI_UNKNOWN_SIZE) && r[0]==MI_SHORT && sbf_get32(r+4)==MI_UNKNOWN_SIZE);
    io=(Reader){song,sizeof song,0,80,1}; r=mi_record(p,5); assert(!mi_inspect(r,take,&io,hdr,MI_UNKNOWN_SIZE) && r[0]==MI_UNKNOWN && !r[1]);
    io=(Reader){(const uint8_t *)"F3SB-GON",8,0,3,0}; r=mi_record(p,6); assert(!mi_inspect(r,take,&io,hdr,MI_UNKNOWN_SIZE) && r[0]==MI_SHORT);
    io=(Reader){song,910,0,67,0}; r=mi_record(p,7); assert(mi_inspect(r,take,&io,hdr,MI_UNKNOWN_SIZE) && !r[1]);
    io=(Reader){song,900,0,67,0}; r=mi_record(p,8); assert(!mi_inspect(r,take,&io,hdr,910) && r[0]==MI_UNKNOWN);
    c=mi_finish(p); assert(c==ml_crc(p,MI_BYTES-4u) && sbf_get32(p+MI_BYTES-4u)==c);
    if (argc==2) { FILE *f=fopen(argv[1],"wb"); assert(f && fwrite(p,1,sizeof p,f)==sizeof p && !fclose(f)); }
    puts("music_index_test: ok"); return 0;
}
