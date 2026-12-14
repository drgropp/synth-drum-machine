#ifndef FW_KEYBOARD_H
#define FW_KEYBOARD_H
// Keyboard: note events -> 1 V/oct pitch + gate + trigger. Mono, last-note
// priority (releasing the newest key falls back to the newest still held).
//
// Notes are numbered 0..FW_KB_NOTES-1, 0 = C3, 12 = C4 (0 V at OCTAVE 0),
// 24 = C5. The UI thread calls fw_keyboard_note_on/off, which push into a
// lock-free ring; the audio thread drains it at the start of each block.
//
// RETRIG on : every new key fires a trigger (envelopes restart).
// RETRIG off: legato, only the first key of a phrase triggers.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/spsc_ring.h"

#define FW_KB_NOTES 25
#define FW_KB_EVENT_CAP 128

enum { FW_KB_NUM_IN = 0 };
enum { FW_KB_OUT_PITCH, FW_KB_OUT_GATE, FW_KB_OUT_TRIG, FW_KB_NUM_OUT };
enum { FW_KB_P_OCTAVE, FW_KB_P_GLIDE, FW_KB_P_RETRIG, FW_KB_NUM_PARAMS };

typedef struct {
    FwModule m;
    FwRing events;
    uint32_t event_storage[FW_KB_EVENT_CAP];
    int8_t held[FW_KB_NOTES]; // held notes, oldest first
    int n_held;
    float pitch_now;    // glided pitch (V, before octave)
    int trig_remaining; // samples of trigger pulse left
    atomic_int sounding; // newest held note, -1 if none (for the UI)
} FwKeyboard;

extern const FwModuleClass fw_keyboard_class;

void fw_keyboard_init(FwKeyboard* k, const char* label, float sample_rate);

// --- UI thread (lock-free) ---
void fw_keyboard_note_on(FwKeyboard* k, int note);
void fw_keyboard_note_off(FwKeyboard* k, int note);
void fw_keyboard_all_off(FwKeyboard* k);
int fw_keyboard_sounding(const FwKeyboard* k);

#endif
