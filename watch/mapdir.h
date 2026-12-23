#ifndef FIT3_MAPDIR_H
#define FIT3_MAPDIR_H
/* The Map app's data folder (docs/band-storage.md "App data folders"): owned by the Map app, built on the generic root of watch/appdata.h.
   Every Map file path (map slots, refs, slots index, active/multi markers, cfg/view/step/pos/gps, route and route status) is MAP_DIR "/<name>"; the probe log mapapp.txt stays in /user. */
#include "appdata.h"
#define MAP_DIR APPDATA_DIR "/map"
#endif
