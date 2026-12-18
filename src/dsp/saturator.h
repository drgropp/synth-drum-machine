#ifndef FW_SATURATOR_H
#define FW_SATURATOR_H
// Soft saturation where an analog circuit would clip (the VCA at high gain,
// the MIXER at hot levels), oversampled (ECO 2x, HIGH 4x: dsp/quality.h).
//
//   y = x + amount * (R * c(x / R) - x),   c(v) = v / sqrt(1 + v^2)
//
// R is the circuit's headroom in volts (about -1 dB at R / 2 with amount 1).
// amount 0 is an exact bypass (no latency). Above 0 the block runs through
// the oversampler, 1.3-1.5 ms late: moving amount off 0 or back crossfades
// over 10 ms.

#include "dsp/oversample.h"

typedef struct {
    FwOversampler os;
    float fade; // 0 = dry, 1 = saturated
    int on;
    int force_1x; // tests: the curve at the base rate (aliasing comparison)
} FwSat;

void fw_sat_init(FwSat* s);
// In place over a block of n samples (amount constant for the block).
void fw_sat_block(FwSat* s, float* x, int n, float amount, float range_v, float sample_rate);
// Poly (7a): fw_sat_block on `count` voices (s[i] over x[i]), four at a time
// in SIMD lanes (dsp/simd.h) where they can be: bit for bit the same.
void fw_sat_block_poly(FwSat* const* s, float* const* x, int count, int n, float amount, float range_v,
                       float sample_rate);
// 1 if a block of exact zeros at this amount would come out as zeros and
// leave the state as it is (bypassed, or fully on with nothing left in the
// filters): it can then be skipped (voice skipping, dsp/module.h).
int fw_sat_idle(const FwSat* s, float amount);

#endif
