#include <assert.h>
#include <string.h>
#include "../mapslots.h"
int main(void) {
    md_u8 b[MLS_BYTES], a[MLS_ACTIVE_BYTES]; MlSlot s[MLS_COUNT];
    memset(b,0,sizeof b); memcpy(b,"MSL1",4);
    assert(ml_crc((const md_u8 *)"123456789",9)==0xcbf43926u);
    assert(ml_manifest(b,sizeof b,s) && !s[0].name[0]);
    ml_put(b+4,0x12345678u); ml_put(b+8,1024); ml_put(b+12,0xabcdefu); memcpy(b+16,"Home",4);
    assert(ml_manifest(b,sizeof b,s) && s[0].crc==0x12345678u && s[0].size==1024 && s[0].refs_crc==0xabcdefu && !strcmp(s[0].name,"Home"));
    assert(!ml_manifest(b,sizeof b-1,s)); b[16]=1; assert(!ml_manifest(b,sizeof b,s)); b[16]='H';
    ml_put(b+8,512u*1024u); assert(ml_manifest(b,sizeof b,s));
    ml_put(b+8,512u*1024u+1u); assert(!ml_manifest(b,sizeof b,s));
    ml_active(a,3,0x12345678u); assert(!memcmp(a,"MAS1",4) && ml_u32(a+4)==3 && ml_u32(a+8)==0x12345678u);
    return 0;
}
