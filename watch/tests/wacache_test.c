/* Host test of wacache.h: index file round trip and validation, lookup by time and title, replacement of the oldest,
   in-place replacement, history order by rank, a band stack kept together at the top in message order, paths. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../wacache.h"

static void put(WcIndex *x, unsigned t, unsigned grp) {
    wc_commit(x, wc_target(x, t, 0, 7), t, 0, 7, 100 + t, grp);
}
static int at(const WcIndex *x, unsigned t) { return wc_find(x, t, 0, 7); }

int main(void) {
    WcIndex x, y; unsigned char raw[WC_BYTES] = {0}; unsigned i;
    assert(!wc_parse(&x, raw, 0) && wc_count(&x) == 0 && wc_find(&x, 1, 0, 0) == -1 && wc_newest(&x) == -1 && wc_older(&x, -1) == -1);
    for (i = 0; i < 25; i++) put(&x, 100 + i, 0);                  /* single pictures: the five oldest are replaced */
    assert(wc_count(&x) == WC_SLOTS && at(&x, 104) == -1 && at(&x, 105) >= 0 && at(&x, 124) >= 0);
    assert(wc_find(&x, 105, 1, 7) == -1 && wc_find(&x, 105, 0, 8) == -1 && wc_find(&x, 0, 0, 0) == -1);   /* time and title both count */
    { int s = at(&x, 110); assert(wc_target(&x, 110, 0, 7) == (unsigned)s); put(&x, 110, 0); assert(at(&x, 110) == s && wc_newest(&x) == s && wc_count(&x) == WC_SLOTS); }   /* replaced in place, now the newest */
    wc_encode(&x, raw); assert(wc_parse(&y, raw, WC_BYTES) && !memcmp(&x, &y, sizeof x));
    raw[3] = '2'; assert(!wc_parse(&y, raw, WC_BYTES) && wc_count(&y) == 0);   /* an older index format is an empty cache */
    wc_encode(&x, raw); assert(!wc_parse(&y, raw, WC_BYTES - 1u));
    {   /* history walk: newest 110, then 124 .. 105 without 110 */
        int c = wc_newest(&x), n = 1;
        assert(c == at(&x, 110) && wc_newer(&x, c) == -1 && wc_older(&x, c) == at(&x, 124));
        while ((c = wc_older(&x, c)) >= 0) { n++; assert(wc_newer(&x, c) >= 0); }
        assert(n == 20 && wc_older(&x, at(&x, 105)) == -1 && wc_newer(&x, at(&x, 105)) == at(&x, 106) && wc_older(&x, 99) == -1 && wc_newer(&x, -1) == -1);
    }
    {   /* a band stack of three (id 9), opened at its last image and stepped back: the history shows 300, 200, 100 newest first */
        WcIndex z; memset(&z, 0, sizeof z);
        put(&z, 50, 0);
        put(&z, 300, 9); put(&z, 60, 0);                   /* another notification viewed in between */
        put(&z, 200, 9);
        assert(wc_newest(&z) == at(&z, 300) && wc_older(&z, at(&z, 300)) == at(&z, 200) && wc_older(&z, at(&z, 200)) == at(&z, 60));
        put(&z, 100, 9);
        assert(wc_newest(&z) == at(&z, 300) && wc_older(&z, at(&z, 300)) == at(&z, 200) && wc_older(&z, at(&z, 200)) == at(&z, 100));
        assert(wc_older(&z, at(&z, 100)) == at(&z, 60) && wc_older(&z, at(&z, 60)) == at(&z, 50) && wc_older(&z, at(&z, 50)) == -1);
        assert(!wc_promote(&z, (unsigned)at(&z, 200)));                 /* already on top in order: nothing to write */
        assert(wc_promote(&z, (unsigned)at(&z, 60)) && wc_newest(&z) == at(&z, 60) && wc_older(&z, at(&z, 60)) == at(&z, 300));   /* reopening a single picture */
        assert(wc_promote(&z, (unsigned)at(&z, 100)) && wc_newest(&z) == at(&z, 300) && wc_older(&z, at(&z, 100)) == at(&z, 60));   /* the stack comes back whole */
        assert(!wc_promote(&z, 99) && !wc_promote(&z, 19));
        wc_clear(&z, (unsigned)at(&z, 50)); assert(at(&z, 50) == -1 && wc_count(&z) == 4);
    }
    {   /* the oldest by rank is replaced, not a slot order */
        WcIndex z; memset(&z, 0, sizeof z);
        for (i = 0; i < WC_SLOTS; i++) put(&z, 1 + i, 0);
        wc_promote(&z, (unsigned)at(&z, 1));                             /* 1 reopened: 2 is now the oldest */
        put(&z, 99, 0); assert(at(&z, 2) == -1 && at(&z, 1) >= 0 && at(&z, 99) >= 0);
    }
    { char p[WC_PATH_LEN]; wc_path(p, 0); assert(!strcmp(p, "/user/appdata/whatsapp/wac0.bin")); wc_path(p, 19); assert(!strcmp(p, "/user/appdata/whatsapp/wac19.bin")); assert(strlen(p) + 1u == WC_PATH_LEN);
      wc_path(p, 7); assert(!strcmp(p, "/user/appdata/whatsapp/wac7.bin")); assert(strlen(WC_INDEX_PATH) <= 59u); }
    puts("wacache: PASS");
    return 0;
}
