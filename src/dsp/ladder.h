#ifndef FW_LADDER_H
#define FW_LADDER_H
// LADDER: a 4-pole transistor-ladder-style lowpass, original design.
//
// Four one-pole stages in a row, each with a soft saturating curve
// (sat(v) = v / sqrt(1 + v^2)), the fourth stage fed back to the input
// through a soft limiter: the resonance. Zero-delay feedback: every
// oversampled sample, the stages' curves are linearised around the state
// (each stage's slope sat(v)/v there) and the loop is solved exactly, as a
// linear system: no unit delay in the feedback, so the cutoff stays where
// it is set and the filter stays stable at any resonance, under audio-rate
// cutoff modulation too. The whole filter runs oversampled (ECO 2x,
// HIGH 4x: dsp/quality.h), so its curves don't alias.
//
// RES: 0 .. self-oscillation (from about 0.9 up): a sine at the cutoff,
// which follows 1 V/oct through the pitch input at KEYTRK 1 (play it).
// The feedback limiter, not the stages, holds the oscillation's level:
// a curve without memory doesn't move the pitch.
// BASS: puts back the lows the resonance takes away (unity gain at DC at
// any RES). POLES: 4 (24 dB/oct) or 2 (12 dB/oct: the second stage's
// output; the resonance still comes from the fourth).
// DRIVE: how hard the input hits the stages (up to +32 dB, half made up at the
// output in part: louder and grittier).
//
// Cutoff = CUTOFF * 2^(cv * CV AMT + pitch * KEYTRK), and ANALOG: a fixed
// cutoff / resonance offset and stage mismatch per module, plus a slow drift.

#include "dsp/analog.h"
#include "dsp/module.h"
#include "dsp/oversample.h"

enum { FW_LAD_IN_AUDIO, FW_LAD_IN_CV, FW_LAD_IN_PITCH, FW_LAD_NUM_IN };
enum { FW_LAD_OUT, FW_LAD_NUM_OUT };
enum {
    FW_LAD_P_CUTOFF,   // Hz
    FW_LAD_P_RES,      // 0..1 (self-oscillates near the top)
    FW_LAD_P_DRIVE,    // 0..1
    FW_LAD_P_BASS,     // on/off: bass compensation
    FW_LAD_P_POLES,    // 2-POLE / 4-POLE
    FW_LAD_P_CV_AMT,   // -1..1 oct/V
    FW_LAD_P_KEYTRACK, // 0..1 of the pitch input (1 = 1 V/oct)
    FW_LAD_P_ANALOG,
    FW_LAD_NUM_PARAMS
};

typedef struct {
    float s[4];       // stage states (trapezoidal integrators), internal units
    float y[4];       // the stages' last outputs (where the curves are linearised)
    float oct_prev;   // last sample's prewarped cutoff gain g (interpolated across the oversampled steps; < 0: none)
    uint32_t noise;   // a whisper of noise, so self-oscillation starts on its own
    FwOversampler os;
    FwAnalog analog;
    float drift_from;
} FwLadderVoice;

// Poly (7a): one ladder per channel, each its own analog part.
typedef struct {
    FwModule m;
    FwLadderVoice v[FW_MAX_CHANNELS];
    int n_ch;
    int force_factor; // tests: 1 = no oversampling, 2 / 4 = that factor, 0 = the quality setting
    int force_scalar; // tests: the plain C poly path even where SIMD is available
    float poly[FW_LAD_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwLadder;

extern const FwModuleClass fw_ladder_class;

void fw_ladder_init(FwLadder* f, const char* label, float sample_rate, uint32_t seed);
// RES (0..1) -> the feedback gain k (4 = the edge of self-oscillation).
float fw_ladder_k(float res);

#endif
