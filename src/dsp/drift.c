#include "dsp/drift.h"

#include <math.h>

#include "dsp/dsp_math.h"

void fw_drift_seed(FwDrift* d, uint32_t seed) {
    fw_rng_seed(&d->rng, seed);
    d->from = 0.0f;
    d->to = fw_rng_bipolar(&d->rng);
    d->phase = 0.0f;
}

void fw_drift_advance(FwDrift* d, float dt, float speed_hz) {
    d->phase += dt * speed_hz;
    while (d->phase >= 1.0f) {
        d->phase -= 1.0f;
        d->from = d->to;
        d->to = fw_rng_bipolar(&d->rng);
    }
}

float fw_drift_value(const FwDrift* d) {
    float w = 0.5f * (1.0f - cosf(FW_PI * d->phase));
    return d->from + (d->to - d->from) * w;
}
