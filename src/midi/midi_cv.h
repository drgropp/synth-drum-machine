#ifndef FW_MIDI_CV_H
#define FW_MIDI_CV_H
// MIDI-CV: MIDI notes on its CHANNEL -> 1 V/oct pitch, gate, retrigger,
// velocity, pitch bend and mod wheel CVs. Mono, last-note priority
// (releasing the newest key falls back to the newest still held).
//
// Notes are MIDI note numbers 0..127; 60 = C4 = 0 V (at OCTAVE 0).
// MIDI arrives through cls->midi on the audio thread, between blocks, at
// the exact sample it is due (every note source - MIDI device, computer
// keys, on-screen piano - takes that one path). The note/bend/mod calls
// below do the same work directly (tests).
//
// It handles: note on/off (velocity 0 = off), pitch bend, CC 1 (mod
// wheel), CC 120 / 123 (all notes off). CHANNEL 0 = omni.
//
// RETRIG on : every new key fires a trigger (envelopes restart).
// RETRIG off: legato, only the first key of a phrase triggers.
// BEND      : pitch-bend range in semitones (+/-), 2 by default, up to 48
//             (four octaves: big continuous slides). The pitch output
//             includes the bend; the bend output is the bend alone (+/-5 V).
//
// Tuning (milestone 8): a key's pitch comes from the tuning (dsp/tuning.h):
// the global one, or a TUNING module patched into the tuning input. Keys
// the tuning leaves unmapped play nothing. With JI (adaptive just
// intonation) on, the notes held together in poly mode glide toward pure
// intervals with each other (FW_JI_GLIDE_MS: a held note never jumps); a
// new note starts where it belongs. Each voice has its own pitch offset for
// this (FwMcvSlot.ji_now), the place a per-note bend (MPE) would go later.
//
// Polyphony (7a). CHANNELS 1 is the mono module above, exactly. CHANNELS
// N > 1 makes pitch / gate / retrig / vel / pan poly cables of N channels
// (mod and bend stay one channel: the same for every voice, which a poly
// module reads on every channel):
//   - UNISON U stacks U channels on every note (N / U notes at once), the
//     U voices spread over +/-DETUNE cents and, on the pan output, over
//     +/-SPREAD of the stereo field (+/-5 V; POLY SUM's pan input).
//   - With room for one note only (N / U == 1, e.g. a unison lead) the
//     voices follow the keys like the mono module: last-note priority,
//     legato, RETRIG.
//   - Otherwise ALLOC picks the voice for a new note: ROTATE (the next one
//     round the ring), REUSE (the voice that last played this note, else
//     the one released longest ago), LOWEST (the lowest free one). A key
//     already sounding restarts its own voice. With every voice busy the
//     oldest note is stolen (one held only by the pedal first).
//   - Stealing / restarting a sounding voice never clicks: its gate drops
//     for FW_MCV_GAP_MS at the old pitch, then pitch, gate and retrig move
//     together, so envelopes go on from where they are and the
//     oscillator's phase never jumps.
//   - Pitch bend and the mod wheel act on every voice; the sustain pedal
//     (CC 64) holds released voices until it comes up. (Mono, CHANNELS 1,
//     ignores the pedal as it always did.)

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/tuning.h"

#define FW_MCV_MAX_HELD 16
#define FW_MCV_GAP_MS 1.0f // a stolen / restarted voice's gate gap

