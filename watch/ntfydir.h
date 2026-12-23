#ifndef FIT3_NTFYDIR_H
#define FIT3_NTFYDIR_H
/* The ntfy viewer's data folder (docs/band-storage.md "App data folders"): owned by the ntfy viewer, built on the generic root of watch/appdata.h.
   Every ntfy viewer file path (cache slots, cache index, picture, result) is NTFY_DIR "/<name>". */
#include "appdata.h"
#define NTFY_DIR APPDATA_DIR "/ntfy"
#endif
