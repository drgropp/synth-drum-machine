#ifndef FW_MIDI_CV_H
#define FW_MIDI_CV_H
// MIDI-CV: MIDI notes on its CHANNEL -> 1 V/oct pitch, gate, retrigger,
// velocity, pitch bend and mod wheel CVs. Mono, last-note priority
// (releasing the newest key falls back to the newest still held).
//
// Notes are MIDI note numbers 0..127; 60 = C4 = 0 V (at OCTAVE 0).
// MIDI arrives through cls->midi on the audio thread, between blocks, at
// the exact sample it is due (every note source - MIDI device, computer
// keys, on-screen piano - takes that one path). The note/bend/mod calls
// below do the same work directly (tests).
//
// It handles: note on/off (velocity 0 = off), pitch bend, CC 1 (mod
// wheel), CC 120 / 123 (all notes off). CHANNEL 0 = omni.
//
// RETRIG on : every new key fires a trigger (envelopes restart).
// RETRIG off: legato, only the first key of a phrase triggers.
// BEND      : pitch-bend range in semitones (+/-), 2 by default. The pitch
//             output includes the bend; the bend output is the bend alone
//             (+/-5 V).

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"

#define FW_MCV_MAX_HELD 16

enum { FW_MCV_NUM_IN = 0 };
enum {
    FW_MCV_OUT_PITCH, // 1 V/oct, bend included
    FW_MCV_OUT_GATE,  // 0 / 10 V
    FW_MCV_OUT_TRIG,  // retrigger: 2 ms pulse per new note
    FW_MCV_OUT_VEL,   // 0..10 V, velocity of the newest note
    FW_MCV_OUT_MOD,   // 0..10 V, mod wheel (smoothed)
    FW_MCV_OUT_BEND,  // -5..+5 V, pitch bend (smoothed)
    FW_MCV_NUM_OUT
};
// LISTEN: PLAY (0) = notes only while the top bar's PLAY is SYNTH (the
// instrument this module is); OWN (1) = always, on CHANNEL (layers, splits).
enum { FW_MCV_P_OCTAVE, FW_MCV_P_GLIDE, FW_MCV_P_RETRIG, FW_MCV_P_BEND, FW_MCV_P_CHANNEL, FW_MCV_P_LISTEN, FW_MCV_NUM_PARAMS };

typedef struct {
    FwModule m;
    uint8_t held[FW_MCV_MAX_HELD]; // held notes, oldest first
    int n_held;
    float vel;           // 0..1, newest note-on
    float bend, bend_now; // -1..1 target and smoothed
    float mod, mod_now;   // 0..1 target and smoothed
    float bend_coeff, mod_coeff;
    float pitch_now;     // glided pitch (V, before octave and bend)
    int trig_remaining;  // samples of trigger pulse left
    atomic_int sounding; // newest held note, -1 if none (for the UI)
} FwMidiCv;

extern const FwModuleClass fw_midi_cv_class;

void fw_midi_cv_init(FwMidiCv* k, const char* label, float sample_rate);

// --- audio thread (between blocks) ---
// One MIDI message (what cls->midi does). Always returns 0 (claims nothing).
int fw_midi_cv_midi(FwModule* m, const struct FwMidiMsg* msg);
void fw_midi_cv_note_on(FwMidiCv* k, int note, float velocity); // velocity 0..1
void fw_midi_cv_note_off(FwMidiCv* k, int note);
void fw_midi_cv_all_off(FwMidiCv* k);
void fw_midi_cv_bend(FwMidiCv* k, float amount); // -1..+1
void fw_midi_cv_mod(FwMidiCv* k, float amount);  // 0..1

// --- any thread ---
int fw_midi_cv_sounding(const FwMidiCv* k);

#endif
