#ifndef FW_FREE_PITCH_H
#define FW_FREE_PITCH_H
// FREE PITCH: a continuous pitch source, no notes, no snapping (unless
// asked): for slides, sirens, theremin-style playing and microtonal
// sweeps.
//
//   pitch = PITCH (semitones) + FINE (cents) + cv (1 V/oct)
//         + mod x MOD AMT (semitones at 10 V: the mod wheel, MIDI-CV's mod)
//         + x x X AMT + y x Y AMT (semitones at +5 V: GAMEPAD sticks)
//
// SNAP pulls that toward the nearest note of the tuning (the global one,
// or a TUNING module patched into the tuning input): 0% leaves it free,
// 100% puts it exactly on the note, 50% halfway: a sliding scale, not a
// switch. GLIDE then follows the result (portamento): CURVE 0 is a linear
// slide at one octave per GLIDE seconds, CURVE 1 an exponential one that
// arrives in about GLIDE seconds whatever the distance, in between a mix.
// The knobs are smoothed per sample, so a turn never steps.
//
// Mono. 0 V = C4 (as everywhere), whatever the tuning.

#include "dsp/module.h"

enum { FW_FP_IN_CV, FW_FP_IN_MOD, FW_FP_IN_X, FW_FP_IN_Y, FW_FP_IN_TUNING, FW_FP_NUM_IN };
enum { FW_FP_OUT_PITCH, FW_FP_NUM_OUT };
enum {
    FW_FP_P_PITCH, // semitones, -48..+48
    FW_FP_P_FINE,  // cents, -100..+100
    FW_FP_P_MOD,   // MOD AMT: semitones at 10 V
    FW_FP_P_X,     // X AMT: semitones at 5 V
    FW_FP_P_Y,     // Y AMT
    FW_FP_P_GLIDE, // seconds, 0..5
    FW_FP_P_CURVE, // 0 linear .. 1 exponential
    FW_FP_P_SNAP,  // 0..1
    FW_FP_NUM_PARAMS
};

typedef struct {
    FwModule m;
    float y;     // the glided output, V
    int started; // first sample: no glide from 0 V
} FwFreePitch;

extern const FwModuleClass fw_free_pitch_class;

void fw_free_pitch_init(FwFreePitch* f, const char* label, float sample_rate);

#endif
