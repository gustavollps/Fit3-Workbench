#ifndef FIT3_TICKTEST_H
#define FIT3_TICKTEST_H
/* Tick test (app watch/tick_test.c, docs/tick-test.md): the log of the firmware clock lv_tick_get, host-tested (tests/ticktest_test.c).
   Pure text/ring logic, freestanding (no libc, no globals). The file /user/ticktest.txt holds the last TT_MAX_LINES lines, one per line:
       <n> <tick_ms> -                  a reading (every ~10 s while the app is open); "-" is the RTC column: no RTC is read, the project has no verified RTC call
       <n> <tick_ms> - FAULT TRIGGERED  written by the separate "Tick fault" app (watch/tick_fault.c) just before it deliberately faults the band (tt_add opened = 2)
       <n> <tick_ms> - app opened       written once each time the app is opened (the first reading after a reboot is the first "app opened" line after a tick that restarted)
   <n> counts lines for ever (it continues from the last line of the file found at open, so it survives closing the app and a reboot); tick_ms is the raw u32 value of lv_tick_get in decimal (no wrap handling,
   what is seen is what is written). At most ~1 KB is rewritten per line; the whole file always fits TT_BUF bytes. */
#include "control.h"

#define TT_MAX_LINES 60u
#ifndef TT_BUF
#define TT_BUF 2048u                                       /* armflag.h (longer lines) sets a larger buffer before including this file */
#endif
#define TT_LINE_MAX 40u

typedef struct { char buf[TT_BUF]; unsigned len, lines; hc_u32 next; } TtLog;

static __attribute__((unused)) unsigned tt_dec(char *b, hc_u32 v) {
    char t[11]; unsigned n = 0, i = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) b[i++] = t[--n];
    return i;
}
/* h:mm:ss of a millisecond value (h unbounded up to 1,193 h for a u32) */
static __attribute__((unused)) unsigned tt_hms(char *b, hc_u32 ms) {
    hc_u32 s = ms / 1000u; unsigned n = tt_dec(b, s / 3600u);
    b[n++] = ':'; b[n++] = (char)('0' + s / 60u % 60u / 10u); b[n++] = (char)('0' + s / 60u % 10u);
    b[n++] = ':'; b[n++] = (char)('0' + s % 60u / 10u); b[n++] = (char)('0' + s % 10u); b[n] = 0; return n;
}
static __attribute__((unused)) void tt_init(TtLog *l) { unsigned i; l->len = l->lines = 0; l->next = 1; for (i = 0; i < TT_BUF; ++i) l->buf[i] = 0; }
static void tt_drop_oldest(TtLog *l) {
    unsigned i = 0, k;
    while (i < l->len && l->buf[i] != '\n') ++i;
    if (i < l->len) ++i;
    for (k = 0; i + k < l->len; ++k) l->buf[k] = l->buf[i + k];
    for (i = k; i < l->len; ++i) l->buf[i] = 0;
    l->len = k; if (l->lines) l->lines--;
}
/* Load an existing file (as read, `n` bytes): keeps whole lines only, the newest TT_MAX_LINES of them, and continues the line counter after the last line. */
static __attribute__((unused)) void tt_adopt(TtLog *l, unsigned n) {      /* l->buf already holds n file bytes (the band reads straight into it: no second 2 KB buffer on the stack) */
    unsigned i; hc_u32 v = 0; int dig = 0;
    if (n > TT_BUF) n = TT_BUF;
    while (n && l->buf[n - 1] != '\n') --n;                 /* a torn last line is dropped */
    for (i = n; i < TT_BUF; ++i) l->buf[i] = 0;
    l->len = n; l->lines = 0; l->next = 1;
    for (i = 0; i < n; ++i) if (l->buf[i] == '\n') l->lines++;
    while (l->lines > TT_MAX_LINES) tt_drop_oldest(l);
    if (l->lines) {                                         /* number at the start of the last line */
        for (i = l->len - 1; i > 0 && l->buf[i - 1] != '\n'; --i) {}
        while (i < l->len && l->buf[i] >= '0' && l->buf[i] <= '9' && v < 429496729u) { v = v * 10u + (hc_u32)(l->buf[i] - '0'); ++i; dig = 1; }
        if (i < l->len && l->buf[i] >= '0' && l->buf[i] <= '9') dig = 0;       /* too long to be ours: count lines instead */
        l->next = dig ? v + 1u : l->lines + 1u;
    }
}
static __attribute__((unused)) void tt_load(TtLog *l, const char *d, unsigned n) {
    unsigned i;
    tt_init(l);
    if (n > TT_BUF) n = TT_BUF;
    for (i = 0; i < n; ++i) l->buf[i] = d[i];
    tt_adopt(l, n);
}
/* Append one line (opened: 0 reading, 1 " app opened", 2 " FAULT TRIGGERED"); the oldest lines go when the file would pass TT_MAX_LINES lines or TT_BUF bytes. Returns the new line's number. */
static __attribute__((unused)) hc_u32 tt_add(TtLog *l, hc_u32 tick_ms, int opened) {
    static const char tail[] = " app opened", ftail[] = " FAULT TRIGGERED"; const char *tp = opened == 2 ? ftail : tail; char t[TT_LINE_MAX]; unsigned n = 0, i; hc_u32 num = l->next;
    n += tt_dec(t + n, num); t[n++] = ' '; n += tt_dec(t + n, tick_ms); t[n++] = ' '; t[n++] = '-';
    if (opened) for (i = 0; tp[i]; ++i) t[n++] = tp[i];
    t[n++] = '\n';
    while (l->lines >= TT_MAX_LINES || l->len + n > TT_BUF) tt_drop_oldest(l);
    for (i = 0; i < n; ++i) l->buf[l->len + i] = t[i];
    l->len += n; l->lines++; l->next = num + 1u;
    return num;
}
#endif
