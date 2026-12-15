#ifndef FW_MIDI_ROUTER_H
#define FW_MIDI_ROUTER_H
// MIDI router: hands each MIDI message to the patch's modules, on the audio
// thread, at the sample it is due (the engine splits the block there).
//
//   1. Clock ticks (0xF8) go to every MIDI module; nothing else happens to
//      them (24 per beat: too many for the monitor).
//   2. Everything else is copied to the monitor ring for the UI.
//   3. A CC that a knob has MIDI-learned (or that is being learned) drives
//      those knobs and goes no further: the learned knob takes it over.
//   4. Notes go first to modules that claim notes (MIDI-TRIG); a claimed
//      note goes no further. Then every message goes to the other MIDI
//      modules (MIDI-CV, CLOCK), which filter by their own channel.

#include <stdatomic.h>

#include "dsp/module.h"
#include "dsp/spsc_ring.h"
#include "midi/midi.h"
#include "midi/midi_learn.h"

#define FW_MIDI_MONITOR_CAP 64

typedef struct {
    int id; // stable module id (for MIDI learn)
    FwModule* m;
} FwRouteTarget;

typedef struct {
    FwMidiMsg msg;
    int source;
} FwMidiMonitorItem;

typedef struct {
    FwMidiLearn learn;
    FwRing monitor; // audio -> UI
    FwMidiMonitorItem monitor_storage[FW_MIDI_MONITOR_CAP];
    atomic_uint clock_ticks; // MIDI clock ticks seen (UI activity light)
} FwMidiRouter;

void fw_midi_router_init(FwMidiRouter* r);

// Audio thread. mods: the patch's modules (any order; those without a midi
// hook are skipped, but all are searched for learned knobs).
void fw_midi_route(FwMidiRouter* r, const FwRouteTarget* mods, int n, FwMidiMsg msg, int source);

// UI thread: next monitored message, 1 if there was one.
int fw_midi_monitor_read(FwMidiRouter* r, FwMidiMonitorItem* item);

#endif
