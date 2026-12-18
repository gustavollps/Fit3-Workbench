#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../whatsapp_notices.h"

static void add(WaNotices *w, const char *pkg, unsigned seq) {
    hc_u8 r[NT_REC_SIZE]={0};
    r[NT_OFF_SEQ]=(hc_u8)seq; r[NT_OFF_SEQ+1]=(hc_u8)(seq>>8);
    memcpy(r+NT_OFF_PKG,pkg,strlen(pkg));
    memcpy(r+3,"abc",3); memcpy(r+0x128,"tag",3); memcpy(r+NT_OFF_TITLE,"Person",6);
    r[0x1b0]=0x78; r[0x1b1]=0x56; r[0x1b2]=0x34; r[0x1b3]=0x12;
    r[0x1b4]=0xef; r[0x1b5]=0xcd; r[0x1b6]=0xab; r[0x1b7]=0x90;
    wa_visit(w,r);
}
int main(void) {
    WaNotices w={0}; unsigned i; char cmd[50]; hc_u8 status[WA_STATUS_BYTES]={'P','S','T','1',7,0,9,10,1,0,0,0,2,0,0,0};
    assert(!wa_command(cmd,0,0,0,0) && !cmd[0]);
    assert(wa_command(cmd,0,1,1,2) && !strcmp(cmd,"WA PHOTO 1 00000001 00000002"));
    assert(wa_command(cmd,0xffffffffu,0xffffffffu,0,0) && !strcmp(cmd,"WA PHOTO 18446744073709551615 00000000 00000000"));
    assert(wa_command(cmd,418u,1854367736u,0,0) && !strcmp(cmd,"WA PHOTO 1797150697464 00000000 00000000"));
    assert(wa_status(status,sizeof status,1,2));
    assert(!wa_status(status,sizeof status-1,1,2));
    assert(!wa_status(status,sizeof status,1,3));
    status[6]=10; assert(!wa_status(status,sizeof status,1,2));
    add(&w,"com.whatsapp.evil",500); add(&w,"com.other",501); assert(w.count==0);
    for (i=1;i<=15;++i) add(&w,i%2 ? "com.whatsapp" : "com.whatsapp.w4b",i);
    assert(w.count==WA_MAX);
    for (i=0;i<WA_MAX;++i) assert(w.item[i].seq==15-i);
    assert(!strcmp(w.item[0].title,"Person"));
    assert(w.item[0].key_len==3 && w.item[0].key_hash==440920331u);
    assert(w.item[0].tag_len==3 && w.item[0].tag_hash==2516003219u);
    assert(w.item[0].time_lo==0x12345678u && w.item[0].time_hi==0x90abcdefu);
    add(&w,"com.whatsapp",15); assert(w.count==WA_MAX && w.item[0].seq==15 && w.item[1].seq==14);
    {
        const char *mixed="prefix 📷 café";
        hc_u8 long_ascii[45], unicode[90], truncated[4]={0xf0,0x9f,0x93,0xb7};
        memset(long_ascii,'A',sizeof long_ascii);
        assert(wa_text_prefix(long_ascii,sizeof long_ascii)==40);
        assert(wa_hash(long_ascii,wa_text_prefix(long_ascii,sizeof long_ascii))==0xd01a508du);
        for (i=0;i<39;i++) { unicode[i*2]=0xc3; unicode[i*2+1]=0xa9; }
        memcpy(unicode+78,"📷suffix",10);
        assert(wa_text_prefix(unicode,88)==82);
        assert(wa_hash(unicode,wa_text_prefix(unicode,88))==0xaa66835eu);
        assert(wa_hash((const hc_u8 *)mixed,wa_text_prefix((const hc_u8 *)mixed,(unsigned)strlen(mixed)))==0x6066a762u);
        assert(wa_text_prefix(truncated,3)==0 && wa_text_prefix(truncated,4)==4);
        { WaNotices im={0}; hc_u8 rec[NT_REC_SIZE]={0}; const char *photo="\xf0\x9f\x93\xb7 Photo", *plain="hello";
          assert(wa_has_camera((const hc_u8 *)photo,(unsigned)strlen(photo)) && !wa_has_camera((const hc_u8 *)plain,5) && !wa_has_camera(truncated,3));
          memcpy(rec+NT_OFF_PKG,"com.whatsapp",12); rec[NT_OFF_SEQ]=1; memcpy(rec+NT_OFF_TEXT,plain,5);
          im.images_only=1; wa_visit(&im,rec); assert(im.count==0);
          memcpy(rec+NT_OFF_TEXT,photo,strlen(photo)); wa_visit(&im,rec); assert(im.count==1);
          im.count=0; im.images_only=0; memcpy(rec+NT_OFF_TEXT,plain,5); memset(rec+NT_OFF_TEXT+5,0,16); wa_visit(&im,rec); assert(im.count==1); }
        /* The actual notification selection hashes only the prefix as well. */
        { WaNotices one={0}; hc_u8 rec[NT_REC_SIZE]={0};
          memcpy(rec+NT_OFF_PKG,"com.whatsapp",12); rec[NT_OFF_SEQ]=1;
          memcpy(rec+NT_OFF_TEXT,long_ascii,sizeof long_ascii); wa_visit(&one,rec);
          assert(one.count==1 && one.item[0].text_hash==0xd01a508du); }
    }
    puts("WhatsApp notice list: PASS");
    return 0;
}
