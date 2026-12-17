/* Streaming SHA-256 for the Music slot size limit. Pure C, no I/O, heap allocation, or
   remote request handling. The caller must establish that the exact stored file was read
   to its end before accepting a digest. Not an authentication mechanism. */
#ifndef MUSICSHA256_H
#define MUSICSHA256_H
#include <stdint.h>
#include <string.h>
#define MSH_MAX_BYTES (32u * 1024u * 1024u)
#define MSH_DIGEST_BYTES 32u

typedef struct {
    uint32_t h[8], bytes, expected;
    uint8_t block[64];
    unsigned used;
    int failed, finished;
} MusicSha256;

static inline uint32_t msh_ror(uint32_t v, unsigned n) { return (v >> n) | (v << (32u - n)); }
static inline uint32_t msh_be32(const uint8_t *b) {
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}
static inline void msh_put32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16); b[2] = (uint8_t)(v >> 8); b[3] = (uint8_t)v;
}
static inline void msh_block(MusicSha256 *s) {
    static const uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t w[16], a=s->h[0], b=s->h[1], c=s->h[2], d=s->h[3], e=s->h[4], f=s->h[5], g=s->h[6], h=s->h[7];
    unsigned i;
    for (i=0;i<64u;i++) {
        uint32_t x,y,t1,t2;
        if (i<16u) w[i]=msh_be32(s->block+4u*i);
        else {
            x=w[(i-15u)&15u]; y=w[(i-2u)&15u];
            w[i&15u]+=(msh_ror(x,7)^msh_ror(x,18)^(x>>3))+w[(i-7u)&15u]+(msh_ror(y,17)^msh_ror(y,19)^(y>>10));
        }
        t1=h+(msh_ror(e,6)^msh_ror(e,11)^msh_ror(e,25))+((e&f)^(~e&g))+k[i]+w[i&15u];
        t2=(msh_ror(a,2)^msh_ror(a,13)^msh_ror(a,22))+((a&b)^(a&c)^(b&c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
static inline int msh_begin(MusicSha256 *s, uint32_t expected) {
    static const uint32_t init[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    memset(s,0,sizeof *s); memcpy(s->h,init,sizeof init); s->expected=expected;
    if (expected>MSH_MAX_BYTES) { s->failed=1; return 0; }
    return 1;
}
static inline int msh_update(MusicSha256 *s, const uint8_t *p, uint32_t n) {
    if (s->failed || s->finished || n>s->expected-s->bytes || (!p && n)) { s->failed=1; return 0; }
    s->bytes+=n;
    while (n) {
        unsigned take=64u-s->used; if (take>n) take=n;
        memcpy(s->block+s->used,p,take); s->used+=take; p+=take; n-=take;
        if (s->used==64u) { msh_block(s); s->used=0; }
    }
    return 1;
}
/* A read error or cancellation poisons this operation, even if all expected bytes were read. */
static inline void msh_abort(MusicSha256 *s) { s->failed=1; }
/* `end_confirmed` means the caller established actual EOF with a validated local API.
   It is NOT enough that the byte count supplied by the phone has been reached. */
static inline int msh_finish(MusicSha256 *s, int end_confirmed, uint8_t out[MSH_DIGEST_BYTES]) {
    unsigned i;
    if (s->failed || s->finished || s->bytes!=s->expected || !end_confirmed || !out) { s->failed=1; return 0; }
    s->block[s->used++]=0x80u;
    if (s->used>56u) { memset(s->block+s->used,0,64u-s->used); msh_block(s); s->used=0; }
    memset(s->block+s->used,0,56u-s->used);
    /* At most 32 MiB, so the high 32 bits of the big-endian bit length are zero. */
    msh_put32(s->block+56,0); msh_put32(s->block+60,s->bytes*8u); msh_block(s);
    for (i=0;i<8u;i++) msh_put32(out+4u*i,s->h[i]);
    s->finished=1; return 1;
}
#endif
