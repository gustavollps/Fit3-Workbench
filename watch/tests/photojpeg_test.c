/* JPEG envelope, decoding and bounds using deterministic generated JPEG fixtures. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../photojpeg.h"
static void p16(unsigned char *p, unsigned n) { p[0] = n; p[1] = n >> 8; }
static void p32(unsigned char *p, unsigned n) { p16(p,n); p16(p+2,n>>16); }
static void crc(unsigned char *b, unsigned n) { p32(b+16,pf_crc32(b+20,n-20)); }
static void fixture(const char *path, unsigned w, unsigned h) {
    FILE *f = fopen(path,"rb"); long jlen; unsigned n, i; unsigned char *b, *out, *pool; PfImage im;
    assert(f); assert(!fseek(f,0,SEEK_END)); jlen=ftell(f); assert(jlen>0 && jlen<=PF_JPEG_MAX); rewind(f);
    n=PF_JPEG_PREFIX+(unsigned)jlen; b=calloc(1,n); out=malloc(PF_HEADER+w*h+32); pool=malloc(PF_JPEG_WORK_BYTES); assert(b&&out&&pool);
    memcpy(b,"PHJ1",4); b[4]=1; p16(b+6,w); p16(b+8,h); p32(b+12,jlen);
    for(i=0;i<256;i++) p16(b+20+2*i,i*257u);
    for(i=0;i<4096;i++) b[532+i]=i;
    assert(fread(b+PF_JPEG_PREFIX,1,jlen,f)==(size_t)jlen); fclose(f); crc(b,n);
    assert(pf_jpeg_size(b,20)==n && pf_jpeg_ok(b,n));
    memset(out,0xa5,PF_HEADER+w*h+32);
    assert(pf_jpeg_decode_validated(b,n,out,pool,&im));
    assert(im.w==w && im.h==h && im.seq==1 && im.pal==out+16 && im.idx==out+PF_HEADER);
    for(i=0;i<32;i++) assert(out[PF_HEADER+w*h+i]==0xa5);
    p16(b+6,w+1); assert(!pf_jpeg_decode_validated(b,n,out,pool,&im)); p16(b+6,w);
    b[n-1]^=1; assert(!pf_jpeg_ok(b,n)); b[n-1]^=1;
    assert(!pf_jpeg_ok(b,n-1));
    /* Recomputed CRC on a truncated scan must fail in decoder itself. */
    p32(b+12,jlen/2); crc(b,PF_JPEG_PREFIX+jlen/2);
    assert(pf_jpeg_ok(b,PF_JPEG_PREFIX+jlen/2));
    assert(!pf_jpeg_decode_validated(b,PF_JPEG_PREFIX+jlen/2,out,pool,&im));
    p32(b+12,PF_JPEG_MAX+1); assert(!pf_jpeg_size(b,20));
    free(pool); free(out); free(b);
}
int main(void) {
    fixture("watch/tests/fixtures/jpeg-1x1.jpg",1,1);
    fixture("watch/tests/fixtures/jpeg-17x19.jpg",17,19);
    fixture("watch/tests/fixtures/jpeg-512x804.jpg",512,804);
    puts("photo JPEG tests passed"); return 0;
}
