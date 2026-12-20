#ifndef FW_PITCH_READOUT_H
#define FW_PITCH_READOUT_H
// PITCH READOUT: a tuner for pitch CVs. Shows the pitch at its input
// (1 V/oct) as
//   - a note name and cents (12-TET at the tuning's concert A, so at
//     A = 432 Hz a 432 Hz pitch reads A4 +0),
//   - its frequency,
//   - its nearest note in the tuning (the global one, or a TUNING module
//     patched into the tuning input): the scale degree and the cents off it.
// The input is smoothed (FW_PR_SMOOTH_MS) so the numbers hold still; the
// audio thread publishes them in atomics for the panel.

#include <stdatomic.h>

#include "dsp/module.h"

#define FW_PR_SMOOTH_MS 30.0f

enum { FW_PR_IN_PITCH, FW_PR_IN_TUNING, FW_PR_NUM_IN };
enum { FW_PR_NUM_OUT = 0 };
enum { FW_PR_NUM_PARAMS = 0 };

typedef struct {
    float volts;     // the (smoothed) pitch
    float a_hz;      // the tuning's concert A
    int degree;      // its nearest tuning note's degree (-1: nothing mapped)
    int n_degrees;   // in a scale of this many
    float deg_cents; // cents off that note
    int patched;     // anything at the input
} FwPitchReading;

typedef struct {
    FwModule m;
    float v;
    float coeff;
    int primed;
    atomic_uint ui_volts, ui_a, ui_cents; // float bits
    atomic_int ui_degree, ui_n, ui_patched;
} FwPitchReadout;

extern const FwModuleClass fw_pitch_readout_class;

void fw_pitch_readout_init(FwPitchReadout* p, const char* label, float sample_rate);
// Any thread: the latest reading.
FwPitchReading fw_pitch_readout_get(const FwPitchReadout* p);

// The 12-TET note nearest a pitch, at concert A = a_hz: its name with the
// octave ("A4", "C#3") and the cents off it (-50 .. +50).
void fw_pitch_name(float volts, float a_hz, char* name, int len, float* cents);
// The frequency of a pitch (1 V/oct, 0 V = C4 = 261.63 Hz).
float fw_pitch_hz(float volts);

#endif
