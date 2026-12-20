#ifndef FW_EPIANO_H
#define FW_EPIANO_H
// EPIANO: a physically modeled electric piano (no samples), 12 voices,
// stereo. Two models behind the same knobs (epiano_model.h): REED (struck
// steel reed + electrostatic pickup) and TINE (struck tine + tone bar +
// electromagnetic pickup). An instrument: the top bar's PLAY chooses it
// (module.h, midi_router.h), or LISTEN = OWN plays it from its CHANNEL.
//
// MIDI (audio thread, between blocks): note on / off, CC 64 sustain pedal,
// CC 123 all notes off (the pedal still holds them), CC 120 all sound off
// (every note damped, pedal released: what switching PLAY away does).
//
// Voices: 12 notes. A 13th note steals one: a released note if any (the
// quietest), else the oldest; the stolen voice fades out over 5 ms (raised
// cosine) in one of 4 spare slots while the new note starts at once, so
// stealing never clicks. A repeated note restrikes the same way.
//
// Velocity: the hammer's contact gets shorter (brighter: more of the upper
// partials), the attack noise louder, the displacement bigger (the pickup
// driven harder). Voices run at 2x the sample rate (the pickup's
// nonlinearity oversampled) and are decimated with the half-band filter
// (oversample.h). Then: TONE (one-pole lowpass), a 5 Hz DC blocker, tremolo
// (REED: level; TINE: auto-pan), LEVEL.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/epiano_model.h"
#include "dsp/module.h"
#include "dsp/oversample.h"
#include "dsp/tuning.h"

#define FW_EP_VOICES 12  // notes at once
#define FW_EP_SLOTS 16   // + fading (stolen) voices
#define FW_EP_STEAL_MS 5.0f

// Tuning (milestone 8): the keys play in the tuning (dsp/tuning.h), the
// global one or a TUNING module's patched into the tuning input; unmapped
// keys are silent. With JI on, held notes glide toward pure intervals with
// each other (each voice's pitch ratio, per chunk: no jumps).
enum { FW_EP_IN_TUNING, FW_EP_NUM_IN };
enum { FW_EP_OUT_L, FW_EP_OUT_R, FW_EP_NUM_OUT };
enum {
    FW_EP_P_MODEL,      // REED / TINE
    FW_EP_P_TONE,       // 0..1: lowpass 900 Hz .. 18 kHz
    FW_EP_P_DRIVE,      // BARK (REED) / DRIVE (TINE): how hard the pickup is driven
    FW_EP_P_DECAY,      // 0..1: ring time x0.25 .. x2
    FW_EP_P_HAMMER,     // 0..1: soft .. hard hammer (brightness)
    FW_EP_P_SPREAD,     // 0..1: per-key detune, up to +/-12 cents
    FW_EP_P_TREM_RATE,  // Hz
    FW_EP_P_TREM_DEPTH, // 0..1 (TINE: auto-pan width)
    FW_EP_P_LEVEL,
    FW_EP_P_CHANNEL,    // 0 = any
    FW_EP_P_LISTEN,     // PLAY / OWN
    FW_EP_P_BEND,       // pitch bend range, semitones (0..12, default 2)
    FW_EP_P_MOD_DEST,   // what the mod wheel adds to: TREM DEPTH / DRIVE / TONE / VIBRATO
    FW_EP_NUM_PARAMS
};
enum { FW_EP_MODEL_REED, FW_EP_MODEL_TINE };
enum { FW_EP_MOD_TREM, FW_EP_MOD_DRIVE, FW_EP_MOD_TONE, FW_EP_MOD_VIBRATO };
#define FW_EP_BEND_MS 5.0f      // bend glides between MIDI steps (no zipper)
#define FW_EP_MOD_MS 10.0f      // the wheel too
#define FW_EP_VIBRATO_ST 0.5f   // vibrato depth at full wheel: +/- half a semitone (at TREM RATE)
#define FW_EP_CHUNK 8           // samples per pitch / drive update of the voices

typedef struct {
    FwEpVoice v;
    int active;    // sounding
    int note;      // MIDI note
    int held;      // key down
    int sustained; // key up, pedal down
    int damped;
    int fading;    // stolen: fading out, then free
    float fade, fade_step;
    uint32_t age;  // note-on order
    const FwEpModel* model;
    float ji_now, ji_target; // adaptive JI offset, cents
    int ji_snap;             // a new note: take ji_target at once
} FwEpSlot;

typedef struct {
    FwModule m;
    FwEpSlot slot[FW_EP_SLOTS];
    uint32_t next_age;
    int pedal;
    FwOversampler2x os;
    float tone_z, dc_x1, dc_y1, dc_x2, dc_y2, dc_r, trem_phase;
    int oversample; // 1 normally (tests may compare 0: no decimation filter, every other sample)
    atomic_int ui_voices; // notes sounding (UI light)
    atomic_uint ui_notes; // note-ons so far
    // MIDI controllers: target (as received) and smoothed.
    float bend, bend_now; // -1..1
    float mod, mod_now;   // 0..1
    float bend_coeff, mod_coeff;
    FwTuningKeys keys; // (8) the key pitches, refreshed in process()
    int ji_dirty;
} FwEpiano;

extern const FwModuleClass fw_epiano_class;

void fw_epiano_init(FwEpiano* e, const char* label, float sample_rate);

// --- audio thread (between blocks): what MIDI does, for tests too ---
int fw_epiano_midi(FwModule* m, const struct FwMidiMsg* msg);
void fw_epiano_note_on(FwEpiano* e, int note, int velocity); // velocity 1..127 (0 = off)
void fw_epiano_note_off(FwEpiano* e, int note);
void fw_epiano_sustain(FwEpiano* e, int down);
void fw_epiano_release_all(FwEpiano* e); // damp everything, pedal up
void fw_epiano_bend(FwEpiano* e, float amount); // -1..1 (x BEND semitones); smoothed
void fw_epiano_mod(FwEpiano* e, float amount);  // 0..1 (the wheel); smoothed
void fw_epiano_reset_controllers(FwEpiano* e);  // bend centre, wheel down, pedal up (CC 121; PLAY switching)

// --- any thread ---
int fw_epiano_voices(const FwEpiano* e);        // notes sounding (fading ones not counted)
const FwEpModel* fw_epiano_model(const FwEpiano* e);
float fw_epiano_key_cents(int note, float spread); // the per-key detune TUNE SPREAD gives

#endif
