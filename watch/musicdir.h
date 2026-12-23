#ifndef FIT3_MUSICDIR_H
#define FIT3_MUSICDIR_H
/* The Music app's data folder (docs/band-storage.md "App data folders"): owned by Music, built on the generic root of watch/appdata.h.
   Every Music file path (tracks, addr.txt, idx/lists/refresh/hash/log, move.bin) is MUSIC_DIR "/<name>". */
#include "appdata.h"
#define MUSIC_DIR APPDATA_DIR "/music"
#endif
