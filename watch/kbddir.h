#ifndef FIT3_KBDDIR_H
#define FIT3_KBDDIR_H
/* The Keyboard app's data folder (docs/band-storage.md "App data folders"): owned by Keyboard, built on the generic root of watch/appdata.h.
   Its files: ptbr.dic and en.dic (the dictionaries, watch/kbd_dict.h KD_PATH / KD_PATH_EN) and lang.cfg (the language choice, kbd_app.c KB_LANG_PATH).
   /user/kbd.cfg (which app is the keyboard) stays at /user: the firmware reads it, not this app. */
#include "appdata.h"
#define KBD_DIR APPDATA_DIR "/kbd"
#endif
