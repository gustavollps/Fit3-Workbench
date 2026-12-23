/* Host test of ntfycache.h: round trip, lookup by time and title, oldest replaced, in-place replacement, history order, paths. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ntfycache.h"

static void put(NcIndex *x, unsigned t) { nc_commit(x, nc_target(x, t, 0, 7), t, 0, 7, 100 + t); }
static int at(const NcIndex *x, unsigned t) { return nc_find(x, t, 0, 7); }

int main(void) {
    NcIndex x, y; unsigned char raw[NC_BYTES] = {0}; unsigned i; char p[32];
    assert(!nc_parse(&x, raw, 0) && nc_count(&x) == 0 && nc_find(&x, 1, 0, 0) == -1 && !nc_top(&x));
    for (i = 0; i < 8; i++) put(&x, 100 + i);                       /* five slots: the three oldest are replaced */
    assert(nc_count(&x) == NC_SLOTS && at(&x, 102) == -1 && at(&x, 103) >= 0 && at(&x, 107) >= 0);
    assert(nc_find(&x, 105, 1, 7) == -1 && nc_find(&x, 105, 0, 8) == -1 && nc_find(&x, 0, 0, 0) == -1);
    { int s = at(&x, 104); assert(nc_target(&x, 104, 0, 7) == (unsigned)s); put(&x, 104); assert(at(&x, 104) == s && nc_count(&x) == NC_SLOTS && x.e[s][NC_RANK] == nc_top(&x)); }
    { int s = at(&x, 103); assert(nc_promote(&x, (unsigned)s) && x.e[s][NC_RANK] == nc_top(&x) && !nc_promote(&x, (unsigned)s) && !nc_promote(&x, NC_SLOTS)); }
    nc_encode(&x, raw); assert(nc_parse(&y, raw, NC_BYTES) && !memcmp(&x, &y, sizeof x));
    raw[3] = '2'; assert(!nc_parse(&y, raw, NC_BYTES) && nc_count(&y) == 0);
    nc_encode(&x, raw); assert(!nc_parse(&y, raw, NC_BYTES - 1u));
    { int s = at(&x, 105); nc_clear(&x, (unsigned)s); assert(at(&x, 105) == -1 && !nc_used(&x, s) && nc_target(&x, 999, 0, 7) == (unsigned)s); }
    {   /* history walk, newest first */
        int c = nc_newest(&x), n = 1;
        assert(c == at(&x, 103) && nc_newer(&x, c) == -1 && nc_older(&x, c) >= 0 && nc_older(&x, 99) == -1 && nc_newer(&x, -1) == -1);
        while ((c = nc_older(&x, c)) >= 0) { n++; assert(nc_newer(&x, c) >= 0); }
        assert(n == (int)nc_count(&x));
    }
    nc_path(p, 0); assert(!strcmp(p, "/user/appdata/ntfy/c0.bin")); nc_path(p, NC_SLOTS - 1u); assert(!strcmp(p, "/user/appdata/ntfy/c4.bin"));
    puts("ntfy cache: PASS");
    return 0;
}
