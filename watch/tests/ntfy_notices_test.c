/* Host test of ntfy_notices.h: request wording within a BLE text frame, and the live list the companion writes. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ntfy_notices.h"

static unsigned build(hc_u8 *b, unsigned nonce, unsigned count, unsigned no_access) {
    unsigned i; memset(b,0,NY_LIVE_MAX+64u);
    memcpy(b,"NLV1",4); b[4]=(hc_u8)nonce; b[5]=(hc_u8)(nonce>>8); b[6]=(hc_u8)count; b[7]=(hc_u8)no_access;
    for (i=0;i<count;++i) { hc_u8 *r=b+8u+i*NY_ITEM_BYTES; r[0]=(hc_u8)(i+1); r[4]=0x9a; r[8]=0xef; r[9]=0xbe; r[12]=(hc_u8)(0x10+i); memcpy(r+16,"Job alpha",9); r[16+9]=(hc_u8)(i?'x':0x01); }
    return 8u+count*NY_ITEM_BYTES;
}
int main(void) {
    NyLive w; hc_u8 b[NY_LIVE_MAX+64u]; char cmd[64]; unsigned n;
    assert(!ny_command(cmd,0,0,0,0) && !cmd[0]);
    assert(ny_command(cmd,0,1,1,2) && !strcmp(cmd,"NTFY PHOTO 1 00000001 00000002"));
    assert(ny_command(cmd,418u,1854367736u,0xdeadbeefu,0x0badf00du) && !strcmp(cmd,"NTFY PHOTO 1797150697464 deadbeef 0badf00d"));
    assert(ny_command(cmd,0xffffffffu,0xffffffffu,0,0) && strlen(cmd)<=64u);   /* the longest possible time still fits BleCommands.TEXT_MAX */
    ny_list_command(cmd,0xa05bu); assert(!strcmp(cmd,"NTFY LIST a05b"));
    ny_list_command(cmd,0x1234fu); assert(!strcmp(cmd,"NTFY LIST 234f"));
    n=build(b,0xa05bu,3,0); memset(&w,0,sizeof w);
    assert(ny_live_parse(&w,b,n,0xa05bu) && w.count==3 && !w.no_access);
    assert(w.item[1].lo==2u && w.item[1].hi==0x9au && w.item[1].title_hash==0xbeefu && w.item[1].text_hash==0x11u);
    assert(!strcmp(w.item[1].label,"Job alphax") && !strcmp(w.item[0].label,"Job alpha?"));   /* a control byte shows as ? */
    assert(!ny_live_parse(&w,b,n,0xa05cu));                                /* another request's list */
    assert(!ny_live_parse(&w,b,n-1u,0xa05bu) && !ny_live_parse(&w,b,n+1u,0xa05bu) && !ny_live_parse(&w,b,7u,0xa05bu));
    b[0]='X'; assert(!ny_live_parse(&w,b,n,0xa05bu)); b[0]='N';
    n=build(b,1,NY_MAX,1); assert(ny_live_parse(&w,b,n,1) && w.count==NY_MAX && w.no_access);
    n=build(b,1,NY_MAX+1u,0); assert(!ny_live_parse(&w,b,n,1));            /* more than the list holds */
    n=build(b,7,0,0); assert(ny_live_parse(&w,b,n,7) && w.count==0);
    memset(b+8,'A',NY_LABEL); n=build(b,9,0,0); b[6]=1; memset(b+8+16,'A',NY_LABEL); n=8u+NY_ITEM_BYTES;
    assert(ny_live_parse(&w,b,n,9) && strlen(w.item[0].label)==NY_LABEL-1u);   /* an unterminated label is cut and terminated */
    puts("ntfy notice list: PASS");
    return 0;
}
