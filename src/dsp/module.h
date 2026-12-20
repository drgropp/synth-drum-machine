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
// Polyphony (milestone 7a): a cable carries 1 to FW_MAX_CHANNELS channels.
// Channel 1 (index 0) is always the plain buffer: out[j] / in[i], so a mono
// module reads and writes exactly what it always did. A poly-aware module
// (FW_MODF_POLY) also owns buffers for channels 2..16 of its poly outputs
// and points poly_out[j] at them, and says each sub-block how many channels
// it wrote (fw_set_out_channels). The engine hands every input its source's
// channel count (in_ch) and channels 2.. (in_poly). The rules:
//   - a poly-aware module processes each channel on its own; it runs as many
//     channels as its widest input (fw_poly_channels), a mono input feeding
//     every channel, a poly input with fewer channels giving 0 V beyond them
//     (fw_in_c);
//   - a mono-only module given a poly cable uses channel 1 (it only reads in[i]);
//   - mixers and OUTPUT sum all channels.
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
// Voice skipping (perf pass, before milestone 8): a poly voice that can't be
// heard - its amp envelope finished, its gate off - needn't be computed.
// The engine works out per sub-block which channels of a voice-chain module
// (FW_MODF_VOICE: VCO, VCF, LADDER, MIXER in POLY mode) nothing downstream
// will hear, from two optional class hooks: quiet (the ADSR: channels of an
// output that are exactly 0 V this sub-block) and deaf (the VCA: channels
// whose output this sub-block doesn't depend on the audio input, its gain
// being exactly 0). It sets m->skip before process(); the module leaves
// those channels' state as it is (frozen until the voice is needed again)
// and writes 0 V to them. Only while the module runs more than one channel:
// a mono patch never skips. What reaches the output is unchanged (the VCA
// multiplies those channels by 0 either way); a voice woken by its next
// note resumes from where it stopped, under an envelope rising from 0.
//
// All signals are volts (see dsp_math.h for the conventions).

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "dsp/param.h"

#define FW_BLOCK 64
#define FW_MAX_IN 20 // (17: FREE TIME, milestone 9)
#define FW_MAX_OUT 24
#define FW_MAX_PARAMS 32 // (31: FREE TIME, milestone 9)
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
#define FW_MODF_POLY 4u              // poly-aware: processes each channel of its inputs (see above)
#define FW_MODF_VOICE 8u             // honours m->skip (voice skipping, above): channel c of
                                     // every output depends only on channel c of the inputs

// What the engine knows of the sub-block about to run, for the quiet / deaf
// hooks (voice skipping). For input i of the module asked:
typedef struct FwPeek FwPeek;
struct FwPeek {
    // Channel c as the module will read it (the fw_in_c rule), or NULL if
    // that isn't known yet (its source runs later this sub-block, or it is
    // a feedback cable or crossfading).
    const float* (*in)(const FwPeek* pk, int i, int c);
    // How many channels it will carry (-1: not known yet).
    int (*in_ch)(const FwPeek* pk, int i);
    // The channels (bit c) that will be exactly 0 V throughout (0: none known).
    uint16_t (*in_quiet)(const FwPeek* pk, int i);
    void* ctx; // (the engine's)
    int node, n;
};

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
    // Optional, audio thread (voice skipping, above): the channels a consumer
    // of output j reads as exactly 0 V for the n samples of this sub-block
    // (bit c = its channel c by the fw_in_c rule, all 16). done: process()
    // has already run this sub-block (look at the output), else predict it
    // from the state and pk (inputs of this module).
    uint16_t (*quiet)(const FwModule* m, int j, int n, int done, const FwPeek* pk);
    // Optional, audio thread, before process(): the channels whose output
    // this sub-block won't depend on input i at all (and are 0 V).
    uint16_t (*deaf)(const FwModule* m, int i, int n, const FwPeek* pk);
} FwModuleClass;

