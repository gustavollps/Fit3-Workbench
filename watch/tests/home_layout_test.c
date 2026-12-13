#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../home_layout.h"
int main(void) {
    unsigned char v[HOME_CELLS*2], encoded[HOME_LAYOUT_SIZE]={0};
    unsigned int badges[HOME_CELLS];
    home_default(v); assert(home_valid(v));
    v[16]=9; v[17]=8; assert(home_valid(v)); /* bathroom scene */
    v[18]=10; v[19]=8; assert(home_valid(v)); /* duplicate icon, unique command */
    home_legacy_badges(v,badges); assert(badges[8]==1 && badges[9]==2);
    encoded[52+4*8]=2; encoded[52+4*9]=7;
    home_badges(encoded,badges); assert(badges[8]==2 && badges[9]==7);
    encoded[52+4*9]=0x34; encoded[52+4*9+1]=0x12;
    home_badges(encoded,badges); assert(badges[9]==0x1234);
    v[18]=9; assert(!home_valid(v)); /* cannot fire the same scene twice */
    v[18]=10; v[19]=7; assert(home_valid(v)); /* additional all-off icon */
    v[15]=8; assert(!home_valid(v)); v[15]=7; /* command 8 keeps its original icon */
    v[19]=8; v[16]=HOME_EMPTY; assert(!home_valid(v)); /* half-empty record */
    v[17]=HOME_EMPTY; assert(home_valid(v));
    v[18]=25; assert(!home_valid(v));
    /* A custom device has two distinct command IDs and three bounded labels. */
    memset(encoded,0,sizeof encoded); home_default(encoded+4);
    encoded[4+16]=9; encoded[4+17]=HOME_GENERIC_ICON;
    encoded[HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE]=10;
    memcpy(encoded+HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE+1,"Pump",5);
    memcpy(encoded+HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE+25,"On",3);
    memcpy(encoded+HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE+49,"Off",4);
    assert(home_extra_valid(encoded)); assert(!home_legacy_valid(encoded+4));
    encoded[HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE]=1; assert(!home_extra_valid(encoded));
    encoded[HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE]=10;
    memset(encoded+HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE+1,'A',HOME_TEXT_SIZE);
    assert(!home_extra_valid(encoded));
    memcpy(encoded+HOME_EXTRA_OFFSET+8*HOME_EXTRA_SIZE+1,"Pump",5);
    memcpy(encoded+HOME_EXTRA_OFFSET+1,"Custom scene",13); assert(home_extra_valid(encoded));
    encoded[HOME_EXTRA_OFFSET]=11; assert(!home_extra_valid(encoded));
    puts("home layout tests passed"); return 0;
}
