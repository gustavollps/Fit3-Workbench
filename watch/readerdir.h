#ifndef FIT3_READERDIR_H
#define FIT3_READERDIR_H
/* The Reader app's data folder (docs/band-storage.md "App data folders"): owned by the Reader app, built on the generic root of watch/appdata.h.
   Every Reader file path (document files mNN.bin, chunks sSSCCC.bin, state.bin) is READER_DIR "/<name>"; formats: watch/readermeta.h. */
#include "appdata.h"
#define READER_DIR APPDATA_DIR "/reader"
#endif
