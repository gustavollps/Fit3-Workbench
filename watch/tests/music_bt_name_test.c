#include <assert.h>
#include <string.h>
#include "../music_bt_name.h"
int main(void) {
 char out[40];
 const uint8_t valid[]={ 'C','a','f',0xc3,0xa9,0xf0,0x9f,0x8e,0xb5 };
 const uint8_t bad[]={ 'a',1,0xc0,0xaf,0xe2,0x82 };
 music_bt_name(out,sizeof out,valid,sizeof valid); assert(!memcmp(out,valid,sizeof valid) && !out[sizeof valid]);
 music_bt_name(out,sizeof out,bad,sizeof bad); assert(!strcmp(out,"a????"));
 music_bt_name(out,5,valid,sizeof valid); assert(!strcmp(out,"Caf"));
 return 0;
}