struct FwModule {
    const FwModuleClass* cls;
    const char* label; // instance name shown on the panel, e.g. "FILTER ENV"
    float sample_rate;
    const float* in[FW_MAX_IN];
    float out[FW_MAX_OUT][FW_BLOCK];
    FwParam params[FW_MAX_PARAMS];
    unsigned patched;                      // bit i: input i has a cable
    // Polyphony (see above). Outputs: channel c > 0 of output j is at
    // poly_out[j] + (c - 1) * FW_BLOCK (NULL: a mono-only output); out_ch[j]
    // is how many channels it carries now (1 for mono; read by the UI too).
    float* poly_out[FW_MAX_OUT];
    atomic_uchar out_ch[FW_MAX_OUT];
    // Inputs, set by the engine before each process(): channel c > 0 of input
    // i is at in_poly[i] + (c - 1) * FW_BLOCK while in_ch[i] > c.
    const float* in_poly[FW_MAX_IN];
    unsigned char in_ch[FW_MAX_IN];
    // The module feeding input i (NULL: unpatched), set by the engine before
    // each process() (tests: fw_connect_poly). Read it only in process():
    // a TUNING module's table (dsp/tuning_mod.h) is read through it.
    const FwModule* in_src[FW_MAX_IN];
    unsigned char in_src_port[FW_MAX_IN];
    float normals[FW_MAX_IN][FW_BLOCK];    // constant buffers for non-zero normals
    atomic_uint data_seq;                  // data writes: odd while a write is under way
    // FW_MODF_VOICE modules: channels to skip in the next process() (set by
    // the engine, 0 = none; honoured only while running > 1 channel).
    uint16_t skip;
};

// A quiet mask from one source's own channels: nch channels, bit c of
// own set if channel c is exactly 0 V. In the fw_in_c view of a consumer
// (a mono source feeds every channel; channels past nch read 0 V).
static inline uint16_t fw_quiet_view(uint16_t own, int nch) {
    if (nch <= 1) return (own & 1u) ? 0xFFFFu : 0u;
    return (uint16_t)(own | (0xFFFFu << nch));
}
// 1 if the n samples at x are all exactly 0 (either sign).
static inline int fw_block_is_zero(const float* x, int n) {
    for (int s = 0; s < n; ++s)
        if (x[s] != 0.0f) return 0;
    return 1;
}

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

// --- polyphony helpers (audio thread) ---
// Channel c of input i: a mono input is the same for every channel; a poly
// one gives 0 V on channels it doesn't carry.
static inline const float* fw_in_c(const FwModule* m, int i, int c) {
    if (c == 0 || m->in_ch[i] <= 1) return m->in[i];
    if (c >= m->in_ch[i]) return fw_zero_buffer();
    return m->in_poly[i] + (size_t)(c - 1) * FW_BLOCK;
}
static inline float* fw_out_c(FwModule* m, int j, int c) {
    return c == 0 ? m->out[j] : m->poly_out[j] + (size_t)(c - 1) * FW_BLOCK;
}
static inline int fw_in_channels(const FwModule* m, int i) { return m->in_ch[i] ? m->in_ch[i] : 1; }
// The widest of all inputs (1 when everything is mono).
int fw_poly_channels(const FwModule* m);
// The same over the inputs in mask (bit i = input i).
int fw_poly_channels_of(const FwModule* m, unsigned mask);
static inline void fw_set_out_channels(FwModule* m, int j, int n) {
    atomic_store_explicit(&m->out_ch[j], (unsigned char)n, memory_order_relaxed);
}
static inline int fw_out_channels(const FwModule* m, int j) {
    return atomic_load_explicit(&((FwModule*)m)->out_ch[j], memory_order_relaxed);
}
// Give output j channel storage (a poly-aware module's init): buf holds
// FW_MAX_CHANNELS - 1 blocks.
void fw_module_poly_out(FwModule* m, int j, float (*buf)[FW_BLOCK]);
// Direct patching of a poly source into a standalone module (tests): what
// the engine does for a cable.
void fw_connect_poly(FwModule* src, int src_out, FwModule* dst, int dst_in);
// Tests: refresh the channel counts of inputs patched with fw_connect_poly.
void fw_poly_refresh(FwModule* dst);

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
