#ifndef FW_CRUSH_H
#define FW_CRUSH_H
// CRUSH: a stereo bitcrusher.
//
//   inputs : l, r (r unpatched: copies l)
//   outputs: l, r
//   knobs  : BITS (2..16, steps of 5 V), RATE (the held sample rate,
//            500 Hz .. 48 kHz), MIX (dry / crushed)
//
// The aliasing is the effect, so nothing is oversampled.

#include "dsp/module.h"

enum { FW_CRUSH_IN_L, FW_CRUSH_IN_R, FW_CRUSH_NUM_IN };
enum { FW_CRUSH_OUT_L, FW_CRUSH_OUT_R, FW_CRUSH_NUM_OUT };
enum { FW_CRUSH_P_BITS, FW_CRUSH_P_RATE, FW_CRUSH_P_MIX, FW_CRUSH_NUM_PARAMS };

typedef struct {
    FwModule m;
    float phase;   // a new sample is taken when it reaches 1
    float held[2];
} FwCrush;

extern const FwModuleClass fw_crush_class;
void fw_crush_init(FwCrush* c, const char* label, float sample_rate);

#endif
