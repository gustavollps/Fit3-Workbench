#include <assert.h>
#include <stdint.h>
#include "../wa_handoff.h"
int main(void) {
    WaHandoff m={0}; uint32_t g=99,s=99;
    uint32_t cap[2]={0,0};
    assert(!wa_handoff_signature(cap)); cap[0]=WA_CAP_MAGIC;
    assert(!wa_handoff_signature(cap)); cap[1]=WA_CAP_CHECK;
    assert(wa_handoff_signature(cap)); cap[1]^=1; assert(!wa_handoff_signature(cap));
    assert(!wa_handoff_target(0x4b33,0x2600)); /* stock instructions */
    assert(wa_handoff_target(0xf1cf,0xfc05)==0x2c3a1000u);
    assert(wa_handoff_target(0xf1ce,0xff57)==0x2c3a06a4u); /* combined package hook */
    assert(!wa_handoff_target(0xf000,0xd000)); /* outside loader */
    assert(!wa_handoff_take(&m,0,&g,&s));
    wa_handoff_put(&m,0xabcdef01u,42,100);
    assert(wa_handoff_take(&m,101,&g,&s) && g==0xabcdef01u && s==42);
    assert(!wa_handoff_take(&m,101,&g,&s));
    wa_handoff_put(&m,1,2,100);
    assert(!wa_handoff_take(&m,10101,&g,&s) && !m.magic);
    wa_handoff_put(&m,7,8,UINT32_MAX-10u);
    assert(wa_handoff_take(&m,5,&g,&s) && g==7 && s==8);
    wa_handoff_put(&m,1,2,0); m.magic^=1;
    assert(!wa_handoff_take(&m,0,&g,&s) && m.magic==(WA_HANDOFF_MAGIC^1u));
    return 0;
}
