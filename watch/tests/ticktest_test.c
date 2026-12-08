#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ticktest.h"
/* The ring/text logic of the Tick test log. Everything here is host arithmetic: no value is a band reading. */
static void hms(hc_u32 ms, const char *want) { char b[24]; tt_hms(b, ms); if (strcmp(b, want)) { printf("hms(%u)=%s want %s\n", ms, b, want); assert(0); } }
int main(void) {
    static TtLog l, m; char b[16]; unsigned i;
    hms(0, "0:00:00"); hms(999, "0:00:00"); hms(1000, "0:00:01"); hms(61000, "0:01:01"); hms(3600000u, "1:00:00"); hms(1200000u, "0:20:00");
    hms(86399000u, "23:59:59"); hms(0xffffffffu, "1193:02:47");
    assert(tt_dec(b, 0) == 1 && !strcmp(b, "0")); tt_dec(b, 4294967295u); b[10] = 0; assert(!strcmp(b, "4294967295"));
    tt_init(&l); assert(tt_add(&l, 0, 1) == 1 && tt_add(&l, 10000, 0) == 2 && tt_add(&l, 4294967295u, 0) == 3);
    assert(l.lines == 3 && !strcmp(l.buf, "1 0 - app opened\n2 10000 -\n3 4294967295 -\n") && l.len == strlen(l.buf));
    /* reload: counter continues, content kept */
    tt_load(&m, l.buf, l.len); assert(m.lines == 3 && m.next == 4 && m.len == l.len && !memcmp(m.buf, l.buf, l.len));
    assert(tt_add(&m, 5, 1) == 4 && !strcmp(m.buf + l.len, "4 5 - app opened\n"));
    /* torn last line is dropped */
    tt_load(&m, "1 0 -\n2 10 -\n3 2", 17); assert(m.lines == 2 && m.next == 3 && !strcmp(m.buf, "1 0 -\n2 10 -\n"));
    /* empty / garbage */
    tt_load(&m, "", 0); assert(m.lines == 0 && m.next == 1 && m.len == 0);
    tt_load(&m, "zzz\nqqq\n", 8); assert(m.lines == 2 && m.next == 3);
    tt_load(&m, "99999999999 1 -\n", 16); assert(m.lines == 1 && m.next == 2);       /* absurd number: bounded, no overflow trap */
    /* bounded: 200 lines keep the newest 60 and a size under TT_BUF */
    tt_init(&l); for (i = 1; i <= 200; ++i) tt_add(&l, 4000000000u + i, i % 50 == 0);
    assert(l.lines == TT_MAX_LINES && l.len < TT_BUF && l.len == strlen(l.buf) && l.next == 201);
    assert(!strncmp(l.buf, "141 ", 4) && strstr(l.buf, "\n200 4000000200 - app opened\n"));
    { unsigned c = 0; for (i = 0; i < l.len; ++i) c += l.buf[i] == '\n'; assert(c == TT_MAX_LINES); }
    /* worst-case lines (all "app opened", 10-digit tick, 5-digit counter) still fit the byte bound */
    tt_init(&l); for (i = 0; i < 99990; ++i) tt_add(&l, 4294967295u, 1);
    assert(l.lines <= TT_MAX_LINES && l.len <= TT_BUF && l.len == strlen(l.buf));
    /* reload of a full file keeps 60 */
    tt_load(&m, l.buf, l.len); assert(m.lines == l.lines && m.next == l.next);
    /* the fault marker line of the Tick fault app: counter continues, longest form (10-digit counter and tick) fits TT_LINE_MAX */
    tt_load(&m, "1 0 -\n", 6); assert(tt_add(&m, 77, 2) == 2 && !strcmp(m.buf, "1 0 -\n2 77 - FAULT TRIGGERED\n"));
    tt_init(&l); l.next = 4294967295u; assert(tt_add(&l, 4294967295u, 2) == 4294967295u && !strcmp(l.buf, "4294967295 4294967295 - FAULT TRIGGERED\n") && l.len == 40);
    puts("ticktest ok"); return 0;
}
