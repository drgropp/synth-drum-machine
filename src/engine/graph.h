#ifndef FW_GRAPH_H
#define FW_GRAPH_H
// The patch graph: module instances (nodes) with stable ids, and cables
// from any output to any input. An output feeds any number of inputs; an
// input takes one cable (connecting a second replaces the first). An
// unconnected input reads its normal (see dsp/module.h).
//
// Threads. The graph lives on the UI thread, which edits it freely. Edits
// are compiled into a plan - execution order, per-input bindings, MIDI
// targets - which is handed to the audio thread through one atomic pointer
// (FwPlanBus.pending). The audio thread only swaps that pointer at the top
// of a callback; it never allocates, frees or locks. Plans and nodes the
// audio thread has let go of come back to the UI thread through counters in
// the bus, and fw_graph_pump() frees them there.
//
// Execution order is a topological sort of the cables. A cable that closes
// a loop (a feedback cable) cannot be satisfied in the same sub-block: it
// reads its source through a short history ring, exactly one sub-block
// (the engine's sub-block size, 32 samples by default) late. Loops are allowed anywhere.
//
// Clicks. When an input's source changes (cable added, removed or
// replaced, or a feedback cable changing to direct), the engine crossfades
// that input from the old source to the new one over a few milliseconds
// (raised cosine). Removing a module is two-phase: first its cables are
// removed (and fade out), then, once the audio thread has finished those
// fades, a plan without the module is published.
//
// Polyphony (milestone 7a): a binding also carries its source's channels
// 2..16 and live channel count (dsp/module.h); crossfades and feedback
// rings handle every channel. The UI reads a cable's channel count from its
// source output (fw_out_channels).

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "engine/registry.h"
#include "midi/midi_learn.h"
#include "midi/midi_router.h"

#define FW_FB_RING 64          // feedback history per source; >= the largest sub-block
#define FW_INPUT_FADE_MS 5.0f  // cable crossfade
#define FW_LABEL_MAX 32

// --- audio-thread state of one node (allocated with it; touched only by audio) ---

#define FW_POLY_EXTRA (FW_MAX_CHANNELS - 1)

typedef struct {
    const float* src; // NULL = the input's normal
    int fb;           // read through the history ring (a feedback cable)
    const float* poly;          // source channels 2.. (NULL: mono source)
    const atomic_uchar* ch;     // source channel count (NULL: mono source)
    int hist_ch;                // channels recorded in the ring (feedback)
    float hist[FW_FB_RING];
    float tmp[FW_BLOCK];
    float hist_p[FW_POLY_EXTRA][FW_FB_RING];
    float tmp_p[FW_POLY_EXTRA][FW_BLOCK];
} FwSrcSlot;

typedef struct {
    FwSrcSlot slot[2]; // current and (while fading) previous source
    int cur;
    int fade_left;     // samples of crossfade left
    float buf[FW_BLOCK];
    float buf_p[FW_POLY_EXTRA][FW_BLOCK];
} FwInputState;

typedef struct {
    int started;
    uint64_t need_at;  // voice skipping: the sub-block need was worked out for (+1; 0 = never)
    uint16_t need;     //   the channels of its outputs something downstream will hear
    FwInputState in[]; // one per input of the module's class
} FwNodeAudio;

// --- graph (UI thread) ---

enum { FW_NODE_LIVE, FW_NODE_REMOVING, FW_NODE_DEAD };

typedef struct FwNode {
    int id;
    const FwModuleType* type;
    char label[FW_LABEL_MAX];
    float x, y; // panel position (rack UI)
    uint32_t seed;
    FwModule* m;
    FwNodeAudio* au;
    int state;
    uint64_t mark; // REMOVING: plan seq that disconnected it (0 = not yet published)
                   // DEAD: seq of the last plan that contains it
} FwNode;

typedef struct {
    int src_id, src_port;
    int dst_id, dst_port;
    int channels; // (unused: a cable's channel count is live, see fw_out_channels)
} FwCable;

// --- plan (built by the UI thread, read-only for the audio thread) ---

