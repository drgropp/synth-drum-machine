#ifndef FW_DSP_MATH_H
#define FW_DSP_MATH_H
// Small inline math helpers and Eurorack voltage conventions.
//
// Conventions used by every module:
//   pitch  : 1 V/octave, 0 V = C4 (261.6256 Hz)
//   gate   : 0 V low, 10 V high; read as high above 2 V, low below 1 V
//   audio  : about +/-5 V (10 Vpp)
//   env/CV : 0..10 V unipolar, or +/-5 V bipolar

#include <math.h>
#include <stdint.h>
#include <string.h>

#define FW_PI 3.14159265358979323846f
#define FW_TWO_PI 6.28318530717958647692f

#define FW_C4_HZ 261.6255653f
#define FW_GATE_HIGH_V 10.0f
#define FW_GATE_ON_THRESH 2.0f
#define FW_GATE_OFF_THRESH 1.0f
#define FW_AUDIO_V 5.0f

static inline float fw_clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline float fw_minf(float a, float b) { return a < b ? a : b; }
static inline float fw_maxf(float a, float b) { return a > b ? a : b; }

// ---- Fast inline transcendental functions for the per-sample audio path.
// (The MinGW libm versions are slow.) Accuracy is checked in the tests.

// Round to nearest int (half away from zero), no libm call.
static inline int fw_round_int(float x) { return (int)(x + (x >= 0.0f ? 0.5f : -0.5f)); }

// 2^x. Relative error ~1 float ulp (< 0.0003 cents) for -126 < x < 127.
static inline float fw_exp2f(float x) {
    if (x < -126.0f) return 0.0f;
    if (x > 127.0f) x = 127.0f;
    const int i = fw_round_int(x);
    const float f = x - (float)i; // [-0.5, 0.5]
    // Taylor series of e^(f ln 2), degree 7: truncation error < 6e-9 on
    // [-0.5, 0.5], below float resolution.
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f +
                    f * (0.00961813f + f * (0.00133336f + f * (0.00015404f + f * 0.0000152527f))))));
    union { uint32_t u; float f; } s;
    s.u = (uint32_t)(i + 127) << 23;
    return p * s.f;
}

// e^x via 2^(x / ln 2).
static inline float fw_expf(float x) { return fw_exp2f(x * 1.44269504f); }

// sin(y) for y in [-pi/2, pi/2]: odd Taylor series to y^13, error < 6e-8.
// Relative accuracy is kept near zero (no range-reduction shift).
static inline float fw_sin_core(float y) {
    const float y2 = y * y;
    return y * (1.0f + y2 * (-1.0f / 6.0f + y2 * (1.0f / 120.0f + y2 * (-1.0f / 5040.0f +
           y2 * (1.0f / 362880.0f + y2 * (-1.0f / 39916800.0f + y2 * (1.0f / 6227020800.0f)))))));
}

// sin(2 pi t) for any t (one period per unit). Abs error < 2e-7.
static inline float fw_sin2pi(float t) {
    float x = t - (float)(int)t; // (-1, 1)
    if (x < 0.0f) x += 1.0f;     // [0, 1)
    if (x < 0.25f) return fw_sin_core(FW_TWO_PI * x);
    if (x < 0.75f) return fw_sin_core(FW_TWO_PI * (0.5f - x)); // sin(pi - a) = sin(a)
    return fw_sin_core(FW_TWO_PI * (x - 1.0f));
}

// tan(pi x) for x in [0, 0.49]: the bilinear-transform prewarp of a filter.
// Relative error < 2e-6 over the whole range.
static inline float fw_tan_pi(float x) {
    const float a = FW_PI * x;
    return fw_sin_core(a) / fw_sin_core(0.5f * FW_PI - a);
}

// 1 / sqrt(1 + x), x >= 0: no division, no sqrt (a bit-level first guess and
// two Newton steps). Relative error < 5e-6. Deterministic.
static inline float fw_rsqrt1p(float x) {
    const float y = 1.0f + x;
    uint32_t i;
    memcpy(&i, &y, sizeof i);
    i = 0x5F3759DFu - (i >> 1);
    float r;
    memcpy(&r, &i, sizeof r);
    const float h = 0.5f * y;
    r = r * (1.5f - h * r * r);
    r = r * (1.5f - h * r * r);
    return r;
}

// tanh(x). Abs error < 2e-7, odd, monotonic.
static inline float fw_tanh(float x) {
    const float ax = x < 0.0f ? -x : x;
    if (ax > 9.0f) return x < 0.0f ? -1.0f : 1.0f;
    const float e = fw_exp2f(2.0f * 1.44269504f * ax);
    const float t = 1.0f - 2.0f / (e + 1.0f);
    return x < 0.0f ? -t : t;
}

// 1 V/oct volts -> Hz (0 V = C4).
static inline float fw_volts_to_hz(float v) { return FW_C4_HZ * fw_exp2f(v); }

static inline float fw_hz_to_volts(float hz) { return log2f(hz / FW_C4_HZ); }

static inline float fw_db_to_gain(float db) { return powf(10.0f, db * 0.05f); }

static inline float fw_gain_to_db(float g) {
    return g > 1e-9f ? 20.0f * log10f(g) : -180.0f;
}

// One-pole coefficient so that a step reaches 1 - 1/e after `ms` milliseconds.
static inline float fw_onepole_coeff(float ms, float sample_rate) {
    if (ms <= 0.0f) return 1.0f;
    return 1.0f - expf(-1000.0f / (ms * sample_rate));
}

// Schmitt-trigger gate reading: returns the new state.
static inline int fw_gate_read(int was_high, float volts) {
    if (was_high) return volts > FW_GATE_OFF_THRESH;
    return volts > FW_GATE_ON_THRESH;
}

#endif
