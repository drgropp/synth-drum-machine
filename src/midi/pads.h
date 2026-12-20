#ifndef FW_PADS_H
#define FW_PADS_H
// PADS: 16 finger drum pads in a 4x4 grid.
//
// Pads are numbered 1-16 from the bottom-left, left to right, bottom to top
// (pad 1 bottom-left, pad 16 top-right). They are hit three ways, all
// landing in the same place on the audio thread:
//   - the mouse on the panel and the numeric keypad (UI thread):
//     fw_pads_press / fw_pads_release, lock-free;
//   - MIDI: a note-on of a pad's note on CHANNEL (0 = omni) hits it, its
//     note-off releases it. Pad notes are claimed, so they never also play a
//     MIDI-CV.
//   - a game controller (midi/gamepad.h, when a GAMEPAD's TO PADS is on):
//     its 8 hit buttons play pads 1-8 at KEY VEL, full with R2 held past
//     halfway; held buttons note-repeat like held pads.
//
//   inputs : clock (CLOCK.16th: one 16th note per rising edge, for note
//            repeat and live record), reset (CLOCK.reset: the next clock edge
//            is the downbeat, as for the sequencers; see dsp/seq_transport.h)
//   outputs: trigN (2 ms trigger) and accN (velocity as 0..10 V, held until
//            the pad's next hit) for pads 1-8. Pads 9-16 have no jacks: they
//            reach the drums through DRUM SEQ (each pad may record into a
//            DRUM SEQ track, below).
//
// Note repeat: with REPEAT on a rate, a held pad hits again on every
// clock-synced grid point of that rate (1/8, 1/16, 1/32 and their triplets),
// measured from the clock edges: 1/16 lands on the edges, 1/32 halfway, the
// triplets on thirds, all aligned to the beat (4 edges from reset). A grid
// point closer than half an interval to the pad's last hit is skipped (no
// flam right after the press). No clock running: no repeats.
//
// Live record: every hit is logged with its position on the clock grid
// (16th steps since reset + the fraction of the step) in a lock-free ring
// the UI drains (fw_pads_next_event). With RECORD on, the UI writes each hit
// into the DRUM SEQ (rack/pads.h): at the nearest step with QUANTIZE on, the
// step playing with it off.
//
// MIDI learn per pad: fw_pads_learn_arm(pad); the next note-on, on any
// channel, is reported by fw_pads_take_learned and the UI stores it, and
// moves CHANNEL to that channel unless CHANNEL is omni (undoable).
//
// Data words (dsp/module.h), one per pad: bits 0-6 the MIDI note, bits 8-10
// the DRUM SEQ track it records into (0 = none, 1-6).

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/seq_transport.h"

struct FwMidiMsg;

#define FW_PADS_N 16
#define FW_PADS_JACKS 8   // pads with trig / acc outputs
#define FW_PADS_EVENTS 64 // hit log ring (power of two)
#define FW_PADS_TRIG_MS 2.0f

enum { FW_PADS_IN_CLOCK, FW_PADS_IN_RESET, FW_PADS_NUM_IN };
#define FW_PADS_OUT_TRIG(k) (2 * (k))
#define FW_PADS_OUT_ACC(k) (2 * (k) + 1)
#define FW_PADS_NUM_OUT (2 * FW_PADS_JACKS)
enum {
    FW_PADS_P_CHANNEL,  // MIDI channel, 0 = omni (default 10)
    FW_PADS_P_KEY_VEL,  // velocity of numpad hits, 1..127
    FW_PADS_P_REPEAT,   // FW_PADS_REPEAT_*
    FW_PADS_P_RECORD,   // live record into the DRUM SEQ, on/off
    FW_PADS_P_QUANTIZE, // record at the nearest step (on) or the step playing (off)
    FW_PADS_P_FREE,     // milestone 9: record off the grid (the nearest step + the hit's own timing as its nudge)
    FW_PADS_NUM_PARAMS
};
enum {
    FW_PADS_REPEAT_OFF,
    FW_PADS_REPEAT_8,
    FW_PADS_REPEAT_16,
    FW_PADS_REPEAT_32,
    FW_PADS_REPEAT_8T,
    FW_PADS_REPEAT_16T,
    FW_PADS_REPEAT_32T,
    FW_PADS_REPEAT_COUNT
};

