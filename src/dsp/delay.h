#ifndef FW_DELAY_H
#define FW_DELAY_H
// DELAY: a tape-style stereo delay.
//
//   inputs : l, r (r unpatched: copies l), clock (beats from a CLOCK), time
//            (CV: +1 V doubles the time)
//   outputs: l, r
//   knobs  : TIME (free, 20 ms .. 2.5 s), SYNC + DIV (the time from the
//            clock: 1/16 .. 1 bar, dotted and triplet eighths), FEEDBACK
//            (0 .. 110%), TONE (the loop's low-pass: dark .. open), WOW
//            (tape wow + flutter), PING (ping-pong), MIX
//
// The loop: what goes onto the "tape" is the input plus the filtered
// repeats, through a soft saturator (oversampled: ECO 2x, HIGH 4x), so
// FEEDBACK past 100% builds up into saturated self-oscillation that stays
// bounded (by the saturator's ceiling, FW_DLY_CEILING_V) instead of
// running away. The oversampler's delay is taken off the read position,
// so the echoes land exactly on TIME. Time changes glide like a tape
// machine's (the pitch bends while the delay moves). A 40 Hz high-pass in
// the loop keeps the repeats from piling up rumble or DC.
//
// PING on: the mono sum goes into the left line only and each line feeds
// the other, so the echoes alternate left, right, left ...
//
// Synced: the time is DIV x the beat, measured between clock pulses (one
// per beat, like the CLOCK's clock output); a time longer than the tape
// halves until it fits.

#include "dsp/module.h"
#include "dsp/oversample.h"
#include "dsp/rng.h"
#include "dsp/drift.h"

#define FW_DLY_LEN 131072 // per channel: 2.73 s at 48 kHz
#define FW_DLY_MAX_S 2.5f
#define FW_DLY_CEILING_V 7.0f
#define FW_DLY_NUM_DIVS 8

enum { FW_DLY_IN_L, FW_DLY_IN_R, FW_DLY_IN_CLOCK, FW_DLY_IN_TIME, FW_DLY_NUM_IN };
enum { FW_DLY_OUT_L, FW_DLY_OUT_R, FW_DLY_NUM_OUT };
enum {
    FW_DLY_P_TIME,
    FW_DLY_P_SYNC,
    FW_DLY_P_DIV,
    FW_DLY_P_FEEDBACK,
    FW_DLY_P_TONE,
    FW_DLY_P_WOW,
    FW_DLY_P_PING,
    FW_DLY_P_MIX,
    FW_DLY_NUM_PARAMS
};

typedef struct {
    float buf[FW_DLY_LEN];
    FwOversampler os;
    float lp, hp_x1, hp_y1; // loop filters
} FwDelayLine;

typedef struct {
    FwModule m;
    FwDelayLine line[2];
    int pos;
    double delay_now;   // samples, gliding to the target
    int clock_high;
    double since_clock; // samples since the last clock pulse
    double beat_len;    // samples per beat (0 until two pulses were seen)
    double wow_phase, flutter_phase;
    FwDrift wow_drift;
    float glide_c;
    float latency;      // of the loop saturator, samples (follows the quality)
    int factor;
} FwDelay;

extern const FwModuleClass fw_delay_class;
void fw_delay_init(FwDelay* d, const char* label, float sample_rate, uint32_t seed);
// DIV index -> beats (1/16 = 0.25 ... 1 bar = 4).
double fw_delay_div_beats(int i);
// The delay time the knobs and clock ask for, seconds (as the audio
// thread computes it at the block start).
double fw_delay_target_s(const FwDelay* d);

#endif
