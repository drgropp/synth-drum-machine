#ifndef FW_KICK_H
#define FW_KICK_H
// KICK: a dedicated kick-drum voice.
//
//   inputs : trig (rising edge > 2 V), accent (0..10 V), pitch (1 V/oct)
//   outputs: out (mono, or left), r (right; = out while WIDTH is 0), ~+/-5 V
//
// MODEL picks the sound engine (kick_model.h: CLASSIC, ANALOG BOOM, PUNCH
// CLICK, FM, RUMBLE); a new model applies from the next hit, a ringing hit
// finishes with its own. RUMBLE's hits also feed a dark internal tail: a
// small feedback delay network behind a 220 Hz low-pass, damped at 350 Hz,
// ringing for 0.8 s + 1.5 x LENGTH, ducked at every new hit (the rolling
// rumble of hypnotic techno), mixed in before the drive.
//
// COLOUR: from analog-warm (0: an asymmetric tube-like curve and a gentle
// high cut) through neutral (50%: exactly bypassed) to digital-hard (100%:
// a hard clipper pushed harder, and a brighter top); inside the oversampled
// drive stage, for every model.
//
// WIDTH: subtle stereo on the tail. The part above 150 Hz (24 dB/oct), delayed 9 ms,
// is added to the left and taken from the right (mid / side), faded in
// over the first 50 ms of each hit, so the attack and the low end stay
// mono and centred. 0 = mono (r = out exactly).
//
// Sound: a model (kick_model.h) renders each hit; the module adds
//   - a voice pool: a new hit while the old one rings fades the old one out
//     over FW_KICK_FADE_MS with a raised-cosine curve (never a hard cut, no
//     slope kink, so no click),
//   - ACCENT: velocity = (1 - ACCENT) + ACCENT * accent CV / 10 V (unpatched
//     accent counts as full), manual triggers bring their own velocity,
//   - DRIVE: blends from clean to a tanh saturator, run 2x oversampled,
//     level-matched so turning it up adds harmonics rather than loudness,
//   - a 4 Hz DC blocker, and the LEVEL knob.
//
// Manual hits from the UI (pad, key) go through a lock-free ring:
// fw_kick_trigger() is safe to call from the UI thread.

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "dsp/kick_model.h"
#include "dsp/module.h"
#include "dsp/oversample.h"
#include "dsp/spsc_ring.h"

#define FW_KICK_VOICES 3
#define FW_KICK_FADE_MS 4.0f
#define FW_KICK_MANUAL_CAP 16
// Samples of delay through the oversampled drive stage.
#define FW_KICK_LATENCY ((FW_OS_TAPS - 1) / 2)

enum { FW_KICK_IN_TRIG, FW_KICK_IN_ACCENT, FW_KICK_IN_PITCH, FW_KICK_NUM_IN };
enum { FW_KICK_OUT, FW_KICK_OUT_R, FW_KICK_NUM_OUT };
enum {
    FW_KICK_P_PITCH,     // Hz, end pitch
    FW_KICK_P_DEPTH,     // octaves above PITCH where the sweep starts
    FW_KICK_P_CURVE,     // smooth .. snappy
    FW_KICK_P_PDECAY,    // s
    FW_KICK_P_ATTACK,    // s
    FW_KICK_P_HOLD,      // s ("sustain": body held at full level)
    FW_KICK_P_LENGTH,    // s (decay to -60 dB)
    FW_KICK_P_PHASE,     // degrees, start phase of the body
    FW_KICK_P_TRS_LEVEL,
    FW_KICK_P_TRS_DECAY, // s
    FW_KICK_P_TRS_TONE,  // Hz
    FW_KICK_P_DRIVE,
    FW_KICK_P_ACCENT,
    FW_KICK_P_LEVEL,
    FW_KICK_P_MODEL,     // 0..FW_KICK_NUM_MODELS-1
    FW_KICK_P_COLOUR,    // 0 warm .. 0.5 neutral .. 1 hard
    FW_KICK_P_WIDTH,     // 0 mono .. 1
    FW_KICK_NUM_PARAMS
};

#define FW_KICK_RB_LINES 4
#define FW_KICK_RB_LEN 2048
#define FW_KICK_SIDE_LEN 1024

typedef struct {
    const FwKickModel* model; // the model this slot's state belongs to
    uint32_t seed;
    int active;
    float fade;      // gain: 1 = full, falls to 0 when fading out
    float fade_pos;  // 0..1 progress through the fade
    float fade_step; // per sample, 0 = not fading
    union {
        max_align_t align;
        unsigned char bytes[FW_KICK_VOICE_BYTES];
    } mem;
} FwKickSlot;

typedef struct {
    FwModule m;
    const FwKickModel* model;
    FwKickSlot slots[FW_KICK_VOICES];
    FwKickParams snap;
    int trig_high;
    int idle_samples;   // samples since anything was sounding (skip work when idle)
    int oversample;     // 1 normally; 0 only for tests (drive runs at 1x)
    float acc_amt;      // ACCENT, as of the last block (for fw_kick_hit)
    FwOversampler2x os;
    float dc_x1, dc_y1, dc_r;
    // RUMBLE's tail.
    float rb_buf[FW_KICK_RB_LINES][FW_KICK_RB_LEN];
    float rb_lp[FW_KICK_RB_LINES];
    float rb_in1, rb_in2; // input low-pass
    float rb_duck, rb_duck_target, rb_level;
    int rb_pos;
    // COLOUR's filters (after the oversampled curve).
    float col_lp, col_lp2, col_hp_lp, col_pre_lp;
    // WIDTH.
    float side_buf[FW_KICK_SIDE_LEN];
    int side_pos;
    float w_ic1, w_ic2, w_ic3, w_ic4; // 150 Hz high-pass, 4 poles (two state-variable stages)
    float tail_env;     // side fade-in after each hit
    int w_on;
    FwRing manual;      // float velocities from the UI thread
    float manual_storage[FW_KICK_MANUAL_CAP];
    atomic_uint hits;   // count of hits started (for the UI pad flash)
} FwKick;

extern const FwModuleClass fw_kick_class;

void fw_kick_init(FwKick* k, const char* label, float sample_rate, const FwKickModel* model, uint32_t seed);

// UI thread (lock-free): start a hit at the next block with this velocity.
void fw_kick_trigger(FwKick* k, float velocity);

// Audio thread, between blocks (the MIDI router): start a hit at the next
// sample. velocity 0..1 acts like the accent CV: through the ACCENT knob.
void fw_kick_hit(FwKick* k, float velocity);
unsigned fw_kick_hits(const FwKick* k);

// The drive transfer curve: x in full-scale units, drive 0..1.
float fw_kick_drive_curve(float x, float drive);
// COLOUR's curve (inside the oversampler): x in full-scale units, colour
// 0..1 (0.5 returns x exactly).
float fw_kick_colour_curve(float x, float colour);
// The model the MODEL knob points at (for the panel header, any thread).
const FwKickModel* fw_kick_model(const FwKick* k);

#endif
