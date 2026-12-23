#include <assert.h>
#include <stdio.h>
#include <string.h>
/* watch/appdata.h on the host: the folder constants, the guards and appdata_ensure over a model of fs_opendir/fs_closedir/mkdir_p. */
static int exists, open_handles, opens, closes, mk_calls, mk_ret, mk_makes = 1, guard_ok = 1; static char mk_path[64];
static int m_open(const char *p) { (void)p; ++opens; if (!exists) return -2; ++open_handles; return 7; }
static int m_close(int h) { assert(h == 7 && open_handles > 0); --open_handles; ++closes; return 0; }
static int m_mkdir(const char *p) { ++mk_calls; strcpy(mk_path, p); if (mk_makes) exists = 1; return mk_ret; }
#define AD_OPENDIR(p) m_open(p)
#define AD_CLOSEDIR(h) m_close(h)
#define AD_MKDIR_P(p) m_mkdir(p)
#define AD_GUARD() guard_ok
#include "../appdata.h"
#define TEST_DIR APPDATA_DIR "/music"   /* any app folder; appdata.h itself names none */
#include "../musicdir.h"
#include "../ntfydir.h"
#include "../mapdir.h"
#include "../photodir.h"
#include "../whatsappdir.h"
#include "../tododir.h"

static unsigned int words_ok(unsigned int a) {
    switch (a) {
    case APPDATA_MKDIR_ADDR: return 0x4b24b5f0u; case APPDATA_MKDIR_ADDR + 4u: return 0x681bb0a3u;
    case APPDATA_OPENDIR_ADDR: return 0x47f3e92du; case APPDATA_OPENDIR_ADDR + 4u: return 0xf7ff4607u;
    case APPDATA_CLOSEDIR_ADDR: return 0xe92d23b4u; case APPDATA_CLOSEDIR_ADDR + 4u: return 0xfb9043f7u;
    default: return 0;
    }
}
static unsigned int bad_at;
static unsigned int words_one_bad(unsigned int a) { return a == bad_at ? 0u : words_ok(a); }
static void reset(int ex) { exists = ex; open_handles = opens = closes = mk_calls = mk_ret = 0; mk_makes = 1; guard_ok = 1; mk_path[0] = 0; }

int main(void) {
    static const unsigned int addrs[] = {APPDATA_MKDIR_ADDR, APPDATA_MKDIR_ADDR + 4u, APPDATA_OPENDIR_ADDR, APPDATA_OPENDIR_ADDR + 4u, APPDATA_CLOSEDIR_ADDR, APPDATA_CLOSEDIR_ADDR + 4u};
    unsigned i;
    assert(!strcmp(APPDATA_DIR, "/user/appdata") && !strcmp(TEST_DIR, "/user/appdata/music"));
    /* guards: every word matters; the mkdir_p-only guard ignores fs_opendir/fs_closedir */
    assert(appdata_guard(words_ok) && appdata_mk_guard(words_ok));
    for (i = 0; i < sizeof addrs / sizeof addrs[0]; ++i) { bad_at = addrs[i]; assert(!appdata_guard(words_one_bad)); assert(appdata_mk_guard(words_one_bad) == (i >= 2)); }
    /* the folder exists: one open and close, no mkdir_p */
    reset(1); assert(appdata_ensure(TEST_DIR) == APPDATA_EXISTS && mk_calls == 0 && opens == 1 && closes == 1 && open_handles == 0);
    /* missing: mkdir_p of exactly that path, then confirmed by a second open */
    reset(0); assert(appdata_ensure(TEST_DIR) == APPDATA_CREATED && mk_calls == 1 && !strcmp(mk_path, "/user/appdata/music") && opens == 2 && closes == 1 && open_handles == 0);
    /* a second call after creating it: no mkdir_p */
    mk_calls = 0; assert(appdata_ensure(TEST_DIR) == APPDATA_EXISTS && mk_calls == 0);
    /* mkdir_p that does not create it (whatever it returns): APPDATA_MK_FAIL, nothing left open */
    reset(0); mk_makes = 0; mk_ret = -5; assert(appdata_ensure(TEST_DIR) == APPDATA_MK_FAIL && mk_calls == 1 && open_handles == 0 && closes == 0);
    /* a failing guard calls nothing */
    reset(0); guard_ok = 0; assert(appdata_ensure(TEST_DIR) == APPDATA_NO_GUARD && opens == 0 && mk_calls == 0);
    /* every app folder and its longest file path stay within the Storage manager's STM_PATH_MAX (59, watch/stmfile.h) */
    assert(!strcmp(MUSIC_DIR, "/user/appdata/music") && !strcmp(NTFY_DIR, "/user/appdata/ntfy") && !strcmp(MAP_DIR, "/user/appdata/map"));
    assert(!strcmp(PHOTO_DIR, "/user/appdata/photo") && !strcmp(WHATSAPP_DIR, "/user/appdata/whatsapp") && !strcmp(TODO_DIR, "/user/appdata/todo"));
    assert(strlen(MAP_DIR "/maproutest.bin") <= 59u && strlen(WHATSAPP_DIR "/waphotost.bin") <= 59u && strlen(PHOTO_DIR "/photocfg.bin") <= 59u && strlen(TODO_DIR "/todo.dat") <= 59u);
    puts("appdata: guards and ensure passed");
    return 0;
}
