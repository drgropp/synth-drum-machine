#ifndef FW_MIDI_LEARN_H
#define FW_MIDI_LEARN_H
// MIDI learn: controller (channel + CC number) -> knob mappings, where a
// knob is (module id, param index). Module ids are the patch's stable ids,
// so mappings survive modules being added, removed or reordered, and are
// saved in the patch file.
//
// The table is a fixed array of entries, each one 64-bit atomic word, so the
// UI thread (arm, clear, load) and the audio thread (capture, look up) share
// it without locks or torn entries. One controller may drive several knobs;
// each knob listens to at most one controller.
//
// Learn: the UI arms a knob; the next CC that reaches the audio thread is
// captured for it (on whatever channel it came) and disarms learning.

#include <stdatomic.h>
#include <stdint.h>

#define FW_LEARN_MAX 256 // mappings

// Not a module: the top bar's PLAY buttons (MIDI-learnable). A CC mapped to
// one steps PLAY when it goes up past 63.
#define FW_LEARN_ID_PLAY 0x3FFFFFFF
enum { FW_LEARN_PLAY_NEXT, FW_LEARN_PLAY_PREV };

typedef struct {
    int id;    // module id
    int param; // param index
} FwLearnTarget;

typedef struct {
    _Atomic uint64_t map[FW_LEARN_MAX]; // 0 = free
    _Atomic uint64_t armed;             // 0 = not learning, else packed target
    atomic_uint version;                // bumped on every change (UI marks the patch modified)
} FwMidiLearn;

void fw_learn_init(FwMidiLearn* l);

// --- UI thread ---
void fw_learn_arm(FwMidiLearn* l, int id, int param);
void fw_learn_cancel(FwMidiLearn* l);
// 1 and fills *t if a knob is armed.
int fw_learn_armed(const FwMidiLearn* l, FwLearnTarget* t);
int fw_learn_set(FwMidiLearn* l, int id, int param, int channel, int cc); // 0, or -1 if full / invalid
void fw_learn_clear(FwMidiLearn* l, int id, int param);
void fw_learn_clear_module(FwMidiLearn* l, int id);
void fw_learn_clear_all(FwMidiLearn* l);
unsigned fw_learn_version(const FwMidiLearn* l);

// --- any thread ---
// 1 and fills channel/cc if the knob is mapped.
int fw_learn_get(const FwMidiLearn* l, int id, int param, int* channel, int* cc);
// Entry i of the table (for saving): 1 if used.
int fw_learn_entry(const FwMidiLearn* l, int i, FwLearnTarget* t, int* channel, int* cc);

// --- audio thread ---
// A controller moved: capture it if learning is armed, then write the knobs
// it drives into out (up to max). Returns how many.
int fw_learn_cc(FwMidiLearn* l, int channel, int cc, FwLearnTarget* out, int max);
// Whether any knob listens to this controller.
int fw_learn_uses(const FwMidiLearn* l, int channel, int cc);

#endif
