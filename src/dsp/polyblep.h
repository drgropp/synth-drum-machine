#ifndef FW_POLYBLEP_H
#define FW_POLYBLEP_H
// Polynomial band-limited step / ramp residuals (2-sample kernels).
//
// A naive waveform has discontinuities (saw/pulse: in value, triangle: in
// slope) whose infinite harmonics alias. Adding the residual of a band-limited
// step (BLEP) or ramp (BLAMP) around each corner removes most of that.
//
// t  : current phase in [0, 1), discontinuity at t = 0
// dt : phase increment per sample (frequency / sample rate)
//
// fw_polyblep: residual for a step of height +2 (from -1 to +1); subtract it
//   for a falling edge of height 2, scale for other heights.
// fw_polyblamp: residual for a slope change of +1 per sample; multiply by
//   the actual slope change (in value per sample).

static inline float fw_polyblep(float t, float dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

static inline float fw_polyblamp(float t, float dt) {
    if (t < dt) {
        float x = 1.0f - t / dt; // after the corner
        return x * x * x * (1.0f / 6.0f);
    }
    if (t > 1.0f - dt) {
        float x = (t - 1.0f) / dt + 1.0f; // before the corner
        return x * x * x * (1.0f / 6.0f);
    }
    return 0.0f;
}

#endif
