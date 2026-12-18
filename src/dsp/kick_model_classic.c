// The "CLASSIC" kick model: a phase-reset sine body with a curved pitch
// sweep, attack / hold / exponential decay, and a transient layer made of a
// short click (a fast-decaying tone burst) plus a band-passed noise burst.

#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/kick_model.h"
#include "dsp/rng.h"

#define LN_1000 6.90775528f   // -60 dB in nepers
#define SILENT 1e-5f          // -100 dB: below this a stage counts as finished
#define TRS_RAMP_S 0.00015f   // transient fade-in, keeps it from being a hard step
#define CLICK_RATIO 0.3f      // click tone = this * TRS TONE
#define NOISE_GAIN 2.0f
#define CLICK_GAIN 0.55f

typedef struct {
    FwRng rng;
    int active;
    uint32_t n;      // samples since trigger
    double phase;    // body phase, cycles
    float amp;       // body decay-stage level
    float vel;
    float click_phase;
    float click_env, noise_env;
    float ic1, ic2;  // band-pass filter states
} ClassicVoice;

float fw_kick_pitch_shape(float x, float curve) {
    if (x >= 1.0f) return 0.0f;
    if (x <= 0.0f) return 1.0f;
    const float k = 1.0f + 13.0f * curve;    // steepness
    const float ek = fw_expf(-k);
    return (fw_expf(-k * x) - ek) / (1.0f - ek);
}

static void classic_init(void* voice, uint32_t seed) {
    ClassicVoice* v = (ClassicVoice*)voice;
    memset(v, 0, sizeof *v);
    fw_rng_seed(&v->rng, seed);
}

static void classic_trigger(void* voice, const FwKickParams* p, float velocity) {
    (void)p;
    ClassicVoice* v = (ClassicVoice*)voice;
    v->active = 1;
    v->n = 0;
    v->phase = 0.0;  // phase reset: every hit starts identically
    v->amp = 1.0f;
    v->vel = velocity;
    v->click_phase = 0.0f;
    v->click_env = 1.0f;
    v->noise_env = 1.0f;
    v->ic1 = v->ic2 = 0.0f;
}

static int classic_render(void* voice, const FwKickParams* p, float* out, int n) {
    ClassicVoice* v = (ClassicVoice*)voice;
    if (!v->active) {
        memset(out, 0, sizeof(float) * (size_t)n);
        return 0;
    }
    const float sr = p->sample_rate;
    const float inv_sr = 1.0f / sr;
    const float max_hz = 0.45f * sr;

    // Per-block coefficients.
    const float decay_coef = fw_expf(-LN_1000 / fw_maxf(p->length * sr, 1.0f));
    const float noise_coef = fw_expf(-LN_1000 / fw_maxf(p->trs_decay * sr, 1.0f));
    const float click_coef = fw_expf(-LN_1000 / fw_maxf(0.25f * p->trs_decay * sr + 0.0004f * sr, 1.0f));
    const float tone = fw_minf(p->trs_tone, max_hz);
    const float click_inc = fw_minf(tone * CLICK_RATIO, max_hz) * inv_sr;
    const float g = fw_tan_pi(tone * inv_sr);  // band-pass, Q = 1
    const float a1 = 1.0f / (1.0f + g * (g + 1.0f));
    const float a2 = g * a1, a3 = g * a2;
    const uint32_t attack_n = (uint32_t)(p->attack * sr);
    const uint32_t hold_end = attack_n + (uint32_t)(p->hold * sr);
    const float inv_attack = attack_n > 0 ? 1.0f / (float)attack_n : 0.0f;
    const float ramp_n = TRS_RAMP_S * sr;
    const float inv_p_decay = 1.0f / fw_maxf(p->p_decay, 1e-4f);
    const float body_gain = FW_AUDIO_V * v->vel;
    const float trs_gain = FW_AUDIO_V * v->vel * p->trs_level;

    int body_alive = 1;
    for (int s = 0; s < n; ++s, ++v->n) {
        const float t = (float)v->n * inv_sr;

        // Body: pitch sweep from base * 2^depth down to base.
        const float e = fw_kick_pitch_shape(t * inv_p_decay, p->curve);
        const float hz = fw_minf(p->base_hz * fw_exp2f(p->depth_oct * e), max_hz);
        const float body = fw_sin2pi((float)v->phase + p->start_phase);
        v->phase += hz * inv_sr;
        if (v->phase >= 1.0) v->phase -= 1.0;

        float a;
        if (v->n < attack_n) {
            // Raised-cosine attack: zero slope at both ends (no kink).
            a = 0.5f - 0.5f * fw_sin2pi(0.25f + 0.5f * (float)v->n * inv_attack);
        } else if (v->n < hold_end) {
            a = 1.0f;
        } else {
            a = v->amp;
            v->amp *= decay_coef;
        }
        body_alive = v->amp > SILENT;

        // Transient: click + band-passed noise, with a tiny fade-in.
        float trs = 0.0f;
        if (v->noise_env > SILENT || v->click_env > SILENT) {
            const float ramp = fw_minf((float)v->n / ramp_n, 1.0f);
            const float click = fw_sin2pi(v->click_phase) * v->click_env;
            v->click_phase += click_inc;
            if (v->click_phase >= 1.0f) v->click_phase -= 1.0f;
            const float x = fw_rng_bipolar(&v->rng);
            const float v3 = x - v->ic2;
            const float v1 = a1 * v->ic1 + a2 * v3;
            const float v2 = v->ic2 + a2 * v->ic1 + a3 * v3;
            v->ic1 = 2.0f * v1 - v->ic1;
            v->ic2 = 2.0f * v2 - v->ic2;
            trs = ramp * (CLICK_GAIN * click + NOISE_GAIN * v1 * v->noise_env);
            v->click_env *= click_coef;
            v->noise_env *= noise_coef;
        }

        out[s] = body * a * body_gain + trs * trs_gain;
    }
    if (!body_alive && v->noise_env <= SILENT && v->click_env <= SILENT) v->active = 0;
    return v->active;
}

const FwKickModel fw_kick_model_classic = {
    "CLASSIC", sizeof(ClassicVoice), classic_init, classic_trigger, classic_render, 0.0f,
};
