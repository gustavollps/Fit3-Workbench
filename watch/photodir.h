#ifndef FIT3_PHOTODIR_H
#define FIT3_PHOTODIR_H
/* The Photo app's data folder (docs/band-storage.md "App data folders"): owned by the Photo app, built on the generic root of watch/appdata.h.
   Every Photo file path (picture ring photo<N>.bin, photost.bin, photocfg.bin) is PHOTO_DIR "/<name>". */
#include "appdata.h"
#define PHOTO_DIR APPDATA_DIR "/photo"
#endif
