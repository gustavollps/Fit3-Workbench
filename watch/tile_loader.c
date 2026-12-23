/* tile_loader.c: the translation unit watch/build_tile_package.py compiles: the checked Hub overlay, the tile glue (tile_host.c) and the ring wrappers (tile_wrap.c).
   With --reply-keyboard-hook (REPLY_HOOK) also the "Write reply" row with its keyboard window (reply_host.c).
   With --music-native (MUSIC_NATIVE) also the optional stock Music controller hooks (music_native.c); the default package does not contain them.
   With --call-name (CALL_NAME) also the phone-sent caller name on the ringing page (call_name.c). */
#include "project_hub.c"
#include "tile_host.c"
#include "tile_wrap.c"
#ifdef CALL_NAME
#include "call_name.c"
#endif
#include "tile_capability.c"
#ifdef REPLY_HOOK
#include "reply_host.c"
#endif
#ifdef MUSIC_NATIVE
#include "music_native.c"
#endif

#ifdef WA_NATIVE
#include "wa_native.c"
#endif
