#include "dsp/analog.h"

#include "dsp/rng.h"

void fw_analog_seed(FwAnalog* a, uint32_t seed) {
    FwRng r;
    fw_rng_seed(&r, fw_seed_mix(seed, 0xA4A1u));
    for (int i = 0; i < FW_ANALOG_TOL; ++i) a->tol[i] = fw_rng_bipolar(&r);
    fw_drift_seed(&a->drift, fw_seed_mix(seed, 0xD71Fu));
    a->drift_now = 0.0f;
}

float fw_analog_drift(FwAnalog* a, float seconds) {
    fw_drift_advance(&a->drift, seconds, FW_ANALOG_DRIFT_HZ);
    a->drift_now = fw_drift_value(&a->drift);
    return a->drift_now;
}
