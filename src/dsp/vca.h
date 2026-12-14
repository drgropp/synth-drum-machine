#ifndef FW_VCA_H
#define FW_VCA_H
// VCA: gain = response( clamp(GAIN knob + cv / 10 V, 0, 1) ).
// RESPONSE blends from linear (0) to exponential (1, ~dB-linear, snappier
// envelopes) like a classic lin/exp VCA.

#include "dsp/module.h"

enum { FW_VCA_IN_AUDIO, FW_VCA_IN_CV, FW_VCA_NUM_IN };
enum { FW_VCA_OUT_AUDIO, FW_VCA_NUM_OUT };
enum { FW_VCA_P_GAIN, FW_VCA_P_RESPONSE, FW_VCA_NUM_PARAMS };

typedef struct {
    FwModule m;
} FwVca;

extern const FwModuleClass fw_vca_class;

void fw_vca_init(FwVca* v, const char* label, float sample_rate);

// The gain curve, exposed for tests: x in [0, 1], response in [0, 1].
float fw_vca_curve(float x, float response);

#endif