// Repeat interval in 1/6ths of a 16th note (so triplets are whole numbers):
// 1/8 = 12, 1/16 = 6, 1/32 = 3, 1/8T = 8, 1/16T = 4, 1/32T = 2. 0 = off.
int fw_pads_repeat_units(int repeat);

static inline int fw_pads_note(uint32_t w) { return (int)(w & 0x7Fu); }
static inline int fw_pads_track(uint32_t w) { return (int)((w >> 8) & 7u); }
static inline uint32_t fw_pads_word(int note, int track) {
    note = note < 0 ? 0 : note > 127 ? 127 : note;
    track = track < 0 ? 0 : track > 6 ? 6 : track;
    return (uint32_t)note | (uint32_t)track << 8;
}
// Defaults: General MIDI drum notes (pad 1 kick 36, 2 snare 38, 3 closed
// hat 42, 4 open hat 46, ...); pads 1-6 record into DRUM SEQ tracks 1-6.
uint32_t fw_pads_default_word(int pad);

typedef struct {
    int pad;          // 0..15
    int velocity;     // 1..127
    int repeat;       // 1 = a note-repeat hit
    int has_pos;      // 0 = the clock wasn't running (nothing to record onto)
    int64_t step;     // 16th steps since reset (the transport's bar_step) ...
    float frac;       // ... + this fraction of a step, 0..1
} FwPadsEvent;

typedef struct {
    FwModule m;
    atomic_uint data[FW_PADS_N];
    FwSeqTransport tr;
    // audio thread
    int midi_held[FW_PADS_N];
    int pend_vel[FW_PADS_N];   // MIDI hits waiting for the next process()
    unsigned seen_press[FW_PADS_N];
    int vel[FW_PADS_N];        // velocity of the pad's last press (repeats use it)
    int64_t last_hit[FW_PADS_N];
    int64_t prev_cell;         // repeat grid cell of the previous sample
    int prev_units;
    int trig_left[FW_PADS_JACKS];
    int gap[FW_PADS_JACKS];
    float acc_v[FW_PADS_JACKS];
    // UI thread -> audio thread
    atomic_uint ui_press[FW_PADS_N]; // press counter (a press and release between blocks still hits)
    atomic_int ui_press_vel[FW_PADS_N];
    atomic_int ui_down[FW_PADS_N];
    atomic_int learn_pad;            // -1 = not learning
    atomic_int learned;              // (channel << 16 | pad << 8 | note) + 1, 0 = nothing new
    // audio thread -> UI
    atomic_uint hits[FW_PADS_N];
    atomic_int last_vel[FW_PADS_N];
    FwPadsEvent ev[FW_PADS_EVENTS];
    atomic_uint ev_head, ev_tail;
} FwPads;

extern const FwModuleClass fw_pads_class;

void fw_pads_init(FwPads* p, const char* label, float sample_rate);
int fw_pads_midi(FwModule* m, const struct FwMidiMsg* msg);

// UI thread: hit / hold and release a pad (velocity 1..127).
void fw_pads_press(FwPads* p, int pad, int velocity);
void fw_pads_release(FwPads* p, int pad);
// UI thread: arm MIDI learn for a pad (-1 cancels); take the learned note.
void fw_pads_learn_arm(FwPads* p, int pad);
int fw_pads_learning(const FwPads* p); // the pad armed, -1 if none
// Returns 1 and the pad, note and channel (1-16) if a note was learned since
// the last call.
int fw_pads_take_learned(FwPads* p, int* pad, int* note, int* channel);
// UI thread: the next logged hit; 0 when there is none.
int fw_pads_next_event(FwPads* p, FwPadsEvent* out);

// Any thread (panel lights).
unsigned fw_pads_hits(const FwPads* p, int pad);
int fw_pads_last_velocity(const FwPads* p, int pad);

#endif
