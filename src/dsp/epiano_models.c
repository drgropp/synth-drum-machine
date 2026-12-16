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
    v->w[k] = (float)w;
    v->ratio = 1.0f;
}

void fw_ep_set_voicing(FwEpVoice* v, float rate, float freq, float gain_db, float q, float lp_hz) {
    // RBJ peaking EQ.
    const float A = powf(10.0f, gain_db / 40.0f), w = 2.0f * 3.14159265f * freq / rate;
    const float alpha = sinf(w) / (2.0f * q), cw = cosf(w);
    const float a0 = 1.0f + alpha / A;
    v->eq_b0 = (1.0f + alpha * A) / a0;
    v->eq_b1 = -2.0f * cw / a0;
    v->eq_b2 = (1.0f - alpha * A) / a0;
    v->eq_a1 = -2.0f * cw / a0;
    v->eq_a2 = (1.0f - alpha / A) / a0;
    v->eq_z1 = v->eq_z2 = 0.0f;
    v->lp_c = lp_hz > 0.0f ? 1.0f - expf(-2.0f * 3.14159265f * lp_hz / rate) : 1.0f;
    v->lp_z = 0.0f;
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
    v->noise_lp = 0.0f;
    v->prev = 0.0f;
    return 0.05f + 0.95f * powf(velocity, 1.3f); // displacement: louder (and the pickup driven harder) with velocity
}

// Attack noise: level, decay time, lowpass (Hz).
static void set_noise(FwEpVoice* v, float rate, float level, float t60, float lp_hz) {
    v->noise = level;
    v->noise_decay = fw_ep_decay_r(t60, rate);
    v->noise_coef = 1.0f - expf(-2.0f * 3.14159265f * fminf(lp_hz, 0.2f * rate) / rate);
}

static float decay_scale(const FwEpParams* p) { return 0.25f + 1.75f * p->decay; } // DECAY 0..1 -> x0.25..x2

// ---------------------------------------------------------------- TINE
//
// A thin stiff tine (the struck part) fixed to a heavy tone bar: the pair
// rings at one pitch, the tine's share dying fast, the bar's slowly (the
// two-stage decay, long: a tone bar holds its energy), plus the bar's own
// overtone (x2.76, a free bar's second mode, faint) and the tine's own
// bending modes (x6.27 and x17.55): the PING. The tine's tip is hard, so
// the ping is there even when played softly, and an electromagnetic pickup
// reads velocity (it is a coil: the voltage is the rate of change of the
// flux), which lifts high partials further: a bell in the attack. They die
// within a few tenths of a second and leave a round, nearly pure tone.
//
// The flux of the magnet as the tine swings in front of it is
// g(u + b), g(t) = t / sqrt(1 + t^2): b (the tine sits a little off the
// pole) makes it asymmetric. Soft, the swing stays in g's straight part:
// clean. Hard, it runs into the bend on one side and then both: the tone
// folds over and growls (even and odd harmonics, rising fast with velocity).

#define TINE_BIAS 0.35f

static float g_flux(float t) { return t / sqrtf(1.0f + t * t); }

static void tine_strike(FwEpVoice* v, const FwEpParams* p, float freq, float velocity) {
    const float rate = p->sample_rate2;
    float tc;
    const float a = strike_common(v, p, freq, velocity, &tc);
    const float sc = decay_scale(p);
    const float tf = sc * fminf(fmaxf(13.0f * powf(55.0f / freq, 0.55f), 0.8f), 18.0f);
    const float w0 = fw_ep_hammer_weight(freq, tc);
    const float tip = 0.35f * tc; // the tine's tip: a hard, short contact for its own modes
    const float wp = fw_ep_hammer_weight(freq, tip);
    const float ping_t = sc * fminf(fmaxf(0.35f * sqrtf(500.0f / freq), 0.06f), 0.6f);
    v->n_modes = 5;
    fw_ep_set_mode(v, 0, freq, 0.5f * a, fmaxf(0.4f, 0.3f * tf), 0.15f, rate); // tine share
    fw_ep_set_mode(v, 1, freq, 0.5f * a, tf, 0.15f, rate);                      // tone bar share
    fw_ep_set_mode(v, 2, 2.76f * freq, 0.05f * a * fw_ep_hammer_weight(2.76f * freq, tc) / w0, 0.3f * sc, 0.1f, rate);
    fw_ep_set_mode(v, 3, 6.27f * freq, 0.10f * a * fw_ep_hammer_weight(6.27f * freq, tip) / wp, ping_t, 0.05f, rate);
    fw_ep_set_mode(v, 4, 17.55f * freq, 0.035f * a * fw_ep_hammer_weight(17.55f * freq, tip) / wp, 0.4f * ping_t, 0.03f,
                   rate);
    // Drive: the knob, and the hit (a hard one swings further into the bend).
    v->drive = (0.3f + 4.0f * p->drive) * (0.3f + 1.2f * velocity * velocity); // tine_drive_k x the hit // growl only near the top
    const float slope = powf(1.0f + TINE_BIAS * TINE_BIAS, -1.5f); // g'(b): small-signal gain
    v->norm = 1.0f / (slope * v->drive * fmaxf(v->w0, 1e-5f));
    v->prev = g_flux(TINE_BIAS); // at rest: no step on the first sample
    v->drive0 = v->drive, v->norm0 = v->norm;
    set_noise(v, rate, 0.05f * velocity * velocity * (0.4f + p->hammer), 0.008f, 3000.0f + 6000.0f * velocity);
    fw_ep_set_voicing(v, rate, 550.0f, -10.0f, 0.6f, 0.0f); // a scoop: round and glassy, no boxiness
}

