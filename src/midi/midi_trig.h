#ifndef FW_MIDI_TRIG_H
#define FW_MIDI_TRIG_H
// MIDI-TRIG: one MIDI note (NOTE on CHANNEL, 0 = omni) -> a 2 ms trigger
// and an accent CV (velocity, 0..10 V). Drums play from it, e.g. the kick.
//
// It claims its note: a note it answers to never reaches the MIDI-CV
// modules (so a kick note on an omni synth channel only hits the kick).
//
// Thru inputs: `trig` and `accent` pass straight through when no MIDI hit
// is sounding, so a clock and MIDI can drive one trigger input (an input
// takes one cable). While its own 2 ms pulse is high, the outputs carry
// that hit. A hit that lands while the thru trigger is already high first
// drops the output low for one sample, so no hit is ever swallowed.

#include <stdatomic.h>

#include "dsp/module.h"

struct FwMidiMsg;

enum { FW_MTRIG_IN_TRIG, FW_MTRIG_IN_ACCENT, FW_MTRIG_NUM_IN };
enum { FW_MTRIG_OUT_TRIG, FW_MTRIG_OUT_ACCENT, FW_MTRIG_NUM_OUT };
enum { FW_MTRIG_P_NOTE, FW_MTRIG_P_CHANNEL, FW_MTRIG_NUM_PARAMS };

typedef struct {
    FwModule m;
    int pulse;     // samples of MIDI trigger left
    int gap;       // emit one low sample before the pulse
    float accent;  // velocity of the current hit, volts
    float last_out;
    atomic_uint hits; // rising edges of the trig output (UI light)
} FwMidiTrig;

extern const FwModuleClass fw_midi_trig_class;

void fw_midi_trig_init(FwMidiTrig* t, const char* label, float sample_rate);
int fw_midi_trig_midi(FwModule* m, const struct FwMidiMsg* msg);
unsigned fw_midi_trig_hits(const FwMidiTrig* t); // any thread

#endif
