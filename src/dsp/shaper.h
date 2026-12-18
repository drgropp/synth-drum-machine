#ifndef FW_SHAPER_H
#define FW_SHAPER_H
// Waveshaping curves: the distortion characters of the DRIVE module, kept
// stateless and on their own so other modules can use them (the planned
// multiband distortion module, one curve per band; the KICK's COLOUR).
//
// Every curve maps x (normalized: +/-1 is "full level") to an output
// bounded to +/-1.6, is continuous with a continuous slope (a smooth curve
// has fast-falling harmonics, which keeps the oversampling short), and has
// slope 1 at x = 0, so a quiet signal passes at the same level whatever the
// curve: the drive gain in front of it sets how hard it is pushed. Curves
// with an asymmetry (TUBE) add a DC offset that the caller removes.
//
//   SOFT  algebraic soft clip x / sqrt(1 + x^2): smooth, gentle, odd harmonics
//   HARD  flat to 0.8, a short round knee, then a hard ceiling at 1
//   FOLD  a sine wavefolder: past full level the wave folds back down
//   TUBE  an asymmetric soft clip: the top flattens before the bottom,
//         adding even harmonics (warmth)

#include <math.h>

typedef enum { FW_SHAPE_SOFT, FW_SHAPE_HARD, FW_SHAPE_FOLD, FW_SHAPE_TUBE, FW_SHAPE_COUNT } FwShapeCurve;

const char* fw_shape_name(FwShapeCurve c);

static inline float fw_shape_soft(float x) { return x / sqrtf(1.0f + x * x); }

#define FW_SHAPE_KNEE 0.2f
static inline float fw_shape_hard(float x) {
    const float a = fabsf(x), s = x < 0.0f ? -1.0f : 1.0f;
    if (a <= 1.0f - FW_SHAPE_KNEE) return x;
    if (a >= 1.0f + FW_SHAPE_KNEE) return s;
    const float d = a - (1.0f - FW_SHAPE_KNEE); // quadratic knee: slope 1 -> 0
    return s * (a - d * d * (1.0f / (4.0f * FW_SHAPE_KNEE)));
}

static inline float fw_shape_fold(float x) {
    // sin(pi/2 x) scaled to slope 1 at 0 (peak 2/pi): x = 1 reaches the
    // top, x = 2 has folded back to 0, x = 3 is at the bottom, and so on.
    return (2.0f / 3.14159265f) * sinf(1.57079633f * x);
}

#define FW_SHAPE_TUBE_BIAS 0.35f
static inline float fw_shape_tube(float x) {
    const float b = FW_SHAPE_TUBE_BIAS;
    const float s0 = b / sqrtf(1.0f + b * b);
    const float slope = 1.0f / ((1.0f + b * b) * sqrtf(1.0f + b * b)); // d/dx soft(x + b) at 0
    return (fw_shape_soft(x + b) - s0) / slope;
}

static inline float fw_shape(FwShapeCurve c, float x) {
    switch (c) {
    case FW_SHAPE_HARD: return fw_shape_hard(x);
    case FW_SHAPE_FOLD: return fw_shape_fold(x);
    case FW_SHAPE_TUBE: return fw_shape_tube(x);
    default: return fw_shape_soft(x);
    }
}

#endif
