#ifndef FW_DRUM_VOICE_H
#define FW_DRUM_VOICE_H
// The model system for the drum voices after the kick (SNARE, HAT): the
// same split as KICK (kick.h / kick_model.h), shared by every voice here.
//
// A model knows how to make ONE hit, in an opaque voice state stored inside
// the module (no allocation). The host owns what every voice needs:
//   - a voice pool: a new hit fades every ringing hit out over
//     FW_DRUM_FADE_MS with a raised-cosine curve (never a hard cut). For the
//     hat this IS the choke: a closed hit fades the open one out, click-free.
//   - trigger inputs split the block, so each hit starts on its exact sample;
//     the input's index is the hit's kind (hat: 0 closed, 1 open),
//   - ACCENT: velocity = (1 - ACCENT) + ACCENT * accent CV / 10 V,
//   - DRIVE through the kick's curve, 2x oversampled, a 4 Hz DC blocker,
//     the LEVEL knob,
//   - manual hits from the UI through a lock-free ring.

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "dsp/oversample.h"
#include "dsp/param.h"
#include "dsp/spsc_ring.h"

#define FW_DRUM_VOICES 3
#define FW_DRUM_FADE_MS 4.0f
#define FW_DRUM_VOICE_BYTES 512
#define FW_DRUM_MAX_P 8
#define FW_DRUM_MANUAL_CAP 16
#define FW_DRUM_LATENCY ((FW_OS_TAPS - 1) / 2)

// Knob values (smoothed, in their units) as the model reads them; which
// index means what is up to the module and its models.
typedef struct {
    float sample_rate;
    float p[FW_DRUM_MAX_P];
} FwDrumParams;

typedef struct FwDrumModel {
    const char* name;
    size_t voice_size; // <= FW_DRUM_VOICE_BYTES
    void (*voice_init)(void* voice, uint32_t seed);
    // Start a hit of this kind (the trigger input's index), velocity 0..1.
    void (*voice_trigger)(void* voice, const FwDrumParams* p, float velocity, int kind);
    // Render n samples (volts, ~+/-5 V) into out, overwriting; 0 = the hit is over.
    int (*voice_render)(void* voice, const FwDrumParams* p, float* out, int n);
} FwDrumModel;

typedef struct {
    int active, kind;
    float fade, fade_pos, fade_step;
    union {
        max_align_t align;
        unsigned char bytes[FW_DRUM_VOICE_BYTES];
    } mem;
} FwDrumSlot;

typedef struct {
    float velocity;
    int kind;
} FwDrumManualHit;

typedef struct {
    const FwDrumModel* model;
    float sample_rate;
    FwDrumSlot slots[FW_DRUM_VOICES];
    int trig_high[2];
    int idle_samples;
    int oversample; // 1 normally; tests may set 0
    FwOversampler2x os;
    float dc_x1, dc_y1, dc_r;
    FwRing manual;
    FwDrumManualHit manual_storage[FW_DRUM_MANUAL_CAP];
    atomic_uint hits;
} FwDrumHost;

void fw_drum_host_init(FwDrumHost* h, const FwDrumModel* model, float sample_rate, uint32_t seed);
void fw_drum_host_reset(FwDrumHost* h);

// One block: trig[0..n_trig) are the trigger inputs (kinds), accent the
// accent CV, acc_amt the ACCENT knob; drive and level are advanced a sample
// at a time.
void fw_drum_host_process(FwDrumHost* h, const FwDrumParams* p, const float* const* trig, int n_trig,
                          const float* accent, float acc_amt, FwParam* drive, FwParam* level, float* out, int n);

// UI thread (lock-free): a hit at the next block.
void fw_drum_host_trigger(FwDrumHost* h, float velocity, int kind);
// Audio thread between blocks: a hit at the next sample (velocity through ACCENT).
void fw_drum_host_hit(FwDrumHost* h, const FwDrumParams* p, float velocity, int kind);
unsigned fw_drum_host_hits(const FwDrumHost* h);

// -60 dB over `seconds`: the per-sample decay factor.
float fw_drum_decay_coeff(float seconds, float sample_rate);

#endif
