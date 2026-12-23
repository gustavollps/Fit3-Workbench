/* Host test of watch/battlog.h: charge detection, the drop of the oldest sample, the span and the drain estimate, the graph columns and the file round trip. */
#include <stdio.h>
#include <string.h>
#include "../battlog.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static BlLog L;

static void test_discharge(void) {
    int a; uint32_t i;
    bl_clear(&L);
    CHECK(bl_add(&L, 100, 0, 1) == BL_EV_NONE && L.n == 1 && (L.pct[0] & BL_GAP));
    for (i = 0; i < 48; i++) CHECK(bl_add(&L, 99 - i / 4, 30, 0) == BL_EV_NONE);   /* 24 h, -12 % */
    CHECK(L.n == 49 && bl_span_min(&L, &a) == 48u * 30u && !a);
    CHECK(bl_rate_tenths_day(&L) == 120u);                                          /* 12.0 %/day */
    CHECK(bl_hours_left(&L) == 88u * 240u / 120u);                                  /* 88 % left at 12 %/day: 176 h */
    CHECK(bl_add(&L, 89, 30, 0) == BL_EV_NONE);                                     /* a 1-point rise is noise, not a charge */
    CHECK(!(L.flags & BL_F_CHARGING));
    CHECK(bl_add(&L, 110, 30, 0) == BL_EV_CHARGING && bl_pct(&L, L.n - 1) == 100);  /* clamped, and a charge */
}
static void test_charge(void) {
    bl_clear(&L);
    bl_add(&L, 60, 0, 0); bl_add(&L, 58, 30, 0); bl_add(&L, 57, 30, 0);
    CHECK(bl_add(&L, 70, 30, 0) == BL_EV_CHARGING && (L.flags & BL_F_CHARGING) && L.from == 57);
    CHECK(bl_rate_tenths_day(&L) == 0);                                             /* no estimate while charging */
    CHECK(bl_add(&L, 90, 30, 0) == BL_EV_NONE);
    CHECK(bl_add(&L, 91, 30, 0) == BL_EV_NONE && L.peak == 91);                     /* the slow top-up still counts as charging */
    CHECK(bl_add(&L, 91, 30, 0) == BL_EV_CHARGED);                                  /* no rise: ended at the last sample */
    CHECK(L.n == 2 && bl_pct(&L, 0) == 91 && bl_pct(&L, 1) == 91 && L.dt[1] == 30);
    CHECK(L.flags == BL_F_SEEN && L.from == 57 && L.to == 91);
    bl_add(&L, 90, 30, 0);
    CHECK(L.n == 3 && bl_span_min(&L, 0) == 60u);
}
static void test_gap_charge(void) {
    int a;
    bl_clear(&L);
    bl_add(&L, 20, 0, 0); bl_add(&L, 5, 30, 0);
    CHECK(bl_add(&L, 80, 0, 1) == BL_EV_CHARGING && (L.flags & BL_F_APPROX));     /* charged while the band was off */
    CHECK(bl_add(&L, 79, 30, 0) == BL_EV_CHARGED);
    CHECK(L.n == 2 && (L.pct[0] & BL_GAP) && bl_pct(&L, 0) == 80 && (L.flags & BL_F_APPROX) && (L.flags & BL_F_SEEN));
    bl_add(&L, 78, 30, 0); bl_add(&L, 77, 0, 1);                                    /* a restart later: the span is a lower bound */
    bl_span_min(&L, &a); CHECK(a);
}
static void test_full(void) {
    uint32_t i; int a;
    bl_clear(&L);
    for (i = 0; i < BL_MAX + 5u; i++) bl_add(&L, 100 - (i * 100u) / (BL_MAX + 10u), 30, 0);
    CHECK(L.n == BL_MAX && (L.flags & BL_F_CUT));
    CHECK(bl_pct(&L, 0) == 100 - (5u * 100u) / (BL_MAX + 10u));
    bl_span_min(&L, &a); CHECK(a);
}
static void test_columns(void) {
    uint8_t c[8]; uint32_t i;
    bl_clear(&L); bl_columns(&L, 8, c); for (i = 0; i < 8; i++) CHECK(c[i] == 0xff);
    bl_add(&L, 50, 0, 0); bl_columns(&L, 8, c); for (i = 0; i < 8; i++) CHECK(c[i] == 50);
    bl_add(&L, 40, 30, 0); bl_columns(&L, 8, c); CHECK(c[0] == 50 && c[6] == 50 && c[7] == 40);
    bl_add(&L, 30, 30, 0); bl_columns(&L, 8, c); CHECK(c[0] == 50 && c[3] == 40 && c[2] == 50 && c[7] == 30);
}
static void test_file(void) {
    static uint8_t b[BL_FILE_MAX]; static BlLog M; uint32_t i, len;
    bl_clear(&L);
    for (i = 0; i < 100; i++) bl_add(&L, 100 - i / 3, i ? 30 : 0, i == 50);
    bl_add(&L, 80, 30, 0);
    bl_header(&L, b); memcpy(b + BL_HDR_BYTES, L.pct, L.n); memcpy(b + BL_HDR_BYTES + L.n, L.dt, L.n); len = BL_HDR_BYTES + 2u * L.n;
    CHECK(bl_parse(&M, b, len) && M.n == L.n && M.flags == L.flags && M.from == L.from && M.peak == L.peak && !memcmp(M.pct, L.pct, L.n) && !memcmp(M.dt, L.dt, L.n));
    CHECK(!bl_parse(&M, b, len - 1) && M.n == 0);                                   /* truncated */
    b[BL_HDR_BYTES + 3] ^= 1; CHECK(!bl_parse(&M, b, len) && M.n == 0); b[BL_HDR_BYTES + 3] ^= 1;   /* checksum */
    b[0] ^= 1; CHECK(!bl_parse(&M, b, len)); b[0] ^= 1;                             /* magic */
    CHECK(bl_parse(&M, b, len));
    CHECK(BL_FILE_MAX == 1296u);
}
int main(void) {
    test_discharge(); test_charge(); test_gap_charge(); test_full(); test_columns(); test_file();
    if (fails) { printf("battlog_test: %d failure(s)\n", fails); return 1; }
    printf("battlog_test: ok\n");
    return 0;
}
