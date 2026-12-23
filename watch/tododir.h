#ifndef FIT3_TODODIR_H
#define FIT3_TODODIR_H
/* The To-do app's data folder (docs/band-storage.md "App data folders"): owned by the To-do app, built on the generic root of watch/appdata.h.
   Every To-do file path (todo.dat, todo.sav) is TODO_DIR "/<name>". */
#include "appdata.h"
#define TODO_DIR APPDATA_DIR "/todo"
#endif
