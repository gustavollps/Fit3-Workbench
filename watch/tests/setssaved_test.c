#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../setssaved.h"
int main(void) {
    SvFile f, g; SvSet v = {"ignored", 4, 90, 45, 15, 30}; char n[SV_NAME], big[SV_NAME + 1]; int i;
    assert(sizeof(SvFile) == 12 + SV_MAX * (SV_NAME + 20));
    sv_clear(&f); f.crc = 7; assert(sv_ok(&f, 7) && !sv_ok(&f, 8));
    for (i = 0; i < SV_MAX; i++) { snprintf(n, sizeof n, "Set %d", i + 1); assert(sv_add(&f, &v) == i && !strcmp(f.set[i].name, n)); }
    assert(f.set[4].total == 4 && f.set[4].rest_s == 90 && f.set[4].work_s == 45 && f.set[4].side_rest_s == 15 && f.set[4].side_work_s == 30);
    g = f; assert(sv_add(&f, &v) == -1 && !memcmp(&f, &g, sizeof f));
    sv_delete(&f, 0); assert(f.count == 4 && !strcmp(f.set[0].name, "Set 2") && !f.set[4].name[0]);
    assert(sv_add(&f, &v) == 4 && !strcmp(f.set[4].name, "Set 6"));             /* "Set 5" is taken */
    sv_delete(&f, 4); assert(f.count == 4 && !strcmp(f.set[3].name, "Set 5"));
    sv_delete(&f, 9); assert(f.count == 4);
    assert(sv_rename(&f, 1, "Pernas\ne bra\xc3\xa7os", 16) && !strcmp(f.set[1].name, "Pernas e bra\xc3\xa7os") && f.set[1].total == 4);
    memset(big, 'x', sizeof big);
    assert(!sv_rename(&f, 1, "", 0) && !sv_rename(&f, 1, big, SV_NAME) && !sv_rename(&f, 4, "a", 1) && !strcmp(f.set[1].name, "Pernas e bra\xc3\xa7os"));
    assert(sv_rename(&f, 1, big, SV_NAME - 1) && strlen(f.set[1].name) == SV_NAME - 1 && sv_ok(&f, 7));
    f.set[1].name[SV_NAME - 1] = 'x'; assert(!sv_ok(&f, 7)); f.set[1].name[0] = 0; f.set[1].name[SV_NAME - 1] = 0; assert(!sv_ok(&f, 7));
    f = g; f.count = SV_MAX + 1; assert(!sv_ok(&f, 7)); f = g; f.magic++; assert(!sv_ok(&f, 7));
    puts("setssaved_test: ok"); return 0;
}
