#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../spaceprobe.h"
/* Space probe logic on the host. All numbers here are made up (the stock nominal total 984 x 64 x 2048 B is from the code, not a band reading). */
static sp_u32 words[8][2];
static unsigned nwords, reads;
static sp_u32 rd(sp_u32 a) { unsigned i; reads++; for (i = 0; i < nwords; ++i) if (words[i][0] == a) return words[i][1]; return 0xdeadbeefu; }
static void stock(void) {
    static const sp_u32 w[6][2] = { { 0x2c29b790u, 0x4601bfa3u }, { 0x2c29b794u, 0xf7ff2000u }, { 0x2c29b858u, 0x20004601u }, { 0x2c29b85cu, 0xbf9ef7ffu },
                                    { 0x2c2a32d8u, 0xb570e7e5u }, { 0x2c2a32dcu, 0xf8d04604u } };   /* the AZA3 image words */
    memcpy(words, w, sizeof w); nwords = 6;
}
static const char *fmt_dec(sp_u64 v) { static char b[32]; sp_dec(b, b + sizeof b - 1, v); return b; }
static const char *fmt_mib(sp_u64 v) { static char b[48]; sp_mib(b, b + sizeof b - 1, v); return b; }
static const char *fmt_pct(sp_u64 u, sp_u64 t) { static char b[16]; sp_pct(b, b + sizeof b - 1, u, t); return b; }
static void dump(char l[SP_LINES][SP_LINE_MAX], unsigned n) { unsigned i; for (i = 0; i < n; ++i) printf("  |%s|\n", l[i]); }
static void fits(char l[SP_LINES][SP_LINE_MAX]) { unsigned i; for (i = 0; i < SP_LINES; ++i) assert(strlen(l[i]) <= 27u); }   /* TXT_MAX - 1 of ui.h */