typedef struct {
    const float* src; // NULL = normal
    int fb;
    const float* poly;      // source channels 2.. (NULL: mono-only output)
    const atomic_uchar* ch; // source channel count
    int src_k, src_port;    // the source's plan entry and output (-1: normal)
    const FwModule* mod;    // the source module (NULL: normal): its input's in_src
} FwBinding;

typedef struct {
    FwNode* node;
    FwBinding bind[FW_MAX_IN];
} FwPlanEntry;

typedef struct FwPlan {
    uint64_t seq;
    int xfade;            // crossfade the whole output from the previous plan (patch load)
    int n;
    FwPlanEntry* entry;   // execution order
    FwRouteTarget* route; // n: every module, for MIDI and MIDI learn
    int n_out;
    FwModule** outs;      // OUTPUT modules (summed)
    int n_fb;             // feedback cables
    struct FwPlan* next;  // UI: published plans not yet freed
} FwPlan;

typedef struct {
    _Atomic(FwPlan*) pending;     // UI -> audio
    _Atomic uint64_t in_use_min;  // audio: lowest plan seq it may still touch
    _Atomic uint64_t active_seq;  // audio: plan it renders
    _Atomic uint64_t active_since; // audio: sample count when that plan was adopted
    _Atomic uint64_t samples;     // audio: samples rendered
} FwPlanBus;

typedef struct {
    float sample_rate;
    FwPlanBus* bus;
    FwMidiLearn* learn; // mappings of removed modules are dropped (may be NULL)
    FwNode** node;      // LIVE and REMOVING, in insertion order
    int n_nodes, cap_nodes;
    FwCable* cable;
    int n_cables, cap_cables;
    FwNode** dead;      // waiting for the audio thread to let go
    int n_dead, cap_dead;
    FwPlan* plans;      // published, not yet freed (newest first)
    uint64_t seq;       // last published plan
    int next_id;
    int dirty;
    int fade_samples;
    unsigned version;   // bumped on every edit (UI refresh)
} FwGraph;

void fw_graph_init(FwGraph* g, float sample_rate, FwPlanBus* bus, FwMidiLearn* learn);
void fw_plan_bus_init(FwPlanBus* bus);
// Free everything. Only once the audio thread has stopped using the bus.
void fw_graph_destroy(FwGraph* g);

// Add a module. id 0 = next free id; seed 0 = the type's default seed
// varied by id; label NULL = the type's default (double quotes become
// single quotes). Returns the id, or -1 (unknown type, id taken, no memory).
int fw_graph_add(FwGraph* g, const char* type, const char* label, float x, float y, int id, uint32_t seed);
// Start removing a module (two-phase: see above). 0, or -1 if no such module.
int fw_graph_remove(FwGraph* g, int id);
// Remove everything at once (a patch load: the engine crossfades the output).
void fw_graph_clear(FwGraph* g);

// Cable from (src_id, output) to (dst_id, input). Replaces any cable on that
// input. 0, or -1 on a bad id or port.
int fw_graph_connect(FwGraph* g, int src_id, int src_port, int dst_id, int dst_port);
int fw_graph_disconnect(FwGraph* g, int dst_id, int dst_port); // 0, or -1 if no cable
// By port name. -1 if a name is unknown.
int fw_graph_connect_named(FwGraph* g, int src_id, const char* out, int dst_id, const char* in);

FwNode* fw_graph_node(const FwGraph* g, int id);           // LIVE only; NULL if none
FwNode* fw_graph_find_type(const FwGraph* g, const char* type); // first LIVE node of a type
const FwCable* fw_graph_cable_into(const FwGraph* g, int dst_id, int dst_port);

// Publish the current graph to the audio thread if it changed (xfade: the
// engine crossfades its whole output from the previous plan). Returns the
// published seq (or the last one if nothing changed), 0 on out of memory.
uint64_t fw_graph_commit(FwGraph* g, int xfade);

// UI thread, every frame (and in tests between renders): finish two-phase
// removals that are ready, publish, and free what the audio thread released.
void fw_graph_pump(FwGraph* g);
// Whether removals are still in progress (tests).
int fw_graph_busy(const FwGraph* g);

// Compile only (no publish), for tests and the debug view: the plan the
// graph would produce. Free with fw_plan_free.
FwPlan* fw_graph_compile(FwGraph* g);
void fw_plan_free(FwPlan* p);

#endif
