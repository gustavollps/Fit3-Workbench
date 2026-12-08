#include <stdio.h>
#include "../mapcfg.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main(void) {
    md_u8 b[15] = {'M','C','F','1', 30,0,45,0, 1,0,80,0, 1,0,0};
    md_u32 timeout=99, speed=99, mode=9, stride=9, enabled=9, n;
    CHECK(mc_parse(b,14,&timeout) && timeout==30);
    CHECK(mc_speed(b,14,&speed) && speed==45);
    CHECK(mc_offline(b,14,&mode,&stride) && mode==1 && stride==80);
    CHECK(mc_music_route_only(b,14,&enabled) && enabled==1);
    for(n=0;n<14;n++) {
        CHECK(!mc_parse(b,n,&timeout)); CHECK(!mc_speed(b,n,&speed));
        CHECK(!mc_offline(b,n,&mode,&stride)); CHECK(!mc_music_route_only(b,n,&enabled));
        CHECK(!mc_patch(b,n,0,60));
    }
    CHECK(!mc_parse(b,15,&timeout));
    b[4]=0; CHECK(mc_parse(b,14,&timeout) && timeout==0);
    b[4]=0x10; b[5]=0x0e; CHECK(mc_parse(b,14,&timeout) && timeout==3600);
    b[4]=0x11; CHECK(!mc_parse(b,14,&timeout) && timeout==3600);
    b[4]=30; b[5]=0; b[0]='X'; CHECK(!mc_parse(b,14,&timeout)); b[0]='M';
    b[6]=0; CHECK(!mc_speed(b,14,&speed) && speed==45);
    b[6]=0xb0; b[7]=4; CHECK(mc_speed(b,14,&speed) && speed==1200);
    b[6]=0xb1; CHECK(!mc_speed(b,14,&speed) && speed==1200);
    b[6]=45; b[7]=0; b[8]=2; CHECK(!mc_offline(b,14,&mode,&stride));
    b[8]=1; b[10]=19; CHECK(!mc_offline(b,14,&mode,&stride));
    b[10]=201; CHECK(!mc_offline(b,14,&mode,&stride)); b[10]=80;
    b[12]=0; CHECK(mc_music_route_only(b,14,&enabled) && enabled==0);
    b[12]=2; CHECK(!mc_music_route_only(b,14,&enabled)); b[12]=1;
    CHECK(mc_patch(b,14,0,120)); CHECK(b[4]==120 && b[6]==45 && b[8]==1 && b[10]==80 && b[12]==1);
    CHECK(mc_patch(b,14,1,0)); CHECK(b[4]==120 && b[6]==45 && b[10]==80 && b[12]==0);
    CHECK(!mc_patch(b,14,1,2) && !mc_patch(b,14,2,0));
    puts(fails ? "mapcfg_test FAILED" : "mapcfg_test passed"); return fails != 0;
}