int main(void) {
    static char l[SP_LINES][SP_LINE_MAX]; SpReport r; unsigned n, i; sp_u64 f, t;
    const sp_i64 nominal = 984LL * 64 * 2048;                         /* 128,974,848 */
    /* guard: the stock words pass; any single mismatch (including the other halfword of the unaligned pair) fails */
    stock(); assert(sp_guard(rd) == 1);
    for (i = 0; i < 6; ++i) {
        sp_u32 keep = words[i][1];
        words[i][1] ^= (i == 4) ? 0x00010000u : (i == 5) ? 0x00000001u : 0x00000100u; reads = 0;
        assert(sp_guard(rd) == 0); words[i][1] = keep;
    }
    words[4][1] = 0x0000e7e5u | 0xb5700000u; assert(sp_guard(rd) == 1);            /* the other halves are not part of the guard */
    words[4][1] = 0xb570ffffu; words[5][1] = 0xffff4604u; assert(sp_guard(rd) == 1);
    nwords = 0; assert(sp_guard(rd) == 0);                                           /* unrelated firmware: no word matches */
    /* decimal without division */
    assert(!strcmp(fmt_dec(0), "0") && !strcmp(fmt_dec(9), "9") && !strcmp(fmt_dec(10), "10") && !strcmp(fmt_dec(128974848u), "128974848"));
    assert(!strcmp(fmt_dec(0x7fffffffu), "2147483647") && !strcmp(fmt_dec(0x80000000u), "2147483648") && !strcmp(fmt_dec(0xffffffffu), "4294967295"));
    assert(!strcmp(fmt_dec(0x100000000ull), "4294967296") && !strcmp(fmt_dec(999999999999ull), "999999999999"));
    assert(!strcmp(fmt_dec(0x7fffffffffffffffull), "9223372036854775807") && !strcmp(fmt_dec(0xffffffffffffffffull), "18446744073709551615"));
    assert(!strcmp(fmt_dec(10000000000000000000ull), "10000000000000000000"));
    { char b[4]; sp_dec(b, b + 3, 123456u); assert(!strcmp(b, "123")); }          /* bounded */
    /* MiB with one truncated decimal */
    assert(!strcmp(fmt_mib(0), "0.0") && !strcmp(fmt_mib(1048575u), "0.9") && !strcmp(fmt_mib(1048576u), "1.0") && !strcmp(fmt_mib(1572864u), "1.5"));
    assert(!strcmp(fmt_mib((sp_u64)nominal), "123.0") && !strcmp(fmt_mib(61440000u), "58.5"));
    assert(!strcmp(fmt_mib(0x7fffffffu), "2047.9") && !strcmp(fmt_mib(0x80000000u), "2048.0") && !strcmp(fmt_mib(0xffffffffu), "4095.9") && !strcmp(fmt_mib(0x100000000ull), "4096.0"));
    /* percent in tenths, truncated, safe near 2^31 / 2^32 and beyond */
    assert(!strcmp(fmt_pct(0, 0), "-") && !strcmp(fmt_pct(0, 100), "0.0%") && !strcmp(fmt_pct(100, 100), "100.0%") && !strcmp(fmt_pct(1, 3), "33.3%"));
    assert(!strcmp(fmt_pct(200, 100), "100.0%"));                                    /* clamped */
    assert(!strcmp(fmt_pct(0x40000000u, 0x80000000u), "50.0%") && !strcmp(fmt_pct(0x7fffffffu, 0xffffffffu), "49.9%") && !strcmp(fmt_pct(0xffffffffu, 0x100000000ull), "99.9%"));
    assert(sp_permille(0xffffffffffffffffull, 0xffffffffffffffffull) == 1000u && sp_permille(1, 0x100000000ull) == 0u);
    /* normal 256 MB part: both devices, sum counts both */
    stock(); memset(&r, 0, sizeof r); r.guard = sp_guard(rd); r.has_user = 1;
    r.user.free = 61440000; r.user.total = nominal; r.nand.free = 20000000; r.nand.total = nominal;
    assert(sp_sum(&r, &f, &t) == 2 && f == 81440000u && t == 2u * (sp_u64)nominal);
    n = sp_lines(&r, l); dump(l, n); fits(l);
    assert(n == 12 && !strcmp(l[0], "part 256MB: /user + /nand"));
    assert(!strcmp(l[1], "/user free 61440000 B") && !strcmp(l[2], "/user total 128974848 B") && !strcmp(l[3], "58.5/123.0 MiB used 52.3%"));
    assert(!strcmp(l[4], "/nand free 20000000 B") && !strcmp(l[5], "/nand total 128974848 B") && !strcmp(l[6], "19.0/123.0 MiB used 84.4%"));
    assert(!strcmp(l[7], "sum of 2 devices") && !strcmp(l[8], "sum free 81440000 B") && !strcmp(l[9], "sum total 257949696 B") && !strcmp(l[10], "77.6/246.0 MiB used 68.4%") && !l[11][0]);
    /* -1 = no such mount: n/a, not counted */
    r.user.free = -1; r.user.total = -1;
    n = sp_lines(&r, l); dump(l, n); fits(l);
    assert(!strcmp(l[1], "/user free n/a") && !strcmp(l[2], "/user total n/a") && !strcmp(l[3], "/user MiB n/a"));
    assert(!strcmp(l[7], "sum of 1 device") && !strcmp(l[8], "sum free 20000000 B") && !strcmp(l[9], "sum total 128974848 B"));
    r.user.free = 5; r.user.total = -1; assert(sp_sum(&r, &f, &t) == 1 && f == 20000000u);   /* half valid does not count */
    r.nand.free = r.nand.total = -1; r.user.free = r.user.total = -1;
    n = sp_lines(&r, l); dump(l, n); assert(n == 8 && !strcmp(l[7], "sum of 0 devices") && !l[8][0] && !strcmp(l[6], "/nand MiB n/a"));
    /* zero: free 0 and total 0 (a full and an empty-sized device) */
    r.user.free = 0; r.user.total = nominal; r.nand.free = 0; r.nand.total = 0;
    n = sp_lines(&r, l); dump(l, n); fits(l);
    assert(!strcmp(l[1], "/user free 0 B") && !strcmp(l[3], "0.0/123.0 MiB used 100.0%") && !strcmp(l[6], "0.0/0.0 MiB used -") && !strcmp(l[7], "sum of 2 devices"));
    /* big values near 2^31 and 2^32 */
    r.user.free = 0x7fffffffLL; r.user.total = 0x80000000LL; r.nand.free = 0xffffffffLL; r.nand.total = 0x100000000LL;
    assert(sp_sum(&r, &f, &t) == 2 && f == 0x17ffffffeull && t == 0x180000000ull);
    n = sp_lines(&r, l); dump(l, n); fits(l);
    assert(!strcmp(l[1], "/user free 2147483647 B") && !strcmp(l[2], "/user total 2147483648 B") && !strcmp(l[3], "2047.9/2048.0 MiB used 0.0%"));
    assert(!strcmp(l[4], "/nand free 4294967295 B") && !strcmp(l[5], "/nand total 4294967296 B") && !strcmp(l[6], "4095.9/4096.0 MiB used 0.0%"));
    assert(!strcmp(l[8], "sum free 6442450942 B") && !strcmp(l[9], "sum total 6442450944 B") && !strcmp(l[10], "6143.9/6144.0 MiB used 0.0%"));
    /* free > total (should not happen): used clamps at 0 */
    r.user.free = 10; r.user.total = 5; n = sp_lines(&r, l); assert(!strcmp(l[3], "0.0/0.0 MiB used 0.0%"));
    /* single-device part: /user n/a (same device), only /nand counted */
    r.has_user = 0; r.user.free = r.user.total = -1; r.nand.free = 61440000; r.nand.total = 984LL * 64 * 2048;
    n = sp_lines(&r, l); dump(l, n); fits(l);
    assert(!strcmp(l[0], "part: single /nand device") && !strcmp(l[1], "/user n/a (same device)") && !l[2][0] && !l[3][0]);
    assert(!strcmp(l[7], "sum of 1 device") && !strcmp(l[8], "sum free 61440000 B") && !strcmp(l[9], "sum total 128974848 B") && !l[11][0]);
    /* single-device part but /user answers anyway: shown, never double counted */
    r.user.free = 61440000; r.user.total = nominal;
    n = sp_lines(&r, l); dump(l, n); fits(l);
    assert(!strcmp(l[1], "/user free 61440000 B") && !strcmp(l[7], "sum of 1 device") && !strcmp(l[9], "sum total 128974848 B") && !strcmp(l[11], "/user not counted"));
    /* an unexpected part byte is shown raw */
    r.has_user = 7; n = sp_lines(&r, l); assert(!strcmp(l[0], "part: unknown byte 7") && !strcmp(l[7], "sum of 2 devices"));
    /* guard mismatch: nothing but the refusal, whatever the other fields hold */
    stock(); words[2][1] = 0; r.guard = sp_guard(rd); assert(r.guard == 0);
    n = sp_lines(&r, l); dump(l, n);
    assert(n == 2 && !strcmp(l[0], "unsupported firmware") && !strcmp(l[1], "nothing called") && !l[2][0] && !l[7][0]);
    printf("spaceprobe_test ok\n");
        /* result file for the companion: fixed format, bounded, nothing when the guard failed */
    { char f[SP_FILE_MAX]; SpReport q; memset(&q, 0, sizeof q); q.guard = 1; q.has_user = 1; q.user.free = 104282240; q.user.total = 127967232; q.nand.free = 10170160; q.nand.total = 127967232; q.apps_bytes = 183264; q.apps_count = 7;
      n = sp_file(&q, f); assert(n == strlen(f) && n < SP_FILE_MAX);
      assert(!strcmp(f, "SP1 1\nuser 104282240 127967232\nnand 10170160 127967232\n"));
      q.user.free = -1; q.user.total = -1; q.has_user = 0; n = sp_file(&q, f); assert(!strcmp(f, "SP1 0\nuser -1 -1\nnand 10170160 127967232\n"));
      q.nand.free = 0x123456789ll; q.nand.total = 0x7fffffffffffffffll; q.user.free = q.user.total = 0x7fffffffffffffffll; q.apps_bytes = q.apps_count = 0xffffffffu; n = sp_file(&q, f); assert(n < SP_FILE_MAX && f[n - 1] == '\n');
      q.guard = 0; assert(sp_file(&q, f) == 0); }
    /* background refresh policy */
    assert(!sp_bg_due(59999u, 0u, 0) && sp_bg_due(60000u, 0u, 0) && !sp_bg_due(299999u, 0u, 1) && sp_bg_due(300000u, 0u, 1));
    assert(sp_bg_due(100u, 0xffffff00u, 0) == 0 && sp_bg_due(299999u - 0x100u, 0xffffff00u, 1) == 0 && sp_bg_due(300000u - 0x100u, 0xffffff00u, 1) == 1);   /* tick wrap */
    { SpReport a, b; memset(&a, 0, sizeof a); a.guard = 1; a.has_user = 1; a.user.free = 100000000; a.user.total = 127967232; a.nand.free = 10170160; a.nand.total = 127967232; b = a;
      assert(!sp_bg_changed(&a, &b));
      b.user.free -= 65535; assert(!sp_bg_changed(&a, &b)); b.user.free = a.user.free - 65536; assert(sp_bg_changed(&a, &b));   /* the threshold is >= 64 KiB, both directions */
      b.user.free = a.user.free + 65536; assert(sp_bg_changed(&a, &b)); b.user.free = a.user.free + 65535; assert(!sp_bg_changed(&a, &b));
      b = a; b.nand.free += 70000; assert(sp_bg_changed(&a, &b));
      b = a; b.nand.total += 1; assert(sp_bg_changed(&a, &b));
      b = a; b.has_user = 0; assert(sp_bg_changed(&a, &b));
      b = a; b.user.free = b.user.total = -1; assert(sp_bg_changed(&a, &b));                 /* a device vanished */
      a.user.free = a.user.total = -1; b = a; assert(!sp_bg_changed(&a, &b));                /* both absent: equal */
      b = a; b.guard = 0; assert(!sp_bg_changed(&a, &b));                                    /* a failed guard is never stored */
      a.guard = 0; b = a; b.guard = 1; assert(sp_bg_changed(&a, &b)); }                      /* the first good measurement always is */
    /* the polished screen's texts (each fits TXT_MAX - 1 = 27) */
    { char b[48]; SpDev d = { 104282240, 127967232 }, f = { 10170160, 127967232 }, none = { -1, -1 };
      sp_size(b, b + 47, 0); assert(!strcmp(b, "0 B")); sp_size(b, b + 47, 1023); assert(!strcmp(b, "1023 B")); sp_size(b, b + 47, 1024); assert(!strcmp(b, "1.0 KB"));
      sp_size(b, b + 47, 183264); assert(!strcmp(b, "178.9 KB")); sp_size(b, b + 47, 1048575); assert(!strcmp(b, "1023.9 KB")); sp_size(b, b + 47, 1048576); assert(!strcmp(b, "1.0 MiB"));
      sp_apps_text(b, b + 47, 183264, 7); assert(!strcmp(b, "178.9 KB, 7 apps")); sp_apps_text(b, b + 47, 0, 0); assert(!strcmp(b, "0 B, 0 apps")); sp_apps_text(b, b + 47, 2048, 1); assert(!strcmp(b, "2.0 KB, 1 app"));
      sp_free_text(b, b + 47, &d); assert(!strcmp(b, "99.4 of 122.0 MiB free") && strlen(b) <= 27u); sp_free_text(b, b + 47, &none); assert(!strcmp(b, "not on this band"));
      sp_used_text(b, b + 47, &f); assert(!strcmp(b, "92.0% used")); sp_used_text(b, b + 47, &d); assert(!strcmp(b, "18.5% used")); sp_used_text(b, b + 47, &none); assert(!strcmp(b, "n/a"));
      assert(sp_used_permille(&f) == 920u && sp_used_permille(&f) > SP_FULL_PERMILLE && sp_used_permille(&d) == 185u && sp_used_permille(&none) == 0u); }
    return 0;
}
