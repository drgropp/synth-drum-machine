#ifndef FW_KICK_MODEL_H
#define FW_KICK_MODEL_H
// Kick sound-engine "models".
//
// The KICK module (kick.h) owns everything shared by all models: the knobs,
// trigger/accent/pitch inputs, the voice pool that fades out a ringing hit
// when a new one starts, the oversampled DRIVE stage and the DC blocker.
// A model only knows how to make ONE hit: it is a table of functions that
// operate on an opaque voice state stored inside the module (no allocation).
//
// Milestone 6b added four more models behind the same knobs (the MODEL
// knob picks one; a hit keeps the model it started with); each reads the
// same FwKickParams and interprets them in its own way.

#include <stddef.h>
#include <stdint.h>

// Voice-state storage per voice. A model's voice_size must fit.
#define FW_KICK_VOICE_BYTES 256

// Snapshot of the knobs (smoothed, mapped to real units), refreshed once per
// block and at every trigger.
typedef struct {
    float sample_rate;
    float base_hz;     // end pitch: PITCH knob * 2^(pitch CV)
    float depth_oct;   // the sweep starts this many octaves above base_hz
    float curve;       // 0 = smooth, gliding drop .. 1 = snappy, fast drop
    float p_decay;     // s: the sweep reaches base_hz at this time
    float attack;      // s
    float hold;        // s: body held at full level after the attack
    float length;      // s: decay to -60 dB after the hold
    float start_phase; // cycles, 0..0.25 (0 = starts at zero, 0.25 = at peak: click)
    float trs_level;   // 0..1
    float trs_decay;   // s: transient decay to -60 dB
    float trs_tone;    // Hz: brightness of the click/noise transient
} FwKickParams;

typedef struct FwKickModel {
    const char* name;  // shown on the panel
    size_t voice_size; // bytes of voice state (<= FW_KICK_VOICE_BYTES)
    // Called once at setup for each voice slot.
    void (*voice_init)(void* voice, uint32_t seed);
    // Start a hit. velocity 0..1 (accent already applied).
    void (*voice_trigger)(void* voice, const FwKickParams* p, float velocity);
    // Render n samples of the hit (volts, ~+/-5 V) into out, overwriting.
    // Returns 0 once the hit has died away (the slot is then free).
    int (*voice_render)(void* voice, const FwKickParams* p, float* out, int n);
    // > 0: the hits also feed the KICK's dark internal tail (RUMBLE).
    float tail;
} FwKickModel;

// The models, in the MODEL knob's order (kick_models.c describes them).
#define FW_KICK_NUM_MODELS 5
extern const FwKickModel fw_kick_model_classic;
extern const FwKickModel fw_kick_model_boom;   // ANALOG BOOM
extern const FwKickModel fw_kick_model_punch;  // PUNCH CLICK
extern const FwKickModel fw_kick_model_fm;     // FM
extern const FwKickModel fw_kick_model_rumble; // RUMBLE
const FwKickModel* fw_kick_model_at(int i);    // clamped to the range
int fw_kick_model_index(const FwKickModel* m);

// Pitch-envelope shape used by the classic model: 1 at x = 0 falling to
// exactly 0 at x = 1 (x = time / p_decay). curve 0 is nearly linear (a
// smooth glide), curve 1 drops fast then settles (a snappy knock).
float fw_kick_pitch_shape(float x, float curve);

#endif