static float tine_pickup(FwEpVoice* v, float x) {
    const float flux = g_flux(v->drive * x + TINE_BIAS);
    const float out = (flux - v->prev) * v->norm;
    v->prev = flux;
    return out;
}

static float tine_drive_k(float knob) { return 0.3f + 4.0f * knob; }

const FwEpModel fw_ep_model_tine = {"TINE", tine_strike, tine_pickup, tine_drive_k, 1.0f, 1};

// ---------------------------------------------------------------- REED
//
// A steel reed clamped at one end and struck by a felt hammer: a
// cantilever, so its only overtones sit far up (x6.27: a short metallic
// tick) and its tone is the fundamental, which loses part of its energy
// at once to the clamp (a quick first decay: the percussive attack) and
// then rings shorter than a tine.
//
// The pickup: the reed's tip swings in the slot of a charged comb, and the
// voltage follows how much of the tip faces the plates. That is symmetric
// (the same either side) and saturating: past its edge the tip faces no
// more plate. So the waveform's peaks flatten: odd harmonics, a little when
// soft (a thick, reedy middle), the peaks squared off when hard: the bark.
// The tip also sits a little closer to one side (1 / gap: a touch of even
// harmonics, warmth). The preamp and the amp's speaker give a broad
// midrange bump and a dark top, so as a note dies (and its odd harmonics
// with it) the sustain goes dark.

#define REED_ASYM 0.3f

static float reed_clip(float u) { // tanh-like with a firm knee, exactly +/-1 past |u| = 3
    if (u > 3.0f) return 1.0f;
    if (u < -3.0f) return -1.0f;
    const float u2 = u * u;
    return u * (27.0f + u2) / (27.0f + 9.0f * u2);
}

static void reed_strike(FwEpVoice* v, const FwEpParams* p, float freq, float velocity) {
    const float rate = p->sample_rate2;
    float tc;
    const float a = strike_common(v, p, freq, velocity, &tc);
    const float sc = decay_scale(p);
    const float tf = sc * fminf(fmaxf(5.5f * powf(55.0f / freq, 0.5f), 0.4f), 7.0f);
    const float w0 = fw_ep_hammer_weight(freq, tc);
    const float tick_t = sc * fminf(fmaxf(0.12f * sqrtf(500.0f / freq), 0.03f), 0.25f);
    v->n_modes = 3;
    fw_ep_set_mode(v, 0, freq, 0.45f * a, 0.3f * sc, 0.08f, rate); // the quick share: the percussive attack
    fw_ep_set_mode(v, 1, freq, 0.55f * a, tf, 0.1f, rate);
    fw_ep_set_mode(v, 2, 6.27f * freq, 0.45f * a * fw_ep_hammer_weight(6.27f * freq, tc) / w0, tick_t, 0.03f, rate);
    // Drive: the knob, and the hit (a hard one swings past the plates' edge).
    const float k = 1.5f + 5.0f * p->drive; // reed_drive_k
    v->drive = k * (2.2f + 0.6f * velocity); // even soft: a little past the knee (reedy)
    v->norm = 0.28f / sqrtf(k); // the knob adds bark more than level
    v->drive0 = v->drive, v->norm0 = v->norm;
    set_noise(v, rate, 0.16f * velocity * velocity * (0.4f + p->hammer), 0.012f, 500.0f + 1500.0f * velocity); // thunk
    // The top opens with the hit (soft: dark; hard: the bark comes through).
    fw_ep_set_voicing(v, rate, 700.0f, 10.0f, 0.7f, 2500.0f + 6500.0f * velocity * velocity);
}

static float reed_pickup(FwEpVoice* v, float x) {
    const float c = reed_clip(v->drive * x);
    return c / (1.0f - REED_ASYM * c) * v->norm;
}

static float reed_drive_k(float knob) { return 1.5f + 5.0f * knob; }

const FwEpModel fw_ep_model_reed = {"REED", reed_strike, reed_pickup, reed_drive_k, 0.5f, 0};
