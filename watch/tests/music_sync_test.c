/* Pure host tests: playback discovery, advisory hint, and local SHA-256 primitive.
   No actual band I/O or firmware transport is modeled here. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../musicdiscovery.h"
#include "../musicrefresh.h"
#include "../musicsha256.h"
#include "../enginepolicy.h"

static void make_header(uint8_t h[80], const char *name) {
    memset(h,0,80); memcpy(h,"F3SB",4); h[4]=1; h[5]=0xbd; h[6]=35; h[8]=10; h[12]=83; memcpy(h+16,name,strlen(name));
}
static void test_discovery(void) {
    MusicDiscovery d, e; uint8_t h[80], bad[80]={0}; unsigned i;
    make_header(h,"track"); md_begin(&d);
    for (i=0;i<MP_SLOTS;i++) md_step(&d,(i==0||i==200||i==254)?h:i==4?bad:0,120);
    assert(d.next==MP_SLOTS && d.count==3 && d.slots[0]==0 && d.slots[1]==200 && d.slots[2]==254);
    assert(md_find_slot(&d,200)==1 && md_find_slot(&d,254)==2 && md_find_slot(&d,17)==0);
    md_step(&d,h,120); assert(d.count==3 && d.next==MP_SLOTS);
    md_begin(&e); for(i=0;i<MP_SLOTS;i++) md_step(&e,(i==0||i==200||i==254)?h:0,120);
    assert(md_sum(&e)==md_sum(&d));
    md_begin(&e); for(i=0;i<MP_SLOTS;i++) md_step(&e,h,120);
    assert(e.count==MP_SLOTS && e.slots[254]==254);
    assert(md_sum(&e)!=md_sum(&d));
    assert(ep_library_idle(1,1,0) && !ep_library_idle(0,1,0) && !ep_library_idle(1,0,0) && !ep_library_idle(1,1,1));
    assert(ep_bt_switch_state(0,0,0,0,20000)==0);
    assert(ep_bt_switch_state(0,0,1,100,20000)==0);
    assert(ep_bt_switch_state(1,0,0,200,20000)==0);
    assert(ep_bt_switch_state(1,0,1,300,20000)==1);
    assert(ep_bt_switch_state(1,1,1,300,20000)==2);
    assert(ep_bt_switch_state(0,0,1,20001,20000)==2);
    assert(ep_discovery_idle(1,1,0,0,0,0,4,4));
    assert(!ep_discovery_idle(1,1,1,0,0,0,4,4));
    assert(!ep_discovery_idle(1,1,0,1,0,0,4,4));
    assert(!ep_discovery_idle(1,1,0,0,1,0,4,4));
    assert(!ep_discovery_idle(1,1,0,0,0,1,4,4));
    assert(!ep_discovery_idle(1,1,0,0,0,0,4,5));
    assert(!ep_discovery_idle(0,1,0,0,0,0,4,4));
    assert(!ep_discovery_idle(1,0,0,0,0,0,4,4));
    { uint8_t token[MRF_BYTES]={ 'M','R','F','1',1,2,3,4,5,6,7,8 };
      assert(mrf_valid(token,sizeof token)); assert(!mrf_valid(token,sizeof token-1)); token[0]='X'; assert(!mrf_valid(token,sizeof token)); }
    assert(!mrf_due(9,0)); assert(mrf_due(MRF_POLL_MS,0));
    assert(mrf_due(MRF_POLL_MS-1,UINT32_MAX)); /* wrap */
}
static void hex(const uint8_t d[32], char out[65]) {
    const char digits[]="0123456789abcdef"; unsigned i;
    for(i=0;i<32;i++) { out[2*i]=digits[d[i]>>4]; out[2*i+1]=digits[d[i]&15]; } out[64]=0;
}
static void vector(const uint8_t *p, unsigned n, unsigned chunk, const char *want) {
    MusicSha256 s; uint8_t d[32]; char got[65]; unsigned i=0;
    assert(msh_begin(&s,n));
    while(i<n) { unsigned k=n-i<chunk?n-i:chunk; assert(msh_update(&s,p+i,k)); i+=k; }
    assert(msh_finish(&s,1,d)); hex(d,got); assert(!strcmp(got,want)); assert(!msh_finish(&s,1,d));
}
static void test_sha(void) {
    MusicSha256 s; uint8_t digest[32], a[1000]; char got[65]; unsigned i;
    vector((const uint8_t *)"",0,1,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    vector((const uint8_t *)"abc",3,1,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    vector((const uint8_t *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",56,7,"248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    memset(a,'a',sizeof a); assert(msh_begin(&s,1000000));
    for(i=0;i<1000;i++) assert(msh_update(&s,a,sizeof a));
    assert(msh_finish(&s,1,digest)); hex(digest,got); assert(!strcmp(got,"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
    assert(msh_begin(&s,3) && msh_update(&s,a,2)); assert(!msh_finish(&s,1,digest));
    assert(msh_begin(&s,3) && !msh_update(&s,a,4)); assert(!msh_finish(&s,1,digest));
    assert(msh_begin(&s,3) && msh_update(&s,a,3)); assert(!msh_finish(&s,0,digest));
    assert(msh_begin(&s,3) && msh_update(&s,a,3)); msh_abort(&s); assert(!msh_finish(&s,1,digest));
    assert(!msh_begin(&s,MSH_MAX_BYTES+1u));
}
int main(void) { test_discovery(); test_sha(); puts("music_sync_test: ok"); return 0; }
