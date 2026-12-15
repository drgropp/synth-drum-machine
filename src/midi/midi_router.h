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
//   5. Instruments (FwModuleClass.instrument: MIDI-CV is SYNTH, EPIANO ...)
//      get messages only while PLAY selects their type, unless their
//      LISTEN switch says OWN (then their CHANNEL alone decides). When PLAY
//      changes, the instruments it leaves release their notes (at the next
//      block, fw_midi_router_tick).
//
// PLAY's next / previous buttons can be MIDI-learned (FW_LEARN_ID_PLAY): the
// router counts the presses and the UI applies them.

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
    _Atomic(const FwModuleClass*) play; // the instrument type the keyboard plays
    const FwModuleClass* play_seen;     // audio thread: PLAY at the last tick
    atomic_int play_nudge;              // learned next (+1) / previous (-1) presses, for the UI
    int play_cc_high[2];                // audio thread: learned button CCs above 63
} FwMidiRouter;

void fw_midi_router_init(FwMidiRouter* r);

// Audio thread. mods: the patch's modules (any order; those without a midi
// hook are skipped, but all are searched for learned knobs).
void fw_midi_route(FwMidiRouter* r, const FwRouteTarget* mods, int n, FwMidiMsg msg, int source);

// PLAY: any thread reads it, the UI thread sets it (NULL = the default, SYNTH).
void fw_midi_router_set_play(FwMidiRouter* r, const FwModuleClass* instrument);
const FwModuleClass* fw_midi_router_play(const FwMidiRouter* r);
// Whether module m gets instrument messages now (always 1 for non-instruments).
int fw_midi_router_hears(const FwMidiRouter* r, const FwModule* m);
// Audio thread, once a block before any MIDI: if PLAY changed, the
// instruments that followed the old choice release their notes. Call tick
// for each running plan, then tick_end once.
void fw_midi_router_tick(FwMidiRouter* r, const FwRouteTarget* mods, int n);
void fw_midi_router_tick_end(FwMidiRouter* r);
// UI thread: learned PLAY button presses since the last call (+ next, - previous).
int fw_midi_router_take_play_nudge(FwMidiRouter* r);

// UI thread: next monitored message, 1 if there was one.
int fw_midi_monitor_read(FwMidiRouter* r, FwMidiMonitorItem* item);

#endif
