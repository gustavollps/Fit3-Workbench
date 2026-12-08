#include <assert.h>
#include <stdio.h>
#include "../control.h"
int main(void) {
    HcState s; hc_u8 out[6], ack[8]={1,0x81,1,1,1,0,0,0};
    hc_init(&s); assert(s.state[0]==255);
    assert(!hc_begin(&s,0,HC_SET,1,0,out));
    assert(!hc_begin(&s,1,HC_GET,1,0,out));
    assert(hc_begin(&s,1,HC_SET,1,0,out));
    assert(out[0]==1 && out[1]==1 && out[2]==1 && out[3]==1 && out[4]==1 && out[5]==0);
    assert(s.state[0]==255); assert(!hc_begin(&s,1,HC_SET,0,0,out));
    assert(!hc_receive(&s,ack,7)); ack[4]=2; assert(!hc_receive(&s,ack,8));
    ack[4]=1; ack[7]=1; assert(!hc_receive(&s,ack,8)); ack[7]=0;
    ack[3]=255; assert(!hc_receive(&s,ack,8)); ack[3]=1;
    assert(hc_receive(&s,ack,8)); assert(s.state[0]==1 && s.status==HC_OK);
    assert(!hc_receive(&s,ack,8));
    s.next_id=65535; assert(hc_begin(&s,1,HC_SET,0,0xfffffff0u,out));
    assert(out[4]==255 && out[5]==255 && s.next_id==0);
    assert(!hc_tick(&s,0xfffffff0u+HC_TIMEOUT_MS-1u)); assert(hc_tick(&s,0xfffffff0u+HC_TIMEOUT_MS));
    assert(s.state[0]==255 && s.status==HC_TIMEOUT);
    assert(!hc_begin(&s,2,HC_GET,0,0,out) && s.status==HC_UNAVAILABLE);
    hc_init(&s); /* Simulate a new authorized transport session. */
    assert(hc_begin(&s,2,HC_GET,0,0,out)); hc_unavailable(&s);
    assert(!s.pending && s.status==HC_UNAVAILABLE && s.state[1]==255);
    assert(hc_begin(&s,2,HC_GET,0,0,out));
    ack[1]=0x82; ack[2]=2; ack[3]=255; ack[4]=2; ack[5]=0; ack[6]=3;
    ack[3]=0; assert(!hc_receive(&s,ack,8)); ack[3]=255;
    assert(hc_receive(&s,ack,8) && s.state[1]==255 && s.status==HC_BACKEND);
    assert(hc_begin(&s,1,HC_SET,1,0,out));
    ack[1]=0x81; ack[2]=1; ack[3]=0; ack[4]=3; ack[6]=0;
    assert(hc_receive(&s,ack,8));
    assert(s.state[0]==0 && s.status==HC_BACKEND);
    hc_init(&s);
    assert(!hc_begin(&s,1,HC_TRIGGER,1,0,out));
    assert(hc_begin(&s,5,HC_TRIGGER,0,0,out));
    assert(out[1]==3 && out[2]==5 && out[3]==0);
    ack[1]=0x83; ack[2]=5; ack[3]=255; ack[4]=1; ack[6]=HC_ACCEPTED;
    ack[3]=1; assert(!hc_receive(&s,ack,8)); ack[3]=255;
    ack[6]=HC_OK; assert(!hc_receive(&s,ack,8)); ack[6]=HC_ACCEPTED;
    ack[4]=2; assert(!hc_receive(&s,ack,8)); ack[4]=1;
    assert(hc_receive(&s,ack,8));
    assert(!s.pending && s.status==HC_ACCEPTED && s.state[4]==255);
    assert(!hc_receive(&s,ack,8)); /* Duplicate accepted ACK has no effect. */
    assert(hc_begin(&s,5,HC_TRIGGER,0,1,out));
    assert(!hc_receive(&s,ack,8)); /* Previous ACK cannot accept new trigger. */
    assert(hc_tick(&s,1+HC_TIMEOUT_MS));
    assert(s.status==HC_TIMEOUT && s.state[4]==255);
    assert(!hc_tick(&s,2+HC_TIMEOUT_MS)); /* No retry or new request. */
    assert(!s.pending && s.next_id==3);
    assert(hc_begin(&s,1,HC_GET,0,0,out));
    ack[1]=0x82; ack[2]=1; ack[4]=3;
    assert(!hc_receive(&s,ack,8)); /* ACCEPTED is exclusive to triggers. */
    hc_unavailable(&s);
    assert(hc_begin(&s,1,HC_SET,1,0,out));
    ack[1]=0x81; ack[4]=4;
    assert(!hc_receive(&s,ack,8));
    hc_unavailable(&s);
    hc_init(&s);
    assert(HC_DEVICE_COUNT==7 && s.state[5]==255 && s.state[6]==255);
    /* ALL OFF: logical ID 8, TRIGGER only, longer timeout, accepted leaves every state unknown. */
    assert(!hc_begin(&s,8,HC_SET,0,0,out) && !hc_begin(&s,8,HC_GET,0,0,out) && !hc_begin(&s,9,HC_TRIGGER,0,0,out));
    assert(!hc_begin(&s,8,HC_TRIGGER,1,0,out));
    assert(hc_begin(&s,8,HC_TRIGGER,0,0,out) && out[1]==3 && out[2]==8 && out[3]==0);
    assert(!hc_tick(&s,HC_TIMEOUT_MS) && !hc_tick(&s,HC_ALL_OFF_TIMEOUT_MS-1u));
    assert(hc_tick(&s,HC_ALL_OFF_TIMEOUT_MS) && s.status==HC_TIMEOUT && !s.pending);
    { unsigned k; for (k=0; k<HC_DEVICE_COUNT; ++k) assert(s.state[k]==255); }
    assert(hc_begin(&s,8,HC_TRIGGER,0,0,out));
    { hc_u8 all[8]={1,0x83,8,255,0,0,HC_ACCEPTED,0}; all[4]=out[4]; all[5]=out[5];
      all[6]=HC_OK; all[3]=0; assert(!hc_receive(&s,all,8)); all[6]=HC_ACCEPTED; all[3]=255;
      all[2]=7; assert(!hc_receive(&s,all,8)); all[2]=8;
      assert(hc_receive(&s,all,8) && s.status==HC_ACCEPTED && !s.pending); }
    assert(hc_begin(&s,8,HC_TRIGGER,0,0,out)); hc_unavailable(&s);
    assert(!s.pending && s.status==HC_UNAVAILABLE);
    hc_init(&s);
    assert(hc_begin(&s,6,HC_TRIGGER,0,0,out));
    assert(out[2]==6 && out[4]==1);
    ack[1]=0x83; ack[2]=6; ack[3]=255; ack[4]=1; ack[6]=HC_ACCEPTED;
    assert(hc_receive(&s,ack,8) && s.state[5]==255);
    assert(hc_begin(&s,7,HC_TRIGGER,0,1,out));
    assert(out[2]==7 && out[4]==2);
    assert(!hc_receive(&s,ack,8)); /* Bedroom ACK cannot accept Office. */
    ack[2]=7; ack[4]=2;
    assert(hc_receive(&s,ack,8) && s.status==HC_ACCEPTED && s.state[6]==255);
    assert(!hc_receive(&s,ack,8));
    assert(hc_begin(&s,7,HC_TRIGGER,0,2,out));
    assert(hc_tick(&s,2+HC_TIMEOUT_MS) && s.state[6]==255);
    hc_init(&s); assert(hc_begin(&s,8,HC_TRIGGER,0,0,out)); hc_sent(&s); assert(!s.pending && s.status==HC_SENT && !hc_tick(&s,99999u));
    puts("watch control tests passed"); return 0;
}
