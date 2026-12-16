#ifndef FW_EPIANO_MODEL_H
#define FW_EPIANO_MODEL_H
// EPIANO's model system: the same split as KICK (kick_model.h) and the drum
// voices (drum_voice.h). A model is a table of functions behind the same
// knobs; the host (epiano.h) owns everything every model needs: the voice
// pool and stealing, the sustain pedal, the 2x rate and the decimator, TONE,
// tremolo, the DC blocker and LEVEL.
//
// A voice is a struck vibrating part made of a few decaying modes, each a
// complex phasor turned once per sample at TWICE the sample rate, so the
// pickup's nonlinearity runs oversampled without an upsampling filter:
//
//     displacement x = onset(t) * sum_k amp_k * Im(phasor_k)
//     out            = pickup(x)  (the model's transfer, stateful)
//                    + attack noise (hammer / mallet contact)
//
// The model's strike() fills the modes from the note's frequency, the
// velocity and the knobs: which partials (their ratios), how loud (the
// hammer: a contact of Tc seconds passes partials below ~1/Tc, and a harder
// hit is a shorter contact, so velocity = brightness), how long they ring,
// and how hard the pickup is driven. All of it is physical in spirit and
// original in detail: no samples, no copied designs.

#include <stdint.h>

#define FW_EP_MODES 5

// The knobs as a model reads them (smoothed, 0..1 unless noted).
typedef struct {
    float sample_rate2; // the voice rate: 2x the module's
    float tone, drive, decay, hammer, spread;
} FwEpParams;

typedef struct {
    int n_modes;
    float re[FW_EP_MODES], im[FW_EP_MODES]; // phasors (start at 1 + 0i: a sine from 0)
    float c[FW_EP_MODES], s[FW_EP_MODES];   // cos / sin of each mode's step
    float r[FW_EP_MODES];                    // per-sample decay while ringing
    float r_damp[FW_EP_MODES];               // per-sample decay once damped
    float amp[FW_EP_MODES];
    float w[FW_EP_MODES];                    // each mode's unbent step (radians / sample)
    float ratio;                             // the pitch ratio c / s were last set for (bend, vibrato)
    float onset, onset_step;                 // hammer contact: raised-cosine 0 -> 1
    float drive;                             // pickup drive (knob x displacement scale): drive0 x the mod wheel
    float norm;                              // pickup gain normalisation: norm0, kept level under the wheel / bend
    float drive0, norm0;                     // as struck
    float w0;                                // fundamental step (radians / sample)
    float prev;                              // pickup memory (TINE: last flux)
    float noise, noise_decay, noise_lp, noise_coef; // attack noise: level, decay, lowpass
    // Voicing: what the pickup's circuit and the instrument's amp do to its
    // signal, per model (REED: a midrange bump and a dark top; TINE: a scoop).
    // A peaking biquad (TDF-II) then a one-pole lowpass (lp_c = 1: none).
    float eq_b0, eq_b1, eq_b2, eq_a1, eq_a2, eq_z1, eq_z2;
    float lp_c, lp_z;
    uint32_t rng;
    float freq;
} FwEpVoice;

typedef struct FwEpModel {
    const char* name;
    // Set up a new note: freq in Hz (TUNE SPREAD already applied), velocity 0..1.
    void (*strike)(FwEpVoice* v, const FwEpParams* p, float freq, float velocity);
    // One 2x-rate sample of displacement -> volts.
    float (*pickup)(FwEpVoice* v, float x);
    // The DRIVE knob's part of the drive (the mod wheel's DRIVE scales by
    // drive_k(knob + wheel) / drive_k(knob)), how the level normalisation
    // follows it (norm ~ drive^-norm_exp), and whether the pickup reads the
    // rate of change (its output rises with pitch: a bend divides it out).
    float (*drive_k)(float knob);
    float norm_exp;
    int derivative;
} FwEpModel;

extern const FwEpModel fw_ep_model_reed; // struck steel reed, electrostatic pickup
extern const FwEpModel fw_ep_model_tine; // struck tine + tone bar, electromagnetic pickup

// Shared helpers for models.
float fw_ep_decay_r(float t60, float rate);                 // per-sample factor for -60 dB in t60 s
float fw_ep_hammer_weight(float freq, float contact_s);     // contact spectrum: 1 at DC, falling above 1/contact
void fw_ep_set_mode(FwEpVoice* v, int k, float freq, float amp, float t60, float t60_damped, float rate);
// The voicing: a peak / dip of gain_db at freq (width q), then a lowpass at lp_hz (0 = none).
void fw_ep_set_voicing(FwEpVoice* v, float rate, float freq, float gain_db, float q, float lp_hz);
// ... applied to one 2x-rate sample (the host calls it after the pickup).
static inline float fw_ep_voice(FwEpVoice* v, float x) {
    const float y = v->eq_b0 * x + v->eq_z1;
    v->eq_z1 = v->eq_b1 * x - v->eq_a1 * y + v->eq_z2;
    v->eq_z2 = v->eq_b2 * x - v->eq_a2 * y;
    v->lp_z += v->lp_c * (y - v->lp_z);
    return v->lp_z;
}

#endif
