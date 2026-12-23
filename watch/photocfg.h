/* Photo app settings kept on the band (docs/photo-app.md, Files table): the last timer choice and the last size choice, so they
   survive closing the app. Freestanding, host-tested (watch/tests/photocfg_test.c).

   PHOTO_DIR (watch/photodir.h) "/photocfg.bin", PC_BYTES (8): "PHC1", u8 timer index (0..timers-1, camremote.h CR_TIMERS), u8 size choice (0..3: Auto, Small,
   Normal, Large), 2 zero bytes. Rewritten whole when either choice changes; an invalid or absent file leaves the defaults. */
#ifndef FIT3_PHOTOCFG_H
#define FIT3_PHOTOCFG_H
#include "photodir.h"
#define PC_BYTES 8u
#define PC_PATH PHOTO_DIR "/photocfg.bin"
#define PC_RES_CHOICES 4u
static __attribute__((unused)) void pc_encode(unsigned char *b, unsigned timer, unsigned res) {
    b[0] = 'P'; b[1] = 'H'; b[2] = 'C'; b[3] = '1'; b[4] = (unsigned char)timer; b[5] = (unsigned char)res; b[6] = b[7] = 0;
}
/* 1 and the two values when the file is valid for `timers` timer choices, else 0 and the outputs untouched. */
static __attribute__((unused)) int pc_parse(const unsigned char *b, unsigned n, unsigned timers, unsigned *timer, unsigned *res) {
    if (n != PC_BYTES || b[0] != 'P' || b[1] != 'H' || b[2] != 'C' || b[3] != '1' || b[4] >= timers || b[5] >= PC_RES_CHOICES) return 0;
    *timer = b[4]; *res = b[5];
    return 1;
}
#endif
