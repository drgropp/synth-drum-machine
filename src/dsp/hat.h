#ifndef FW_HAT_H
#define FW_HAT_H
// HAT: closed and open hi-hat (model system: dsp/drum_voice.h).
//
//   inputs : closed (trigger), open (trigger), accent (0..10 V, unpatched = full)
//   output : mono audio, ~+/-5 V
//
// Model "v1": six band-limited (PolyBLEP) square waves at inharmonic ratios
// of TUNE, plus a little noise, through a band-pass at TONE and a high-pass
// half an octave below it, with a fast attack and an exponential decay:
// CLOSED or OPEN seconds to -60 dB depending on the input that fired.
// Choke: a hit (a closed one on a ringing open hat) fades the ringing one
// out over FW_DRUM_FADE_MS with a raised-cosine curve: no click.

#include "dsp/drum_voice.h"
#include "dsp/module.h"

enum { FW_HAT_IN_CLOSED, FW_HAT_IN_OPEN, FW_HAT_IN_ACCENT, FW_HAT_NUM_IN };
enum { FW_HAT_OUT, FW_HAT_NUM_OUT };
enum {
    FW_HAT_P_TUNE,   // Hz, lowest square
    FW_HAT_P_TONE,   // Hz, band centre
    FW_HAT_P_CLOSED, // s
    FW_HAT_P_OPEN,   // s
    FW_HAT_P_DRIVE,
    FW_HAT_P_ACCENT,
    FW_HAT_P_LEVEL,
    FW_HAT_NUM_PARAMS
};
enum { FW_HAT_KIND_CLOSED, FW_HAT_KIND_OPEN };

typedef struct {
    FwModule m;
    FwDrumHost host;
    FwDrumParams snap;
    float acc_amt;
} FwHat;

extern const FwModuleClass fw_hat_class;
extern const FwDrumModel fw_hat_model_v1;

void fw_hat_init(FwHat* h, const char* label, float sample_rate, uint32_t seed);
void fw_hat_trigger(FwHat* h, float velocity, int open); // UI thread
void fw_hat_hit(FwHat* h, float velocity, int open);     // audio thread, between blocks
unsigned fw_hat_hits(const FwHat* h);

#endif
