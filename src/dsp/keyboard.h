#ifndef FW_KEYBOARD_H
#define FW_KEYBOARD_H
// Keyboard: note events -> 1 V/oct pitch, gate, trigger, velocity and mod
// wheel CVs. Mono, last-note priority (releasing the newest key falls back
// to the newest still held). The MIDI-to-CV converter of the patch.
//
// Notes are MIDI note numbers 0..127; 60 = C4 = 0 V (at OCTAVE 0).
// The note/bend/mod calls run on the audio thread, between blocks: the
// engine's MIDI router calls them at the exact sample an event is due
// (tests call them directly between renders). Every note source - MIDI
// device, computer keys, on-screen piano - arrives through that one path.
//
// RETRIG on : every new key fires a trigger (envelopes restart).
// RETRIG off: legato, only the first key of a phrase triggers.
// BEND      : pitch-bend range in semitones (+/-), 2 by default.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"

#define FW_KB_MAX_HELD 16

enum { FW_KB_NUM_IN = 0 };
enum {
    FW_KB_OUT_PITCH, // 1 V/oct, bend included
    FW_KB_OUT_GATE,  // 0 / 10 V
    FW_KB_OUT_TRIG,  // 2 ms pulse per new note
    FW_KB_OUT_VEL,   // 0..10 V, velocity of the newest note
    FW_KB_OUT_MOD,   // 0..10 V, mod wheel (smoothed)
    FW_KB_NUM_OUT
};
enum { FW_KB_P_OCTAVE, FW_KB_P_GLIDE, FW_KB_P_RETRIG, FW_KB_P_BEND, FW_KB_NUM_PARAMS };

typedef struct {
    FwModule m;
    uint8_t held[FW_KB_MAX_HELD]; // held notes, oldest first
    int n_held;
    float vel;           // 0..1, newest note-on
    float bend, bend_now; // -1..1 target and smoothed
    float mod, mod_now;   // 0..1 target and smoothed
    float bend_coeff, mod_coeff;
    float pitch_now;     // glided pitch (V, before octave and bend)
    int trig_remaining;  // samples of trigger pulse left
    atomic_int sounding; // newest held note, -1 if none (for the UI)
} FwKeyboard;

extern const FwModuleClass fw_keyboard_class;

void fw_keyboard_init(FwKeyboard* k, const char* label, float sample_rate);

// --- audio thread (between blocks) ---
void fw_keyboard_note_on(FwKeyboard* k, int note, float velocity); // velocity 0..1
void fw_keyboard_note_off(FwKeyboard* k, int note);
void fw_keyboard_all_off(FwKeyboard* k);
void fw_keyboard_bend(FwKeyboard* k, float amount); // -1..+1
void fw_keyboard_mod(FwKeyboard* k, float amount);  // 0..1

// --- any thread ---
int fw_keyboard_sounding(const FwKeyboard* k);

#endif
