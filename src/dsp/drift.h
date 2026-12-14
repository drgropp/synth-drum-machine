#ifndef FW_DRIFT_H
#define FW_DRIFT_H
// Drift: a slow, smooth random wander in [-1, 1] (ported from instrument-lab).
//
// Random target points are drawn at `speed_hz` points per second and joined
// with a raised-cosine curve (zero slope at every point: no corners, no
// steps). Blending two values in [-1, 1] never leaves [-1, 1], so
// amount * value never exceeds amount. Deterministic for a given seed.

#include <stdint.h>

#include "dsp/rng.h"

typedef struct {
    FwRng rng;
    float from, to, phase; // phase in [0, 1) between from and to
} FwDrift;

void fw_drift_seed(FwDrift* d, uint32_t seed);
// Move forward by dt seconds.
void fw_drift_advance(FwDrift* d, float dt, float speed_hz);
float fw_drift_value(const FwDrift* d);

#endif
