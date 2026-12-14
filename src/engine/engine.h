#ifndef FW_ENGINE_H
#define FW_ENGINE_H
// Engine: the patch, the recorder and the MIDI path, behind one audio
// callback. Shared by the app (UI thread) and the audio device (audio
// thread). No UI or audio-device code: testable offline.
//
// MIDI path: every note, CC and clock event - from the MIDI device, the
// computer keys, the on-screen piano or the kick pad - is pushed into the
// inbox with a timestamp, then routed at its exact sample during render.

#include "dsp/patch.h"
#include "io/recorder.h"
#include "midi/midi_inbox.h"
#include "midi/midi_router.h"

#define FW_SAMPLE_RATE 48000
#define FW_ENGINE_MAX_EVENTS 256 // per callback; the rest wait for the next

// Monotonic time in seconds, shared by every event source and the render
// callback. NULL = no clock: events play at the start of the next callback.
typedef double (*FwTimeFn)(void);

typedef struct {
    FwPatch patch;
    FwRecorder rec;
    FwMidiInbox inbox;
    FwMidiRouter router;
    FwTimeFn now;
} FwEngine;

void fw_engine_init(FwEngine* e, int sample_rate);

// Any thread that owns `source` (FW_MIDI_SRC_DEVICE / FW_MIDI_SRC_UI):
// queue one message, stamped with e->now(). Returns 0, -1 if the queue is full.
int fw_engine_send(FwEngine* e, int source, FwMidiMsg msg);
// The same with an explicit time (the MIDI driver's own timestamp).
int fw_engine_send_at(FwEngine* e, int source, double time, FwMidiMsg msg);

// Audio callback body: route MIDI, render interleaved stereo, feed the recorder.
void fw_engine_render(void* engine, float* interleaved, int frames);

#endif
