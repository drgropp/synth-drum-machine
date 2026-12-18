#ifndef FW_LFO_H
#define FW_LFO_H
// LFO: low-frequency oscillator.
//
//   inputs : clock (quarter notes, e.g. CLOCK.clock), reset (rising edge:
//            back to PHASE), rate (CV, 1 V/oct on RATE)
//   output : out, +/-5 V (BIPOLAR on) or 0..10 V
//
// SHAPE: sine, triangle, saw (rising), square, random smooth (a new random
// value every cycle, glided to with a cosine curve), random stepped (a new
// value every cycle, held).
//
// Rate: RATE in Hz (times 2^(rate CV)), or, with SYNC on and the clock input
// patched, one cycle per DIV (1/16 note .. 4 bars) at the tempo measured
// between clock pulses. Every clock pulse also puts the phase where it
// belongs for the number of beats counted since the last reset, so a synced
// LFO never drifts from the beat. Before the second pulse (no tempo yet) the
// LFO runs at RATE.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/rng.h"

enum { FW_LFO_IN_CLOCK, FW_LFO_IN_RESET, FW_LFO_IN_RATE, FW_LFO_NUM_IN };
enum { FW_LFO_OUT, FW_LFO_NUM_OUT };
enum {
    FW_LFO_P_RATE,
    FW_LFO_P_SHAPE,
    FW_LFO_P_SYNC,
    FW_LFO_P_DIV,
    FW_LFO_P_PHASE,
    FW_LFO_P_BIPOLAR,
    FW_LFO_P_CHANNELS,   // 7a: at least this many channels (poly inputs can make it more)
    FW_LFO_P_POLY_PHASE, // 7a: FW_LFO_PP_*: how the channels' phases differ
    FW_LFO_NUM_PARAMS
};
// POLY PHASE: SAME (every channel in step), SPREAD (channel c of n a c/n
// cycle later), RANDOM (each channel a fixed offset from the seed).
// Channel 1 is never offset.
enum { FW_LFO_PP_SAME, FW_LFO_PP_SPREAD, FW_LFO_PP_RANDOM };
enum { FW_LFO_SINE, FW_LFO_TRI, FW_LFO_SAW, FW_LFO_SQUARE, FW_LFO_RND_SMOOTH, FW_LFO_RND_STEP, FW_LFO_NUM_SHAPES };
#define FW_LFO_NUM_DIVS 7 // 1/16, 1/8, 1/4, 1/2, 1 bar, 2 bars, 4 bars

typedef struct {
    double phase;        // cycles, [0, 1)
    int clock_high, reset_high;
    int64_t last_edge;   // sample of the last clock pulse, -1 = none
    double beat_len;     // samples per beat (measured), 0 = unknown
    int64_t beats;       // clock pulses since reset
    float rnd_prev, rnd_cur;
    FwRng rng;
    float rand_phase;    // POLY PHASE RANDOM's offset, cycles
} FwLfoVoice;

// Poly (7a): one LFO per channel (channel 1 the original).
typedef struct {
    FwModule m;
    FwLfoVoice v[FW_MAX_CHANNELS];
    int64_t now;         // samples processed
    int n_ch;
    atomic_uint level_bits; // last output of channel 1 (float bits), for the panel light
    float poly[FW_LFO_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwLfo;

extern const FwModuleClass fw_lfo_class;

void fw_lfo_init(FwLfo* l, const char* label, float sample_rate, uint32_t seed);

// Beats per cycle of division i (0.25 for 1/16 .. 16 for 4 bars).
double fw_lfo_div_beats(int i);
// The shape at phase p in [0, 1), -1..1 (random shapes not included).
float fw_lfo_shape(int shape, double p);
// Last output in volts (any thread).
float fw_lfo_level(const FwLfo* l);

#endif
