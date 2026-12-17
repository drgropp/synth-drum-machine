#ifndef FW_ANALOG_H
#define FW_ANALOG_H
// ANALOG: the small imperfections of a real circuit, one knob per module
// (VCO, VCF, LADDER, VCA, MIXER). At ANALOG 0 the module is exactly its
// clean self: the code skips every analog step (bit-identical output).
//
// Each module gets FW_ANALOG_TOL fixed tolerances in [-1, 1), drawn once from
// its seed. The seed is derived from the module's id and saved in the patch
// (`module ... seed=0x...`), so a patch always loads with the same parts:
// the same slightly sharp VCO, the same slightly bright filter. What each
// tolerance means (a cents offset, a gain error) is up to the module; the
// knob scales it (full knob = the module's "worst part").
//
// Plus a slow drift (dsp/drift.h, its own seed), also scaled by the knob.

#include <stdint.h>

#include "dsp/drift.h"

#define FW_ANALOG_TOL 6
#define FW_ANALOG_DEFAULT 0.15f // a little, out of the box
#define FW_ANALOG_DRIFT_HZ 0.25f

typedef struct {
    float tol[FW_ANALOG_TOL]; // fixed per module, [-1, 1)
    FwDrift drift;
    float drift_now; // drift value at the end of the last block
} FwAnalog;

void fw_analog_seed(FwAnalog* a, uint32_t seed);
// Advance the drift by `seconds`; returns the new value in [-1, 1] (and
// keeps the old one in drift_now's place for interpolation by the caller).
float fw_analog_drift(FwAnalog* a, float seconds);

// The ANALOG knob's description (shared by every module that has one).
#define FW_ANALOG_PARAM {"ANALOG", "%", 0.0f, 1.0f, FW_ANALOG_DEFAULT, FW_CURVE_LINEAR, 30.0f}

#endif
