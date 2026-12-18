#ifndef FW_POLY_UTILS_H
#define FW_POLY_UTILS_H
// Polyphony utilities (7a; dsp/module.h has the cable rules).
//
// MERGE: up to 16 mono cables -> one poly cable. Input k is channel k.
//   CHANNELS 0 = auto: as many channels as the highest patched input;
//   1..16: exactly that many (unpatched inputs: 0 V). A poly cable into an
//   input gives its channel 1 (the mono-module rule).
//
// SPLIT: one poly cable -> 16 mono outputs, channel k on output k; outputs
//   past the cable's channel count are 0 V.
//
// POLY SUM: a poly cable -> mono and stereo. `mono` is every channel summed
//   (x LEVEL); `l` / `r` place each channel in the stereo field
//   (equal-power, centre = the mono level on both sides): by the `pan`
//   input when it is patched (poly, -5..+5 V; MIDI-CV's pan, unison
//   SPREAD), else spread out by channel (channel 1 left ... the last right),
//   SPREAD scaling either (0 = all centre).

#include "dsp/module.h"

enum { FW_MERGE_NUM_IN = FW_MAX_CHANNELS };
enum { FW_MERGE_OUT, FW_MERGE_NUM_OUT };
enum { FW_MERGE_P_CHANNELS, FW_MERGE_NUM_PARAMS };

typedef struct {
    FwModule m;
    float poly[FW_MERGE_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwMerge;

enum { FW_SPLIT_IN, FW_SPLIT_NUM_IN };
enum { FW_SPLIT_NUM_OUT = FW_MAX_CHANNELS };
enum { FW_SPLIT_NUM_PARAMS = 0 };

typedef struct {
    FwModule m;
    atomic_int channels; // of the input, for the panel
} FwSplit;

enum { FW_PSUM_IN, FW_PSUM_IN_PAN, FW_PSUM_NUM_IN };
enum { FW_PSUM_OUT_MONO, FW_PSUM_OUT_L, FW_PSUM_OUT_R, FW_PSUM_NUM_OUT };
enum { FW_PSUM_P_LEVEL, FW_PSUM_P_SPREAD, FW_PSUM_NUM_PARAMS };

typedef struct {
    FwModule m;
    atomic_int channels; // of the input, for the panel
} FwPolySum;

extern const FwModuleClass fw_merge_class, fw_split_class, fw_poly_sum_class;

void fw_merge_init(FwMerge* x, const char* label, float sample_rate);
void fw_split_init(FwSplit* x, const char* label, float sample_rate);
void fw_poly_sum_init(FwPolySum* x, const char* label, float sample_rate);

// POLY SUM's equal-power gains for a place p in [-1, 1] (centre: both 1).
void fw_poly_pan(float p, float* gl, float* gr);
int fw_split_channels(const FwSplit* x);
int fw_poly_sum_channels(const FwPolySum* x);

#endif
