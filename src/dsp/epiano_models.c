// EPIANO's two models (epiano_model.h): REED and TINE.
//
// Both: a felt / neoprene hammer strikes a steel part. The hammer stays in
// contact for Tc seconds; a short contact (hard hit, hard hammer) excites
// high partials, a long one only the low ones. Tc shrinks with velocity and
// the HAMMER knob. The fundamental's loudness grows with velocity, which
// also drives the pickup harder (more bark / growl).

#include <math.h>

#include "dsp/epiano_model.h"

float fw_ep_decay_r(float t60, float rate) { return expf(-6.9077553f / (fmaxf(t60, 1e-4f) * rate)); }

float fw_ep_hammer_weight(float freq, float contact_s) {
    const float x = freq * contact_s;
    return 1.0f / (1.0f + x * x);
}

void fw_ep_set_mode(FwEpVoice* v, int k, float freq, float amp, float t60, float t60_damped, float rate) {
    if (freq > 0.21f * rate) amp = 0.0f; // above ~20 kHz: leave it out (no aliasing at 2x, nothing to hear)
    const double w = 2.0 * 3.14159265358979323846 * (double)freq / (double)rate;
    v->re[k] = 1.0f;
    v->im[k] = 0.0f;
    v->c[k] = (float)cos(w);
    v->s[k] = (float)sin(w);
    v->r[k] = fw_ep_decay_r(t60, rate);
    v->r_damp[k] = fw_ep_decay_r(fminf(t60, t60_damped), rate);
    v->amp[k] = amp;
}

// What both share: hammer contact, loudness, attack noise.
static float strike_common(FwEpVoice* v, const FwEpParams* p, float freq, float velocity, float* contact) {
    const float rate = p->sample_rate2;
    const float tc = (0.0026f - 0.0021f * p->hammer) * (1.8f - 1.5f * velocity); // seconds of hammer contact
    *contact = tc;
    const float n_on = fmaxf(2.0f, tc * rate);
    v->onset = 0.0f;
    v->onset_step = 1.0f / n_on;
    v->freq = freq;
    v->w0 = 2.0f * 3.14159265f * freq / rate;
    // Attack noise: the hammer's thud, louder and brighter when harder.
    v->noise = 0.12f * velocity * velocity * (0.4f + p->hammer);
    v->noise_decay = fw_ep_decay_r(0.018f, rate);
    v->noise_lp = 0.0f;
    v->noise_coef = 1.0f - expf(-2.0f * 3.14159265f * (1200.0f + 6000.0f * velocity) / rate);
    v->prev = 0.0f;
    return 0.05f + 0.95f * powf(velocity, 1.3f); // displacement: louder (and the pickup driven harder) with velocity
}

static float decay_scale(const FwEpParams* p) { return 0.25f + 1.75f * p->decay; } // DECAY 0..1 -> x0.25..x2

// ---------------------------------------------------------------- TINE
//
// A thin stiff tine (the struck part) fixed to a heavy tone bar: the pair
// rings at one pitch, the tine's share dying fast, the bar's slowly (the
// two-stage decay), plus the bar's own overtone (x2.76, a free bar's second
// mode) and the tine's second bending mode (x6.27, the bell in the attack).
// An electromagnetic pickup sees the flux of a magnet as the tine swings in
// front of it: flux(u) = g(u + b), g(t) = t / sqrt(1 + t^2), the voltage is
// its rate of change. b (the tine sits a little off the pole) makes it
// asymmetric; driven hard, the flux saturates: growl.

#define TINE_BIAS 0.35f

static float g_flux(float t) { return t / sqrtf(1.0f + t * t); }

static void tine_strike(FwEpVoice* v, const FwEpParams* p, float freq, float velocity) {
    const float rate = p->sample_rate2;
    float tc;
    const float a = strike_common(v, p, freq, velocity, &tc);
    const float sc = decay_scale(p);
    const float tf = sc * fminf(fmaxf(9.0f * powf(55.0f / freq, 0.55f), 0.5f), 14.0f);
    const float w0 = fw_ep_hammer_weight(freq, tc);
    const float bell_t = sc * fminf(fmaxf(0.25f * sqrtf(500.0f / freq), 0.04f), 0.5f);
    v->n_modes = 4;
    fw_ep_set_mode(v, 0, freq, 0.55f * a, fmaxf(0.3f, 0.3f * tf), 0.18f, rate);          // tine share
    fw_ep_set_mode(v, 1, freq, 0.45f * a, tf, 0.18f, rate);                               // tone bar share
    fw_ep_set_mode(v, 2, 2.76f * freq, 0.10f * a * fw_ep_hammer_weight(2.76f * freq, tc) / w0, 0.35f * sc, 0.1f, rate);
    fw_ep_set_mode(v, 3, 6.27f * freq, 0.22f * a * fw_ep_hammer_weight(6.27f * freq, tc) / w0, bell_t, 0.05f, rate);
    v->drive = 0.5f + 4.5f * p->drive;
    const float slope = powf(1.0f + TINE_BIAS * TINE_BIAS, -1.5f); // g'(b): small-signal gain
    v->norm = 1.0f / (slope * v->drive * fmaxf(v->w0, 1e-5f));
    v->prev = g_flux(TINE_BIAS); // at rest: no step on the first sample
}

static float tine_pickup(FwEpVoice* v, float x) {
    const float flux = g_flux(v->drive * x + TINE_BIAS);
    const float out = (flux - v->prev) * v->norm;
    v->prev = flux;
    return out;
}

const FwEpModel fw_ep_model_tine = {"TINE", tine_strike, tine_pickup};

// ---------------------------------------------------------------- REED
//
// A steel reed clamped at one end: a cantilever, so its overtones sit at
// x6.27 and x17.55, short-lived. An electrostatic pickup: the reed is one
// plate of a charged capacitor, and the voltage follows the gap, 1 / (d - x):
// it rises steeply as the reed swings toward the plate and flattens as it
// swings away. Played hard, that asymmetry is the bark.

#define REED_K 0.75f

static void reed_strike(FwEpVoice* v, const FwEpParams* p, float freq, float velocity) {
    const float rate = p->sample_rate2;
    float tc;
    const float a = strike_common(v, p, freq, velocity, &tc);
    const float sc = decay_scale(p);
    const float tf = sc * fminf(fmaxf(5.5f * powf(55.0f / freq, 0.5f), 0.4f), 8.0f);
    const float w0 = fw_ep_hammer_weight(freq, tc);
    const float hi_t = sc * fminf(fmaxf(0.3f * sqrtf(500.0f / freq), 0.06f), 0.5f);
    v->n_modes = 3;
    fw_ep_set_mode(v, 0, freq, a, tf, 0.1f, rate);
    fw_ep_set_mode(v, 1, 6.27f * freq, 0.5f * a * fw_ep_hammer_weight(6.27f * freq, tc) / w0, hi_t, 0.04f, rate);
    fw_ep_set_mode(v, 2, 17.55f * freq, 0.2f * a * fw_ep_hammer_weight(17.55f * freq, tc) / w0, 0.5f * hi_t, 0.03f, rate);
    v->drive = 0.6f + 5.4f * p->drive;
    v->norm = 1.0f / v->drive;
    v->noise *= 0.7f; // a reed piano's action is quieter
}

static float reed_pickup(FwEpVoice* v, float x) {
    const float u = v->drive * x;
    const float toward = u / (1.0f + fabsf(u)); // bounded: the reed never touches the plate
    return u / (1.0f - REED_K * toward) * v->norm;
}

const FwEpModel fw_ep_model_reed = {"REED", reed_strike, reed_pickup};
