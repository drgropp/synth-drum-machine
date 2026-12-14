#ifndef FW_MIDI_INBOX_H
#define FW_MIDI_INBOX_H
// MIDI inbox: timestamped events from other threads -> the audio thread,
// placed on the right sample of the block.
//
// Each source (the MIDI device's driver thread, the UI thread) owns one
// lock-free SPSC ring, so there is exactly one producer per ring. Times are
// seconds on one shared monotonic clock (the platform's fw_time_now(), or a
// fake clock in tests).
//
// Placement: the audio callback that starts at time `now` renders the
// events that arrived during the previous callback period, at the same
// relative positions. Every event is late by the same one period (10 ms at
// 480 frames) and keeps its exact spacing: no jitter from the block size.
// The block start time is smoothed, so callback jitter barely moves events.
// Events that belong to a later block wait in the ring.

#include <stdint.h>

#include "dsp/spsc_ring.h"
#include "midi/midi.h"

#define FW_MIDI_RING_CAP 1024 // per source, power of two

typedef struct {
    double time;
    FwMidiMsg msg;
} FwMidiTimed;

typedef struct {
    int offset; // sample in the block, 0..frames-1
    FwMidiMsg msg;
    int source;
} FwMidiPlaced;

typedef struct {
    FwRing ring[FW_MIDI_NUM_SRC];
    FwMidiTimed storage[FW_MIDI_NUM_SRC][FW_MIDI_RING_CAP];
    FwMidiTimed pending[FW_MIDI_NUM_SRC]; // read but not yet due
    int has_pending[FW_MIDI_NUM_SRC];
    double sample_rate;
    double block_start; // estimated time of sample 0 of the current block
    double block_end;   // where the previous block ended (expected next start)
    int have_start;
} FwMidiInbox;

void fw_midi_inbox_init(FwMidiInbox* in, double sample_rate);

// Producer (one thread per source). Returns 0, or -1 when the ring is full.
int fw_midi_inbox_push(FwMidiInbox* in, int source, double time, FwMidiMsg msg);

// Audio thread: the callback for `frames` frames starts at time `now`.
// Fills out[] with the events due in this block, sorted by offset (ties keep
// arrival order, device before UI). Returns how many. now < 0 means "no
// clock": everything waiting is placed at offset 0.
int fw_midi_inbox_collect(FwMidiInbox* in, double now, int frames, FwMidiPlaced* out, int max);

#endif
