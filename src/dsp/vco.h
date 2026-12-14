#ifndef FW_VCO_H
#define FW_VCO_H
// VCO: band-limited analog-style oscillator.
//   saw, pulse (PolyBLEP), triangle (PolyBLAMP), sine; all +/-5 V.
//   pitch in 1 V/oct (0 V = C4), exponential FM in, PWM in.
//   Slow analog drift (a few cents of smooth random wander).

#include "dsp/drift.h"
#include "dsp/module.h"
#include "dsp/rng.h"

enum { FW_VCO_IN_PITCH, FW_VCO_IN_FM, FW_VCO_IN_PWM, FW_VCO_NUM_IN };
enum { FW_VCO_OUT_SAW, FW_VCO_OUT_PULSE, FW_VCO_OUT_TRI, FW_VCO_OUT_SINE, FW_VCO_NUM_OUT };
enum {
    FW_VCO_P_COARSE, // semitones
    FW_VCO_P_FINE,   // cents
    FW_VCO_P_PW,     // pulse width 0.05..0.95
    FW_VCO_P_PWM,    // PWM depth
    FW_VCO_P_FM,     // FM depth (V/oct per volt)
    FW_VCO_P_DRIFT,  // drift depth in cents
    FW_VCO_NUM_PARAMS
};

typedef struct {
    FwModule m;
    double phase; // [0, 1)
    FwDrift drift;
    float drift_now;
    FwRng rng;
} FwVco;

extern const FwModuleClass fw_vco_class;

void fw_vco_init(FwVco* v, const char* label, float sample_rate, unsigned seed);

#endif
