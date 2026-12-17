#ifndef FW_MIXER_H
#define FW_MIXER_H
// 4-input mixer with a level per input and a master level. Unity at 0 dB.
// ANALOG (6a): soft saturation of a hot mix (dsp/saturator.h, headroom
// 12 V, oversampled) and fixed per-input level tolerances from the module's
// seed (+/-0.3 dB at full). 0 = exact.

#include "dsp/analog.h"
#include "dsp/module.h"
#include "dsp/saturator.h"

enum { FW_MIX_IN_1, FW_MIX_IN_2, FW_MIX_IN_3, FW_MIX_IN_4, FW_MIX_NUM_IN };
enum { FW_MIX_OUT, FW_MIX_NUM_OUT };
enum { FW_MIX_P_L1, FW_MIX_P_L2, FW_MIX_P_L3, FW_MIX_P_L4, FW_MIX_P_MASTER, FW_MIX_P_ANALOG, FW_MIX_NUM_PARAMS };

typedef struct {
    FwModule m;
    FwAnalog analog;
    FwSat sat;
} FwMixer;

extern const FwModuleClass fw_mixer_class;

void fw_mixer_init(FwMixer* x, const char* label, float sample_rate);
void fw_mixer_seed(FwMixer* x, uint32_t seed); // the ANALOG tolerances' seed (init uses 0)

#define FW_MIXER_HEADROOM_V 12.0f

#endif
