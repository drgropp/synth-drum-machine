#ifndef FW_NOISE_H
#define FW_NOISE_H
// Noise source: white and pink (-3 dB/oct), both about +/-5 V peak.

#include "dsp/module.h"
#include "dsp/rng.h"

enum { FW_NOISE_NUM_IN = 0 };
enum { FW_NOISE_OUT_WHITE, FW_NOISE_OUT_PINK, FW_NOISE_NUM_OUT };
enum { FW_NOISE_P_LEVEL, FW_NOISE_NUM_PARAMS };

typedef struct {
    FwModule m;
    FwRng rng;
    float b[7]; // pink filter states
} FwNoise;

extern const FwModuleClass fw_noise_class;

void fw_noise_init(FwNoise* x, const char* label, float sample_rate, unsigned seed);

#endif
