#ifndef FW_SNARE_H
#define FW_SNARE_H
// SNARE: a snare-drum voice (model system: dsp/drum_voice.h).
//
//   inputs : trig (rising edge > 2 V), accent (0..10 V, unpatched = full),
//            pitch (1 V/oct on TUNE)
//   output : mono audio, ~+/-5 V
//
// Model "v1": a body of two sine modes (1 : 1.59) whose pitch drops from
// +60% to TUNE over ~12 ms, decaying over BODY, plus white noise through a
// band (COLOR .. 4 x COLOR) decaying over SNAP: the wires. TONE balances
// body (0) against wires (1). DRIVE runs 2x oversampled.

#include "dsp/drum_voice.h"
#include "dsp/module.h"

enum { FW_SNARE_IN_TRIG, FW_SNARE_IN_ACCENT, FW_SNARE_IN_PITCH, FW_SNARE_NUM_IN };
enum { FW_SNARE_OUT, FW_SNARE_NUM_OUT };
enum {
    FW_SNARE_P_TUNE,  // Hz
    FW_SNARE_P_TONE,  // body .. wires
    FW_SNARE_P_BODY,  // s, body decay to -60 dB
    FW_SNARE_P_SNAP,  // s, wire decay to -60 dB
    FW_SNARE_P_COLOR, // Hz, low edge of the wire band
    FW_SNARE_P_DRIVE,
    FW_SNARE_P_ACCENT,
    FW_SNARE_P_LEVEL,
    FW_SNARE_NUM_PARAMS
};

typedef struct {
    FwModule m;
    FwDrumHost host;
    FwDrumParams snap;
    float acc_amt;
} FwSnare;

extern const FwModuleClass fw_snare_class;
extern const FwDrumModel fw_snare_model_v1;

void fw_snare_init(FwSnare* s, const char* label, float sample_rate, uint32_t seed);
void fw_snare_trigger(FwSnare* s, float velocity);        // UI thread
void fw_snare_hit(FwSnare* s, float velocity);            // audio thread, between blocks
unsigned fw_snare_hits(const FwSnare* s);

#endif
