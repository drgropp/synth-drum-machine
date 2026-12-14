#ifndef FW_MIDI_ROUTER_H
#define FW_MIDI_ROUTER_H
// MIDI router: applies MIDI messages to the patch, on the audio thread, at
// the sample each one is due (the engine splits the block there).
//
//   kick note (default 36) on the kick channel (default 10)
//                                  -> KICK hit, velocity -> accent
//   notes on the synth channel     -> KEYBOARD (velocity -> VCA via VEL AMT)
//   pitch bend on the synth channel -> KEYBOARD bend (range = BEND knob)
//   CC 1 (mod wheel) on the synth channel -> KEYBOARD mod -> VCF cutoff,
//                                    unless a knob has learned CC 1 there
//   CC 120 / 123 on the synth channel -> all notes off
//   any CC                         -> MIDI-learned knobs (and learn capture)
//   clock / start / stop / continue -> TEST CLOCK, when CLOCK = MIDI
//
// Settings are atomics: the UI changes them while audio runs. Everything
// routed (except clock ticks and active sensing) is copied to a monitor ring
// for the UI.

#include <stdatomic.h>

#include "dsp/patch.h"
#include "dsp/spsc_ring.h"
#include "midi/midi.h"
#include "midi/midi_learn.h"

#define FW_MIDI_OMNI 0
#define FW_MIDI_MONITOR_CAP 64
enum { FW_CLOCK_SRC_INTERNAL = 0, FW_CLOCK_SRC_MIDI = 1 };

typedef struct {
    atomic_int synth_channel; // 0 = omni, 1..16
    atomic_int kick_channel;  // 0 = omni, 1..16
    atomic_int kick_note;     // 0..127
    atomic_int clock_source;  // FW_CLOCK_SRC_*
} FwMidiConfig;

typedef struct {
    FwMidiMsg msg;
    int source;
} FwMidiMonitorItem;

typedef struct {
    FwMidiConfig cfg;
    FwMidiLearn learn;
    FwRing monitor; // audio -> UI
    FwMidiMonitorItem monitor_storage[FW_MIDI_MONITOR_CAP];
    atomic_uint clock_ticks; // MIDI clock ticks seen (UI activity light)
} FwMidiRouter;

void fw_midi_router_init(FwMidiRouter* r);

// Audio thread.
void fw_midi_route(FwMidiRouter* r, FwPatch* p, FwMidiMsg msg, int source);

// UI thread: next monitored message, 1 if there was one.
int fw_midi_monitor_read(FwMidiRouter* r, FwMidiMonitorItem* item);

#endif
