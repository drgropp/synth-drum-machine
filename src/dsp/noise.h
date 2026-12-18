#ifndef FW_NOISE_H
#define FW_NOISE_H
// Noise source: white and pink (-3 dB/oct), both about +/-5 V peak.

#include "dsp/module.h"
#include "dsp/rng.h"

enum { FW_NOISE_NUM_IN = 0 };
enum { FW_NOISE_OUT_WHITE, FW_NOISE_OUT_PINK, FW_NOISE_NUM_OUT };
enum { FW_NOISE_P_LEVEL, FW_NOISE_P_CHANNELS, FW_NOISE_NUM_PARAMS };

typedef struct {
    FwRng rng;
    float b[7]; // pink filter states
} FwNoiseVoice;

// Poly (7a): CHANNELS independent noise sources (channel 1 the original).
typedef struct {
    FwModule m;
    FwNoiseVoice v[FW_MAX_CHANNELS];
    float poly[FW_NOISE_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwNoise;

extern const FwModuleClass fw_noise_class;

void fw_noise_init(FwNoise* x, const char* label, float sample_rate, unsigned seed);

#endif
