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
enum { FW_MIX_P_L1, FW_MIX_P_L2, FW_MIX_P_L3, FW_MIX_P_L4, FW_MIX_P_MASTER, FW_MIX_P_ANALOG, FW_MIX_P_MODE, FW_MIX_NUM_PARAMS };
// MODE (7a): SUM (default) mixes every channel of every input into one mono
// output (the rule for mixers); POLY mixes channel by channel (channel c of
// out = the inputs' channel c) and keeps the channels, each its own analog
// part - two poly VCOs into one poly filter.
enum { FW_MIX_MODE_SUM, FW_MIX_MODE_POLY };

typedef struct {
    FwAnalog analog;
    FwSat sat;
} FwMixerVoice;

typedef struct {
    FwModule m;
    FwMixerVoice v[FW_MAX_CHANNELS];
    int n_ch;
    float poly[FW_MIX_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwMixer;

// All channels of input i summed into buf (or in[i] itself when mono).
const float* fw_mix_sum_channels(const FwModule* m, int i, float* buf, int n);

extern const FwModuleClass fw_mixer_class;

void fw_mixer_init(FwMixer* x, const char* label, float sample_rate);
void fw_mixer_seed(FwMixer* x, uint32_t seed); // the ANALOG tolerances' seed (init uses 0)

#define FW_MIXER_HEADROOM_V 12.0f

#endif
