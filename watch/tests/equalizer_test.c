#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include "../equalizer.h"

static double amplitude(unsigned hz, int band) {
    EqState e; int16_t frame[2]; double input = 0, output = 0;
    eq_init(&e); eq_set(&e, (unsigned)band, 6);
    for (int i = 0; i < 48000; ++i) {
        double x = 8000.0 * sin(2.0 * 3.141592653589793 * hz * i / 48000.0);
        frame[0] = frame[1] = (int16_t)x;
        eq_process(&e, frame, 1);
        assert(frame[0] == frame[1]);
        if (i >= 24000) { input += x*x; output += (double)frame[0]*frame[0]; }
    }
    return sqrt(output/input);
}
int main(void) {
    EqState e; int16_t samples[400];
    eq_init(&e);
    for (int i = 0; i < 400; ++i) samples[i] = (int16_t)(i * 157 - 30000);
    for (int i = 0; i < 200; ++i) { int16_t l = samples[i*2], r = samples[i*2+1]; eq_process(&e, samples+i*2, 1); assert(samples[i*2] == l && samples[i*2+1] == r); }
    double bass = amplitude(31, 0), treble = amplitude(12000, 0), between = amplitude(100, 0);
    assert(bass > treble + 0.1);
    assert(between < bass && between > treble);
    eq_set(&e, 99, 1); eq_set(&e, 0, 100); assert(e.db[0] == 6); eq_set(&e, 0, -100); assert(e.db[0] == -6);
    /* off: gains glide back to unity, the curve is kept; on: they return */
    eq_init(&e); eq_set(&e, 0, 6); eq_enable(&e, 0); assert(e.db[0] == 6 && e.target[0] == 32768 && e.target[9] == 32768);
    eq_enable(&e, 1); assert(e.target[0] == 32768 && e.target[9] < 32768);
    printf("equalizer: flat transparent, stereo matched, bass %.3f / between %.3f / treble %.3f, limits passed\n", bass, between, treble);
    return 0;
}