enum { FW_MCV_IN_TUNING, FW_MCV_NUM_IN };
enum {
    FW_MCV_OUT_PITCH, // 1 V/oct, bend included
    FW_MCV_OUT_GATE,  // 0 / 10 V
    FW_MCV_OUT_TRIG,  // retrigger: 2 ms pulse per new note
    FW_MCV_OUT_VEL,   // 0..10 V, velocity of the newest note
    FW_MCV_OUT_MOD,   // 0..10 V, mod wheel (smoothed)
    FW_MCV_OUT_BEND,  // -5..+5 V, pitch bend (smoothed)
    FW_MCV_OUT_PAN,   // 7a: -5..+5 V, each voice's stereo place (unison SPREAD)
    FW_MCV_NUM_OUT
};
// LISTEN: PLAY (0) = notes only while the top bar's PLAY is SYNTH (the
// instrument this module is); OWN (1) = always, on CHANNEL (layers, splits).
enum {
    FW_MCV_P_OCTAVE,
    FW_MCV_P_GLIDE,
    FW_MCV_P_RETRIG,
    FW_MCV_P_BEND,
    FW_MCV_P_CHANNEL,
    FW_MCV_P_LISTEN,
    FW_MCV_P_CHANNELS, // 7a: voices, 1 = mono
    FW_MCV_P_ALLOC,    // FW_MCV_ALLOC_*
    FW_MCV_P_UNISON,   // voices per note
    FW_MCV_P_DETUNE,   // cents, the unison voices' spread
    FW_MCV_P_SPREAD,   // 0..1, their stereo spread (pan output)
    FW_MCV_NUM_PARAMS
};
enum { FW_MCV_ALLOC_ROTATE, FW_MCV_ALLOC_REUSE, FW_MCV_ALLOC_LOWEST };

// One note's voice (poly mode): drives UNISON channels.
typedef struct {
    int note;            // its note (-1: never used)
    int gate;            // sounding (key down, or held by the pedal)
    int key_down;        // its key is down
    float vel;           // 0..1
    float pitch_now;     // glided, V (before octave and bend)
    float target;
    int trig_left;       // retrig pulse samples left
    int gap_left;        // gate gap before a stolen / restarted note (samples)
    float pend_target;   // ... the note it then plays
    uint32_t on_order, off_order; // when it started / was released (allocation)
    // Its own pitch offset, cents: adaptive JI now (later also a per-note
    // bend, MPE). ji_now glides to ji_target; ji_snap: take it at once (a
    // new note).
    float ji_now, ji_target;
    int ji_snap;
} FwMcvSlot;

typedef struct {
    FwModule m;
    uint8_t held[FW_MCV_MAX_HELD]; // held notes, oldest first
    int n_held;
    float vel;           // 0..1, newest note-on
    float bend, bend_now; // -1..1 target and smoothed
    float mod, mod_now;   // 0..1 target and smoothed
    float bend_coeff, mod_coeff;
    float pitch_now;     // glided pitch (V, before octave and bend)
    int trig_remaining;  // samples of trigger pulse left
    atomic_int sounding; // newest held note, -1 if none (for the UI)
    // Poly (7a).
    int sustain;          // CC 64 down
    int poly_n, poly_u;   // the CHANNELS / UNISON the slots are set up for (1 = mono)
    FwMcvSlot slot[FW_MAX_CHANNELS];
    int rot;              // ROTATE's next slot
    uint32_t order;       // allocation clock
    int mono_sustained;   // one-note poly: the last note held on by the pedal
    // Tuning (8): the key pitches, refreshed in process(); JI.
    FwTuningKeys keys;
    int ji_dirty;         // the held notes changed: work the JI offsets out again
    float ji_coeff;
    float poly[FW_MCV_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwMidiCv;

// Poly: the slots (notes) and voices per note now (1, 1 in mono).
int fw_midi_cv_slots(const FwMidiCv* k);

extern const FwModuleClass fw_midi_cv_class;

void fw_midi_cv_init(FwMidiCv* k, const char* label, float sample_rate);

// --- audio thread (between blocks) ---
// One MIDI message (what cls->midi does). Always returns 0 (claims nothing).
int fw_midi_cv_midi(FwModule* m, const struct FwMidiMsg* msg);
void fw_midi_cv_note_on(FwMidiCv* k, int note, float velocity); // velocity 0..1
void fw_midi_cv_note_off(FwMidiCv* k, int note);
void fw_midi_cv_all_off(FwMidiCv* k);
void fw_midi_cv_bend(FwMidiCv* k, float amount); // -1..+1
void fw_midi_cv_mod(FwMidiCv* k, float amount);  // 0..1

// --- any thread ---
int fw_midi_cv_sounding(const FwMidiCv* k);

#endif
