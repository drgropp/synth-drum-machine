#include "dsp/analog.h"

#include <math.h>

uint32_t fw_analog_voice_seed(uint32_t seed, int channel) {
    return channel == 0 ? seed : fw_seed_mix(seed ^ 0x5EED7A00u, 0x9E37u + (uint32_t)channel * 0x632Bu);
}

void fw_analog_seed_voices(FwAnalog* a0, size_t stride, int n, uint32_t seed) {
    for (int c = 0; c < n; ++c) fw_analog_seed((FwAnalog*)((char*)a0 + (size_t)c * stride), fw_analog_voice_seed(seed, c));
}

void fw_analog_seed(FwAnalog* a, uint32_t seed) {
    FwRng r;
    fw_rng_seed(&r, fw_seed_mix(seed, 0xA4A1u));
    for (int i = 0; i < FW_ANALOG_TOL; ++i) a->tol[i] = fw_rng_bipolar(&r);
    fw_drift_seed(&a->drift, fw_seed_mix(seed, 0xD71Fu));
    fw_drift_seed(&a->flutter, fw_seed_mix(seed, 0xF1A7u));
    fw_rng_seed(&a->note_rng, fw_seed_mix(seed, 0x707Eu));
    a->drift_now = 0.0f;
    a->note = 0.0f;
    a->last_pitch = 0.0f;
    a->env_armed = 1;
}

float fw_analog_curve(float an) { return an <= 0.0f ? 0.0f : powf(an, 1.3f); }

// The slow wander: 0.15 Hz at the bottom of the knob, 0.75 Hz at the top;
// the flutter: 5 Hz, 0 -> 12% of the depth.
#define SLOW_HZ_MIN 0.15f
#define SLOW_HZ_SPAN 0.6f
#define FLUTTER_HZ 5.0f
#define FLUTTER_DEPTH 0.12f

float fw_analog_wander(FwAnalog* a, float an, float seconds) {
    fw_drift_advance(&a->drift, seconds, SLOW_HZ_MIN + SLOW_HZ_SPAN * an);
    fw_drift_advance(&a->flutter, seconds, FLUTTER_HZ);
    a->drift_now = fw_drift_value(&a->drift) + FLUTTER_DEPTH * an * fw_drift_value(&a->flutter);
    return a->drift_now;
}

float fw_analog_headroom(float headroom_v, float an) { return headroom_v / (1.0f + 1.5f * fw_analog_curve(an)); }
