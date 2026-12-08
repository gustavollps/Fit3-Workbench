#include <assert.h>
#include <stdio.h>
#include "../home_layout.h"
int main(void) {
    unsigned char v[HOME_CELLS*2], encoded[HOME_LAYOUT_SIZE]={0};
    unsigned int badges[HOME_CELLS];
    home_default(v); assert(home_valid(v));
    v[16]=9; v[17]=8; assert(home_valid(v)); /* bathroom scene */
    v[18]=10; v[19]=8; assert(home_valid(v)); /* duplicate icon, unique command */
    encoded[52+4*8]=2; encoded[52+4*9]=7;
    home_badges(encoded,badges); assert(badges[8]==2 && badges[9]==7);
    encoded[52+4*9]=0x34; encoded[52+4*9+1]=0x12;
    home_badges(encoded,badges); assert(badges[9]==0x1234);
    v[18]=9; assert(!home_valid(v)); /* cannot fire the same scene twice */
    v[18]=10; v[19]=7; assert(!home_valid(v)); /* all-off icon belongs to command 8 */
    v[19]=8; v[16]=HOME_EMPTY; assert(!home_valid(v)); /* half-empty record */
    v[17]=HOME_EMPTY; assert(home_valid(v));
    v[18]=25; assert(!home_valid(v));
    puts("home layout tests passed"); return 0;
}
