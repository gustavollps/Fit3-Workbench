#include <assert.h>
#include <stdio.h>
#include "../btprobe.h"
int main(void) {
    BpLog l={0}; uint8_t a[]={1,2,3,4,5,6}, b[]={6,5,4,3,2,1}; unsigned i;
    assert(bp_allowed(BP_NEW,BP_CMD_REGISTER));
    assert(!bp_allowed(BP_NEW,BP_CMD_SCAN));
    assert(bp_allowed(BP_READY,BP_CMD_SCAN));
    assert(!bp_allowed(BP_READY,BP_CMD_REGISTER));
    assert(bp_allowed(BP_SCANNING,BP_CMD_CANCEL));
    assert(!bp_allowed(BP_SCANNING,BP_CMD_SCAN));
    for(i=BP_CANCELLING;i<=BP_FAILED;i++) {
        assert(!bp_allowed(i,BP_CMD_REGISTER)); assert(!bp_allowed(i,BP_CMD_SCAN)); assert(!bp_allowed(i,BP_CMD_CANCEL));
    }
    assert(bp_inquiry[0]==0x33 && bp_inquiry[1]==0x8b && bp_inquiry[2]==0x9e && bp_inquiry[3]==8 && bp_inquiry[4]==0);
    assert(BP_SCAN_MS==bp_inquiry[3]*1280u);
    bp_add(&l,0xfffffffeu,BP_REG,0,0,0,0);
    bp_add(&l,0xffffffffu,BP_FOUND,0x100a,a,0x7f,0);
    bp_add(&l,1,BP_FOUND,0x100a,a,0x80,1);
    bp_add(&l,2,BP_FOUND,0x100a,b,0xff,2);
    a[0]=99; assert(l.e[1].addr[0]==1);
    assert(l.e[1].ms==0xffffffffu && l.e[2].ms==1u && l.e[1].rssi==0x7f);
    assert(bp_count_devices(&l,0)==0 && bp_count_devices(&l,3)==1 && bp_count_devices(&l,4)==2);
    for(i=4;i<BP_EVENTS+3;i++) bp_add(&l,i,BP_COMPLETE,0,0,0,0);
    assert(bp_load(&l.count)==BP_EVENTS && bp_load(&l.dropped)==3);
    assert(bp_count_devices(&l,BP_EVENTS+1)==2 && l.e[1].addr[0]==1);
    { BpLog full={0};
      for(i=0;i<BP_EVENTS;i++) bp_add(&full,i,BP_FOUND,0,a,0,2);
      assert(bp_load(&full.count)==BP_EVENTS-BP_CONTROL_RESERVE);
      assert(bp_load(&full.dropped)==BP_CONTROL_RESERVE);
      bp_add(&full,50,BP_COMPLETE,0,0,0,0);
      assert(full.e[BP_EVENTS-BP_CONTROL_RESERVE].kind==BP_COMPLETE);
    }
    assert(l.e[3].format==2);
    { uint8_t eir[240]={3,8,'A','B',5,9,'T','e','s','t',0}; BpLog names={0};
      bp_add_eir(&names,1,BP_FOUND,0,a,0,2,eir);
      assert(names.e[0].name_type==9 && names.e[0].name_len==4 && names.e[0].name[0]=='T');
      eir[0]=240; bp_add_eir(&names,2,BP_FOUND,0,a,0,2,eir);
      assert(names.e[1].name_type==0 && names.e[1].name_len==0);
      eir[0]=3; eir[4]=0; bp_add_eir(&names,3,BP_FOUND,0,a,0,2,eir);
      assert(names.e[2].name_type==8 && names.e[2].name_len==2);
    }
    puts("btprobe tests passed"); return 0;
}
