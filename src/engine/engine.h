#ifndef FW_ENGINE_H
#define FW_ENGINE_H
// Engine: the patch graph, the recorder and the MIDI path, behind one audio
// callback. Shared by the app (UI thread) and the audio device (audio
// thread). No UI or audio-device code: testable offline.
//
// UI thread: edit e->graph (engine/graph.h), then fw_graph_commit or just
// fw_engine_pump every frame. Audio thread: fw_engine_render only.
//
// MIDI path: every note, CC and clock event - from the MIDI device, the
// computer keys, the on-screen piano or the kick pad - is pushed into the
// inbox with a timestamp, then routed to the patch's MIDI modules at its
// exact sample during render.
//
// Rendering: each callback is cut at MIDI events, then into sub-blocks of
// at most `sub_block` samples (32 by default). A feedback cable is exactly
// one sub-block late, whatever the cuts.

#include <stdatomic.h>

#include "engine/graph.h"
#include "io/recorder.h"
#include "midi/midi_inbox.h"
#include "midi/midi_router.h"

#define FW_SAMPLE_RATE 48000
#define FW_ENGINE_MAX_EVENTS 256 // per callback; the rest wait for the next
#define FW_SUB_BLOCK_DEFAULT 32
#define FW_LOAD_FADE_MS 5.0f     // whole-output crossfade when a patch is loaded

// Monotonic time in seconds, shared by every event source and the render
// callback. NULL = no clock: events play at the start of the next callback.
typedef double (*FwTimeFn)(void);

typedef struct {
    float sample_rate;
    FwRecorder rec;
    FwMidiInbox inbox;
    FwMidiRouter router;
    FwTimeFn now;
    FwPlanBus bus;
    FwGraph graph;        // UI thread
    atomic_int sub_block; // 1..FW_BLOCK, read once per callback

    // Audio thread only.
    FwPlan* active;
    FwPlan* old;      // fading out after a patch load
    int xfade_len, xfade_left;
    uint64_t t;       // samples rendered
    float scratch[2][FW_BLOCK];
    int voice_skip;   // skip poly voices nothing will hear (dsp/module.h); tests set 0 to compare
    int skip_cur;     //   (the plan entry about to run)
    uint64_t skips;   //   voice-blocks skipped so far (tests, measurements)
} FwEngine;

// An empty patch (silence). Load one with engine/patch_file.h.
void fw_engine_init(FwEngine* e, int sample_rate);
// Free the patch. Only once the audio callback has stopped.
void fw_engine_free(FwEngine* e);

// Any thread that owns `source` (FW_MIDI_SRC_DEVICE / FW_MIDI_SRC_UI):
// queue one message, stamped with e->now(). Returns 0, -1 if the queue is full.
int fw_engine_send(FwEngine* e, int source, FwMidiMsg msg);
// The same with an explicit time (the MIDI driver's own timestamp).
int fw_engine_send_at(FwEngine* e, int source, double time, FwMidiMsg msg);

// UI thread, every frame: publish edits, finish removals, free garbage.
void fw_engine_pump(FwEngine* e);

// Audio callback body: adopt a new plan, route MIDI, render interleaved
// stereo, feed the recorder.
void fw_engine_render(void* engine, float* interleaved, int frames);

#endif
