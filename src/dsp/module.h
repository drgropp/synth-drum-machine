#ifndef FW_MODULE_H
#define FW_MODULE_H
// The module interface. Every module, current and future, is:
//
//   - a static FwModuleClass describing it (name, ports, params, process),
//   - a struct whose FIRST member is an FwModule, followed by its own state.
//
// Signals flow in blocks of up to FW_BLOCK samples. Each output port owns a
// buffer of FW_BLOCK floats; each input port is a pointer to a buffer that
// is never NULL: some module's output, or - when unpatched - the input's
// normal (see below). So a module's process() reads m->in[i][s] and writes
// m->out[j][s] with no checks, no allocation and no locks.
//
// Normalling: an unpatched input reads its port's `normal` value (0 V unless
// the port says otherwise, e.g. a velocity input normalled to 10 V = full),
// or, if `normal_from` names another input, whatever that input reads (the
// way a right-channel jack copies the left one). Modules never need to ask
// whether an input is patched.
//
// MIDI: a module may take MIDI messages through cls->midi (the MIDI-CV and
// MIDI-TRIG modules, the clock). The engine calls it on the audio thread
// between blocks, at the sample the message is due.
//
// Polyphony (milestone 7): ports and cables are mono now. A port will gain a
// channel count (up to FW_MAX_CHANNELS) with one buffer per channel; cables
// already carry a channel count in the patch engine.
//
// Data (milestone 5): besides its params, a module may own an array of
// 32-bit words that are part of the patch: step patterns, a scale. They are
// atomics inside the module struct (cls->n_data words at cls->data_offset),
// written by the UI thread with fw_data_set / fw_data_write and read by the
// audio thread with fw_data_get, so editing a pattern while it plays needs
// no lock. Patch files save them, undo records them, and a module defines
// what each word means (e.g. dsp/step_seq.h). A write of several words bumps
// m->data_seq to odd before and to even after (a seqlock): a reader that
// needs a consistent set (the quantizer's scale) copies the words and keeps
// the copy only if data_seq was even and unchanged around the copy.
//
// All signals are volts (see dsp_math.h for the conventions).

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "dsp/param.h"

#define FW_BLOCK 64
#define FW_MAX_IN 8
#define FW_MAX_OUT 24
#define FW_MAX_PARAMS 24
#define FW_MAX_CHANNELS 16 // polyphonic cables, milestone 7 (mono for now)

typedef enum {
    FW_PORT_AUDIO, // ~ +/-5 V
    FW_PORT_CV,    // modulation, 0..10 V or +/-5 V
    FW_PORT_PITCH, // 1 V/oct
    FW_PORT_GATE   // 0 / 10 V
} FwPortKind;

typedef struct {
    const char* name;
    FwPortKind kind;
    float normal;    // inputs: value read when unpatched (volts)
    int normal_from; // inputs: 1 + index of the input copied when unpatched, 0 = none
} FwPortDesc;

typedef struct FwModule FwModule;
struct FwMidiMsg; // midi/midi.h

// Module flags.
#define FW_MODF_MIDI_CLAIMS_NOTES 1u // its midi() may claim notes (others then don't get them)
#define FW_MODF_GAMEPAD 2u           // its midi() takes game-controller events (midi/gamepad.h)

typedef struct FwModuleClass {
    const char* name; // type name, e.g. "VCO"
    int n_in, n_out, n_params;
    const FwPortDesc* inputs;
    const FwPortDesc* outputs;
    const FwParamDesc* params;
    // Clear internal state (silence). Called from init; safe to call before
    // the audio thread starts.
    void (*reset)(FwModule* m);
    // Render n (1..FW_BLOCK) samples. Audio thread: no allocation, no locks.
    void (*process)(FwModule* m, int n);
    // Optional: a MIDI message, due before the next process() call. Return
    // 1 if a note was claimed (FW_MODF_MIDI_CLAIMS_NOTES), else 0.
    int (*midi)(FwModule* m, const struct FwMidiMsg* msg);
    unsigned flags; // FW_MODF_*
    // Optional, audio thread: when a patch is loaded while playing, take
    // over the running state (transport, held notes) of the module of the
    // same type that this one replaces, so the music carries on. Params
    // are not copied: they belong to the new patch.
    void (*carry)(FwModule* to, const FwModule* from);
    // Optional data words (see above): how many, and where the atomic_uint
    // array sits in the module struct (offsetof).
    int n_data;
    size_t data_offset;
    // Optional: a playable instrument. It appears in the top bar's PLAY list
    // under this name (the registry lists every class that sets it), and the
    // MIDI router gives it notes only while PLAY selects it, unless its
    // listen_param (a LISTEN switch: 0 = PLAY, 1 = OWN channel) is on.
    // release_all (audio thread): let every note go without a click (PLAY moved
    // away from it with notes held).
    const char* instrument;
    int listen_param;
    void (*release_all)(FwModule* m);
} FwModuleClass;

struct FwModule {
    const FwModuleClass* cls;
    const char* label; // instance name shown on the panel, e.g. "FILTER ENV"
    float sample_rate;
    const float* in[FW_MAX_IN];
    float out[FW_MAX_OUT][FW_BLOCK];
    FwParam params[FW_MAX_PARAMS];
    unsigned patched;                      // bit i: input i has a cable
    float normals[FW_MAX_IN][FW_BLOCK];    // constant buffers for non-zero normals
    atomic_uint data_seq;                  // data writes: odd while a write is under way
};

// Shared read-only zeros for unpatched inputs.
const float* fw_zero_buffer(void);

// What unpatched input `in` reads (its normal buffer, or the zero buffer).
// Ignores normal_from: see fw_module_renormal().
const float* fw_normal_buffer(const FwModule* m, int in);
// Point every unpatched input at its normal, following normal_from.
void fw_module_renormal(FwModule* m);

// Set up the base part of a module: params at defaults, inputs unpatched,
// outputs zeroed, then cls->reset().
void fw_module_init(FwModule* m, const FwModuleClass* cls, const char* label, float sample_rate);

// Direct patching of standalone modules (tests, tools): dst.in[dst_in] <-
// src.out[src_out]. Returns 0 on success, -1 on a bad port index. Not for
// modules in a running patch: the patch engine (engine/graph.h) owns those.
int fw_connect(FwModule* src, int src_out, FwModule* dst, int dst_in);
// The same with any buffer of FW_BLOCK floats as the source (tests).
void fw_set_input(FwModule* dst, int dst_in, const float* buf);
void fw_disconnect(FwModule* dst, int dst_in);
int fw_input_connected(const FwModule* m, int in);

// Look up ports / params by name (-1 if missing).
int fw_find_input(const FwModule* m, const char* name);
int fw_find_output(const FwModule* m, const char* name);
int fw_find_param(const FwModule* m, const char* name);

static inline void fw_module_process(FwModule* m, int n) { m->cls->process(m, n); }

// --- data words (any thread; writes from one thread, the UI) ---
static inline int fw_data_count(const FwModule* m) { return m->cls->n_data; }
static inline atomic_uint* fw_data_words(const FwModule* m) {
    return (atomic_uint*)((char*)m + m->cls->data_offset);
}
uint32_t fw_data_get(const FwModule* m, int i);          // 0 for a bad index
void fw_data_set(FwModule* m, int i, uint32_t v);        // one word
void fw_data_write(FwModule* m, int first, const uint32_t* w, int n); // several, as one change
// Seqlock read of words [first, first + n) into out: 1 if consistent, else 0
// (a write was under way; keep the previous copy and try again later).
int fw_data_read(const FwModule* m, int first, uint32_t* out, int n);

#endif
