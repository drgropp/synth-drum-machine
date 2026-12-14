#ifndef FW_MIXBUS_H
#define FW_MIXBUS_H
// MIX: the main bus. Sums the synth voice and the kick, each with its own
// level knob (up to +6 dB; synth defaults to -3 dB, kick to 0 dB).

#include "dsp/module.h"

enum { FW_BUS_IN_SYNTH, FW_BUS_IN_KICK, FW_BUS_NUM_IN };
enum { FW_BUS_OUT, FW_BUS_NUM_OUT };
enum { FW_BUS_P_SYNTH, FW_BUS_P_KICK, FW_BUS_NUM_PARAMS };

typedef struct {
    FwModule m;
} FwMixBus;

extern const FwModuleClass fw_mixbus_class;

void fw_mixbus_init(FwMixBus* b, const char* label, float sample_rate);

#endif
