#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../musicfileverify.h"
typedef struct { unsigned n, at, reported, closes, fail_at, changed, close_error; } Fake;
static int size(void *p, uint32_t *n) { Fake *f=p; *n=f->reported+(f->changed && f->at==f->n); return 1; }
static int read_file(void *p, uint8_t *out, unsigned n) {
    Fake *f=p; if (f->at>=f->fail_at) return -1;
    if (n>f->n-f->at) n=f->n-f->at;
    if (n>97) n=97;
    memset(out,'a',n); f->at+=n; return (int)n;
}
static int close_file(void *p) { Fake *f=p; ++f->closes; return (int)f->close_error; }
static unsigned run(MusicFileVerify *v, Fake *f, unsigned expected) {
    MusicVerifyIo io={f,size,read_file,close_file}; uint8_t buf[128]; unsigned steps=0;
    if (mv_begin(v,&io,expected)) while(v->state==MV_READING && ++steps<1000) mv_step(v,buf,sizeof buf);
    assert(f->closes==1); return v->state;
}
int main(void) {
    MusicFileVerify v={0}; Fake f={1000,0,1000,0,~0u,0,0}; MusicSha256 s; uint8_t a[1000], digest[32];
    assert(run(&v,&f,1000)==MV_DONE); memset(a,'a',sizeof a);
    assert(msh_begin(&s,1000) && msh_update(&s,a,1000) && msh_finish(&s,1,digest) && !memcmp(v.digest,digest,32));
    f=(Fake){999,0,1000,0,~0u,0,0}; assert(run(&v,&f,1000)==MV_FAILED);
    f=(Fake){1001,0,1000,0,~0u,0,0}; assert(run(&v,&f,1000)==MV_FAILED);
    f=(Fake){1000,0,1000,0,100,0,0}; assert(run(&v,&f,1000)==MV_FAILED);
    f=(Fake){1000,0,999,0,~0u,0,0}; assert(run(&v,&f,1000)==MV_FAILED);
    f=(Fake){1000,0,1000,0,~0u,1,0}; assert(run(&v,&f,1000)==MV_FAILED);
    f=(Fake){1000,0,1000,0,~0u,0,1}; assert(run(&v,&f,1000)==MV_FAILED);
    { MusicVerifyIo io={&f,size,read_file,close_file}; f=(Fake){1000,0,1000,0,~0u,0,0}; assert(mv_begin(&v,&io,1000)); mv_cancel(&v); mv_cancel(&v); assert(v.state==MV_CANCELLED && f.closes==1); }
    puts("music_fileverify_test: ok"); return 0;
}
