#ifndef FW_CHORUS_H
#define FW_CHORUS_H
// CHORUS: a stereo chorus in the manner of bucket-brigade (BBD) units.
//
//   inputs : l, r (r unpatched: copies l)
//   outputs: l, r
//   knobs  : RATE, DEPTH, MIX, MODE
//
// The wet path is what a BBD chip does to a sound: the mono sum through an
// anti-aliasing low-pass, a short delay swept by a triangle LFO, a
// reconstruction low-pass, and the chip's soft saturation (oversampled:
// dsp/saturator.h), with a faint hiss. Two modes:
//   SOFT  one delay per side, the right swept in opposite phase to the
//         left (7 ms +/- up to 3.5 ms): the gentle, wide classic.
//   DEEP  three delays swept 120 degrees apart (12 ms +/- up to 6 ms,
//         1.6x the rate), mixed into both sides: thicker and more seasick.
// MIX: 0 = dry, 1 = dry and wet at equal level (a chorus is a blend).

#include "dsp/module.h"
#include "dsp/saturator.h"
#include "dsp/rng.h"

#define FW_CHO_LEN 2048 // samples of delay line (42 ms at 48 kHz)

enum { FW_CHO_IN_L, FW_CHO_IN_R, FW_CHO_NUM_IN };
enum { FW_CHO_OUT_L, FW_CHO_OUT_R, FW_CHO_NUM_OUT };
enum { FW_CHO_P_RATE, FW_CHO_P_DEPTH, FW_CHO_P_MIX, FW_CHO_P_MODE, FW_CHO_NUM_PARAMS };

typedef struct {
    FwModule m;
    float buf[FW_CHO_LEN];
    int pos;
    double phase;
    float pre1, pre2, post_l1, post_l2, post_r1, post_r2; // 2-pole low-passes (two one-poles each)
    FwSat sat_l, sat_r;
    FwRng rng;
    float hiss; // the BBD's noise floor, volts rms (tests may set 0)
} FwChorus;

extern const FwModuleClass fw_chorus_class;
void fw_chorus_init(FwChorus* c, const char* label, float sample_rate, uint32_t seed);

#endif
