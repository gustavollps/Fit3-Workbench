/* tile_loader.c: the translation unit watch/build_tile_package.py compiles: the checked Hub overlay, the tile glue (tile_host.c) and the ring wrappers (tile_wrap.c).
   With --music-native (MUSIC_NATIVE) also the optional stock Music controller hooks (music_native.c); the default package does not contain them. */
#include "project_hub.c"
#include "tile_host.c"
#include "tile_wrap.c"
#include "tile_capability.c"
#ifdef MUSIC_NATIVE
#include "music_native.c"
#endif

#ifdef WA_NATIVE
#include "wa_native.c"
#endif
