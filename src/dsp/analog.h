#ifndef FW_ANALOG_H
#define FW_ANALOG_H
// ANALOG: the imperfections of a real circuit, one knob per module (VCO,
// VCF, LADDER, VCA, MIXER). At ANALOG 0 the module is exactly its clean
// self: the code skips every analog step (bit-identical output).
//
// What the knob brings, scaled for the ear (each module sets its depths):
//   15% (default)  a well-kept vintage synth: a cent or so of slow wander,
//                  barely-there differences between notes and modules.
//   50%            warm and alive: audible slow pitch drift, notes a few
//                  cents apart, filters a little different from each other,
//                  gentle saturation when driven.
//   100%           a worn-out old synth: pitch wandering by more than ten
//                  cents (and faster), notes scattered, every filter its
//                  own, VCA / MIXER saturating early.
//
// The parts:
// - FW_ANALOG_TOL fixed tolerances in [-1, 1), drawn once from the module's
//   seed (derived from its id and saved in the patch as `seed=0x...`), so a
//   patch always loads with the same parts. Scaled linearly by the knob.
// - Wander: a slow drift plus a faster, smaller flutter; both speed up with
//   the knob. Its depth follows fw_analog_curve (slow start, so 15% stays
//   subtle). Deterministic for a seed.
// - Per-note variation: a fresh random offset in [-1, 1) for every new
//   note, seen as a jump of the pitch input (fw_analog_watch_pitch) or a
//   new envelope attack at a cv input (fw_analog_watch_env). A note
//   repeated at the same pitch with no envelope in the module keeps its
//   offset (a VCO only sees its pitch).
// - Headroom (fw_analog_headroom): where VCA / MIXER start to saturate,
//   lower as the knob goes up.

#include <stddef.h>
#include <stdint.h>

#include "dsp/drift.h"
#include "dsp/rng.h"

#define FW_ANALOG_TOL 6
#define FW_ANALOG_DEFAULT 0.15f // a little, out of the box

#define FW_ANALOG_NOTE_JUMP_V 0.02f // a pitch step above this (24 cents) is a new note
#define FW_ANALOG_ENV_LOW_V 0.3f    // an envelope below this, then above ...
#define FW_ANALOG_ENV_HIGH_V 1.0f   // ... this: a new attack

typedef struct {
    float tol[FW_ANALOG_TOL]; // fixed per module, [-1, 1)
    FwDrift drift;            // slow wander
    FwDrift flutter;          // faster, smaller
    float drift_now;          // the wander at the end of the last block
    FwRng note_rng;           // per-note offsets
    float note;               // the current note's offset, [-1, 1)
    float last_pitch;         // fw_analog_watch_pitch's last input
    int env_armed;            // fw_analog_watch_env: below FW_ANALOG_ENV_LOW_V since the last attack
} FwAnalog;

void fw_analog_seed(FwAnalog* a, uint32_t seed);

// Polyphony (7a): every channel of a poly module is its own analog voice,
// with its own parts, wander and per-note offsets. Channel 0 uses the
// module's seed itself (so a mono patch is unchanged); channel c > 0 one
// derived from it.
uint32_t fw_analog_voice_seed(uint32_t seed, int channel);
// Seed n voices: a[c] from fw_analog_voice_seed(seed, c). stride = the
// distance between them in bytes (they sit in each voice's struct).
void fw_analog_seed_voices(FwAnalog* a0, size_t stride, int n, uint32_t seed);

// The knob's depth curve for wander and per-note variation: an^1.3
// (0.085 at 15%, 0.41 at 50%, 1 at 100%). Once per block.
float fw_analog_curve(float an);

// Advance the wander by `seconds` at knob `an` (> 0); returns the new
// value, about [-1.1, 1.1], and keeps it in drift_now (the caller
// interpolates from the previous one).
float fw_analog_wander(FwAnalog* a, float an, float seconds);

// The level where saturation starts: `headroom_v` at ANALOG 0, falling
// to 40% of it at 100%.
float fw_analog_headroom(float headroom_v, float an);

// Per-note variation. Call once per sample with the pitch input (1 V/oct);
// returns 1 when a new note starts (a->note then holds its new offset).
static inline int fw_analog_watch_pitch(FwAnalog* a, float pitch_v) {
    const float d = pitch_v - a->last_pitch;
    a->last_pitch = pitch_v;
    if (d > FW_ANALOG_NOTE_JUMP_V || d < -FW_ANALOG_NOTE_JUMP_V) {
        a->note = fw_rng_bipolar(&a->note_rng);
        return 1;
    }
    return 0;
}

// The same, from an envelope (0..10 V) at a cv input.
static inline int fw_analog_watch_env(FwAnalog* a, float cv_v) {
    if (cv_v < FW_ANALOG_ENV_LOW_V) {
        a->env_armed = 1;
    } else if (a->env_armed && cv_v > FW_ANALOG_ENV_HIGH_V) {
        a->env_armed = 0;
        a->note = fw_rng_bipolar(&a->note_rng);
        return 1;
    }
    return 0;
}

// The ANALOG knob's description (shared by every module that has one).
#define FW_ANALOG_PARAM {"ANALOG", "%", 0.0f, 1.0f, FW_ANALOG_DEFAULT, FW_CURVE_LINEAR, 30.0f}

#endif
