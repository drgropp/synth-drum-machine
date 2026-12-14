#ifndef FW_MIDI_DEMO_H
#define FW_MIDI_DEMO_H
// The built-in MIDI test player: a 4-bar loop as a raw MIDI byte stream, so
// the whole MIDI path can be exercised without a MIDI keyboard. The platform
// layer offers it as an input port ("Fernwire test player") and feeds its
// bytes through the same parser as a real device.
//
// Per clock tick (24 per beat) it emits: Start (first tick only), a clock
// tick, and the music on that tick:
//   - a synth bass line on channel 1, written with running status and
//     note-on velocity 0 as note-off, with alternating accents,
//   - the mod wheel (CC 1) sweeping up and down over the loop,
//   - a pitch-bend scoop at the end of the loop,
//   - a soft extra kick (note 36, channel 10) on the last off-beat of each bar,
//   - a short sysex message once per loop (must be ignored).
// The kick's main beat comes from the test clock following the MIDI clock.
//
// Pure C17: no I/O, no allocation.

#include <stdint.h>

#define FW_MIDI_DEMO_BPM 118.0
#define FW_MIDI_DEMO_LOOP_TICKS (24 * 16) // 4 bars of 4/4

typedef struct {
    int64_t tick;         // next tick to emit
    uint8_t last_status;  // for running status (0 = none)
} FwMidiDemo;

void fw_midi_demo_init(FwMidiDemo* d);
// Bytes for the next tick, written to out (max >= 64). Returns the count.
int fw_midi_demo_next(FwMidiDemo* d, uint8_t* out, int max);

#endif
