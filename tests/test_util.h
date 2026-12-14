#ifndef FW_TEST_UTIL_H
#define FW_TEST_UTIL_H
// Helpers shared by the tests: driving a single module with constant or
// buffered inputs, and simple signal measurements.

#include "dsp/module.h"

// An input source for one module input: a buffer the test fills per block.
typedef struct {
    float buf[FW_BLOCK];
} TestSrc;

static inline void tsrc_fill(TestSrc* s, float v) {
    for (int i = 0; i < FW_BLOCK; ++i) s->buf[i] = v;
}

// Render `total` samples of output `out` from module m into dst, calling
// before_block(user, sample_offset) ahead of each block (may be NULL).
void tu_render(FwModule* m, int out, float* dst, int total, void (*before_block)(void* user, int offset),
               void* user);

double tu_rms(const float* x, int n);
double tu_mean(const float* x, int n);
float tu_peak(const float* x, int n);
int tu_all_finite(const float* x, int n);
// Count rising zero crossings (sign change from <0 to >=0).
int tu_rising_crossings(const float* x, int n);
// Magnitude of the DFT of x at an arbitrary frequency (Hz), Hann windowed,
// normalized so a full-scale sine of amplitude A reads ~A.
double tu_dft_mag(const float* x, int n, double hz, double sample_rate);
// Gain of a sine of `hz` after processing (steady-state RMS out / RMS in).
double tu_sine_gain(FwModule* m, int in, int out, double hz, float amp);

#endif
