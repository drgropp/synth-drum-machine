#ifndef FW_MIXER_H
#define FW_MIXER_H
// 4-input mixer with a level per input and a master level. Unity at 0 dB.

#include "dsp/module.h"

enum { FW_MIX_IN_1, FW_MIX_IN_2, FW_MIX_IN_3, FW_MIX_IN_4, FW_MIX_NUM_IN };
enum { FW_MIX_OUT, FW_MIX_NUM_OUT };
enum { FW_MIX_P_L1, FW_MIX_P_L2, FW_MIX_P_L3, FW_MIX_P_L4, FW_MIX_P_MASTER, FW_MIX_NUM_PARAMS };

typedef struct {
    FwModule m;
} FwMixer;

extern const FwModuleClass fw_mixer_class;

void fw_mixer_init(FwMixer* x, const char* label, float sample_rate);

#endif
