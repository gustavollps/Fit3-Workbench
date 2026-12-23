/* Host test of gesture.h (detector) and gesturelog.h (recording file). The motions are synthetic: they check the arithmetic, not the thresholds. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gesture.h"
#include "../gesturelog.h"
static unsigned bits(float f) { unsigned b; memcpy(&b, &f, 4); return b; }
typedef struct { unsigned bursts, last, peak; } Out;
/* `strokes` half sine waves of `amp` m/s^2 and `hz_move` strokes/2 per second along x, on top of gravity on z, 1 s of rest before and after */
static Out run(unsigned hz, double amp, double hz_move, int strokes, double phase) {
    GsDetector d; Out o = { 0, 0, 0 }; double dur = strokes / (2 * hz_move), t;
    gs_init(&d, hz, GS_HI_DEFAULT);
    for (t = phase / hz; t < 2.0 + dur; t += 1.0 / hz) {
        double u = t - 1.0, a = u >= 0 && u < dur ? amp * sin(2 * M_PI * hz_move * u) : 0;
        unsigned b = gs_feed(&d, gs_centi(bits((float)a)), 0, gs_centi(bits(-9.81f)));
        if (b) { o.bursts++; o.last = b; o.peak = d.last_peak; }
    }
    return o;
}
/* A double punch on `axis`: 80 ms hits at 1.5 and 1.9 s with a swing back between them; `v` spoils it. Returns what fired (kinds added up). */
static double pulse(double t, double at, double len, double amp) { return t >= at && t < at + len ? amp * sin(M_PI * (t - at) / len) : 0; }
static unsigned punches(unsigned hz, double phase, int axis, int up, unsigned v) {
    GsPunches d; unsigned n, got = 0; double second = v == 1 ? 2.3 : v == 2 ? 1.7 : 1.9;                          /* 1: too far apart, 2: too close */
    gs_punches_init(&d, hz);
    for (n = 0; n < 5 * hz; n++) {
        double t = (n + phase) / hz, m[3] = { 0, 0, 0 }, amp = v == 3 ? 35 : 120; int a[3], j;                    /* 3: too weak */
        m[axis] = -pulse(t, 1.5, 0.08, amp) + (v == 4 ? 0 : pulse(t, 1.6, second - 1.62, 40)) - (v == 5 ? 0 : pulse(t, second, 0.08, amp));      /* 4: no swing back, 5: one hit */
        if (v == 6) m[axis] -= pulse(t, 2.3, 0.08, 120);                                                          /* a third hit */
        if (v == 7) m[1] += pulse(t, 1.1, 0.1, 60);                                                               /* no rest before */
        if (v == 8 && t > 2.0 && t < 4) m[1] += 60 * sin(2 * M_PI * 4 * t);                                       /* no rest after */
        for (j = 0; j < 3; j++) a[j] = (int)(m[j] * 100) + (j == up ? 981 : 0);
        got += gs_punches(&d, a[0], a[1], a[2]);
    }
    return got;
}
int main(void) {
    float f[] = { 0.0f, 0.004f, 0.01f, -0.01f, 9.81f, -9.81f, 1.0f, 156.9f, -156.9f, 327.6f, 1000.0f, -1e30f };
    int want[] = { 0, 0, 1, -1, 981, -981, 100, 15690, -15690, 32760, 32767, -32767 }; unsigned i, k;
    for (i = 0; i < sizeof f / sizeof *f; i++) { int g = gs_centi(bits(f[i])); if (abs(g - want[i]) > 1) { printf("centi %f -> %d\n", (double)f[i], g); return 1; } }
    { float g[] = { 0.05f, -1.783f, 500.0f, -2000.0f, 5000.0f }; int w[] = { 1, -29, 8000, -32000, 32767 }; for (i = 0; i < 5; i++) assert(abs(gs_scale(bits(g[i]), GL_TURN_MUL) - w[i]) <= 1); }
    for (i = 0; i < 2000000; i += 37) { unsigned r = gs_isqrt(i); assert(r * r <= i && (r + 1) * (r + 1) > i); }
    assert(gs_isqrt(0xffffffffu) == 65535u);
    /* 3 Hz shaking at 30 m/s^2: the stroke count is right at every phase from 100 down to 20 Hz */
    { unsigned hz[] = { 100, 50, 25, 20 };
      for (i = 0; i < 4; i++) for (k = 0; k < 10; k++) for (int n = 1; n <= 6; n++) { Out o = run(hz[i], 30, 3, n, k / 10.0);
          if (o.bursts != 1 || o.last != (unsigned)n) { printf("%u Hz, phase %u, %d strokes: %u bursts, last %u\n", hz[i], k, n, o.bursts, o.last); return 1; } } }
    { Out o = run(100, 30, 3, 4, 0); assert(o.peak > 2700 && o.peak < 3500); }
    assert(run(100, 8, 3, 6, 0).bursts == 0);                  /* weaker than the limit */
    /* turning the wrist slowly moves gravity from one axis to another: no stroke */
    { GsDetector d; gs_init(&d, 50, GS_HI_DEFAULT);
      for (i = 0; i < 200; i++) { double a = i < 100 ? i * M_PI / 200 : M_PI / 2; assert(gs_feed(&d, (int)(981 * sin(a)), 0, (int)(981 * cos(a))) == 0); } }
    /* extreme input does not overflow into nonsense (run under -fsanitize=undefined too) */
    { GsDetector d; gs_init(&d, 5, 100); for (i = 0; i < 1000; i++) { int s = i & 1 ? 32767 : -32767; gs_feed(&d, s, -s, s); assert(d.mag <= 120000); } }
    /* gs_punches, 100 and 50 Hz, every phase, gravity on each axis: the plain gesture fires once, each variation not at all */
    { unsigned hz[] = { 100, 50 }, up, v; for (i = 0; i < 2; i++) for (up = 0; up < 3; up++) for (k = 0; k < 10; k++) for (v = 0; v < 9; v++) for (int axis = 0; axis < 3; axis++) {
          unsigned got = punches(hz[i], k / 10.0, axis, (int)up, v), want = v || axis == 1 ? 0 : axis ? GS_SIDE : GS_FORWARD;
          if (got != want) { printf("%u Hz, phase %u, axis %d, gravity on %u, variation %u: %u, not %u\n", hz[i], k, axis, up, v, got, want); return 1; } } }
    { GsPunches d; gs_punches_init(&d, 5); for (i = 0; i < 1000; i++) { int v = i & 1 ? 32767 : -32767; gs_punches(&d, v, -v, v); } }      /* extreme input (UBSan) */
    /* file header */
    { GlFile *g = calloc(1, sizeof *g); unsigned n;
      g->h.magic = GL_MAGIC; assert(gl_valid(g, 32 + 32 * GL_TAKES)); assert(!gl_valid(g, 100));
      g->h.takes = 2; g->t[0].n = 10; g->t[1].first = 10; g->t[1].n = 5; g->h.samples = 15; n = gl_bytes(g);
      assert(n == 32 + 32 * GL_TAKES + 120 && gl_valid(g, n) && !gl_valid(g, n - 1));
      g->t[1].first = 9; assert(!gl_valid(g, n)); g->t[1].first = 10; g->t[1].n = 0xffffffffu; assert(!gl_valid(g, n));
      g->t[1].n = 5; g->t[0].label = GL_LABELS; assert(!gl_valid(g, n)); free(g); }
    puts("gesture tests passed"); return 0;
}
