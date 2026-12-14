#ifndef FW_MIDI_LEARN_H
#define FW_MIDI_LEARN_H
// MIDI learn: controller (channel + CC number) -> knob mappings.
//
// One slot per possible param: slot = module index in the rack *
// FW_MAX_PARAMS + param index. Each slot is one atomic word, so the UI
// thread (arm, clear, load) and the audio thread (capture, look up) share
// the table without locks or torn entries. One controller may drive several
// knobs; each knob listens to at most one controller.
//
// Learn: the UI arms a slot; the next CC that reaches the audio thread is
// captured for it (on whatever channel it came) and disarms learning.

#include <stdatomic.h>

#include "dsp/module.h"
#include "dsp/rack.h"

#define FW_LEARN_SLOTS (FW_RACK_MAX * FW_MAX_PARAMS)
#define FW_LEARN_NONE (-1)

typedef struct {
    atomic_uint map[FW_LEARN_SLOTS]; // 0 = unmapped, else 0x10000 | (ch-1) << 8 | cc
    atomic_int armed;                // slot waiting for a controller, or FW_LEARN_NONE
    atomic_uint version;             // bumped on every change (UI saves settings)
} FwMidiLearn;

void fw_learn_init(FwMidiLearn* l);
static inline int fw_learn_slot(int module_index, int param_index) {
    return module_index * FW_MAX_PARAMS + param_index;
}

// --- UI thread ---
void fw_learn_arm(FwMidiLearn* l, int slot);
void fw_learn_cancel(FwMidiLearn* l);
int fw_learn_armed(const FwMidiLearn* l);
void fw_learn_set(FwMidiLearn* l, int slot, int channel, int cc); // channel 1..16
void fw_learn_clear(FwMidiLearn* l, int slot);
void fw_learn_clear_all(FwMidiLearn* l);
unsigned fw_learn_version(const FwMidiLearn* l);

// --- any thread ---
// 1 and fills channel/cc if the slot is mapped.
int fw_learn_get(const FwMidiLearn* l, int slot, int* channel, int* cc);

// --- audio thread ---
// A controller moved: capture it if learning is armed, then write the slots
// it drives into out (up to max). Returns how many.
int fw_learn_cc(FwMidiLearn* l, int channel, int cc, int* out, int max);
// Whether any knob listens to this controller.
int fw_learn_uses(const FwMidiLearn* l, int channel, int cc);

#endif
