#ifndef FW_SAMPLE_HOLD_H
#define FW_SAMPLE_HOLD_H
// SAMPLE & HOLD: on each rising edge of trig, out takes the value of in and
// holds it. With nothing patched into `in`, it samples its own white noise
// (+/-5 V): random voltages, one per trigger.

#include <stdint.h>

#include "dsp/module.h"
#include "dsp/rng.h"

enum { FW_SH_IN, FW_SH_IN_TRIG, FW_SH_NUM_IN };
enum { FW_SH_OUT, FW_SH_NUM_OUT };
enum { FW_SH_NUM_PARAMS = 0 };

typedef struct {
    FwModule m;
    int trig_high;
    float held;
    FwRng rng;
} FwSampleHold;

extern const FwModuleClass fw_sample_hold_class;

void fw_sample_hold_init(FwSampleHold* h, const char* label, float sample_rate, uint32_t seed);

#endif
