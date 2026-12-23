#ifndef FIT3_WHATSAPPDIR_H
#define FIT3_WHATSAPPDIR_H
/* The WhatsApp viewer's data folder (docs/band-storage.md "App data folders"): owned by the WhatsApp viewer, built on the generic root of watch/appdata.h.
   Every WhatsApp viewer file path (picture, status, cache slots, cache index) is WHATSAPP_DIR "/<name>"; noticedump.txt (shared with the Notice dump probe) and wa_filter.cfg stay in /user. */
#include "appdata.h"
#define WHATSAPP_DIR APPDATA_DIR "/whatsapp"
#endif
