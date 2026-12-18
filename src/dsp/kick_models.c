// The milestone 6b kick models: four characters behind the same knobs.
//
//   ANALOG BOOM  a long, round sine body through a soft saturator, with a
//                slow, deep pitch sweep and a soft transient: the big 808-ish
//                boom of an analog drum machine left to ring.
//   PUNCH CLICK  a short body pushed into a smooth clipper (a near-square
//                knock), a fast sweep and a loud, clipped click: cuts through.
//   FM           the body is a sine phase-modulated by a second one at an
//                inharmonic ratio (sqrt 2): metallic, hard-techno tones; P
//                DEPTH sets the FM index as well as the sweep, and the index
//                falls with its own envelope (bright attack, ringing body).
//   RUMBLE       a plain body that also feeds the KICK's dark internal tail
//                (kick.h): the low, rolling rumble of hypnotic techno.
//
// All use the same voice: a pitch sweep (fw_kick_pitch_shape), an
// attack / hold / exponential decay, and the transient of the classic model
// (a click tone burst plus band-passed noise), each scaled by the model.

#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/kick_model.h"
#include "dsp/rng.h"

#define LN_1000 6.90775528f
#define SILENT 1e-5f
#define TRS_RAMP_S 0.00015f
#define CLICK_RATIO 0.3f

typedef enum { BODY_SOFT, BODY_CLIP, BODY_FM, BODY_PLAIN } BodyKind;

typedef struct {
    BodyKind body;
    float sweep_time;  // x P DECAY
    float sweep_depth; // x P DEPTH
    float curve_add, curve_mul;
    float hold_mul, length_mul;
    float click_gain, noise_gain, tone_mul;
    float drive;       // body saturation (SOFT, CLIP)
    float gain;        // level match between the models
} Flavor;

static const Flavor k_boom = {BODY_SOFT, 2.6f, 1.25f, 0.0f, 0.45f, 1.6f, 1.9f, 0.25f, 0.35f, 0.6f, 1.8f, 0.74f};
static const Flavor k_punch = {BODY_CLIP, 0.55f, 1.15f, 0.3f, 1.0f, 0.35f, 0.42f, 2.4f, 1.4f, 1.4f, 3.0f, 1.0f};
static const Flavor k_fm = {BODY_FM, 1.0f, 0.45f, 0.0f, 1.0f, 1.0f, 1.0f, 0.8f, 0.6f, 1.0f, 0.0f, 0.95f};
static const Flavor k_rumble = {BODY_PLAIN, 1.0f, 1.0f, 0.0f, 1.0f, 0.8f, 0.6f, 0.7f, 0.8f, 1.0f, 0.0f, 1.0f};

#define FM_RATIO 1.41421356f

typedef struct {
    FwRng rng;
    int active;
    uint32_t n;
    double phase, mphase;
    float amp, vel;
    float click_phase, click_env, noise_env;
    float ic1, ic2;
    float idx_env; // FM index envelope, 1 -> 0
} Voice;

static void v_init(void* voice, uint32_t seed) {
    Voice* v = (Voice*)voice;
    memset(v, 0, sizeof *v);
    fw_rng_seed(&v->rng, seed);
}

static void v_trigger(void* voice, const FwKickParams* p, float velocity) {
    (void)p;
    Voice* v = (Voice*)voice;
    v->active = 1;
    v->n = 0;
    v->phase = v->mphase = 0.0;
    v->amp = 1.0f;
    v->vel = velocity;
    v->click_phase = 0.0f;
    v->click_env = v->noise_env = 1.0f;
    v->ic1 = v->ic2 = 0.0f;
    v->idx_env = 1.0f;
}

static inline float soft(float x) { return x / sqrtf(1.0f + x * x); }
// Smooth clipper: cubic below full level, flat above (harmonics fall fast).
static inline float clip3(float x) {
    x = fw_clampf(x, -1.0f, 1.0f);
    return 1.5f * x - 0.5f * x * x * x;
}

static int v_render(void* voice, const FwKickParams* p, float* out, int n, const Flavor* fl) {
    Voice* v = (Voice*)voice;
    if (!v->active) {
        memset(out, 0, sizeof(float) * (size_t)n);
        return 0;
    }
    const float sr = p->sample_rate, inv_sr = 1.0f / sr, max_hz = 0.45f * sr;
    const float length = p->length * fl->length_mul;
    const float decay_coef = fw_expf(-LN_1000 / fw_maxf(length * sr, 1.0f));
    const float noise_coef = fw_expf(-LN_1000 / fw_maxf(p->trs_decay * sr, 1.0f));
    const float click_coef = fw_expf(-LN_1000 / fw_maxf(0.25f * p->trs_decay * sr + 0.0004f * sr, 1.0f));
    const float tone = fw_minf(p->trs_tone * fl->tone_mul, max_hz);
    const float click_inc = fw_minf(tone * CLICK_RATIO, max_hz) * inv_sr;
    const float g = fw_tan_pi(tone * inv_sr);
    const float a1 = 1.0f / (1.0f + g * (g + 1.0f)), a2 = g * a1, a3 = g * a2;
    const uint32_t attack_n = (uint32_t)(p->attack * sr);
    const uint32_t hold_end = attack_n + (uint32_t)(p->hold * fl->hold_mul * sr);
    const float inv_attack = attack_n > 0 ? 1.0f / (float)attack_n : 0.0f;
    const float ramp_n = TRS_RAMP_S * sr;
    const float inv_sweep = 1.0f / fw_maxf(p->p_decay * fl->sweep_time, 1e-4f);
    const float curve = fw_clampf(p->curve * fl->curve_mul + fl->curve_add, 0.0f, 1.0f);
    const float depth = p->depth_oct * fl->sweep_depth;
    const float body_gain = FW_AUDIO_V * v->vel * fl->gain;
    const float trs_gain = FW_AUDIO_V * v->vel * p->trs_level;
    const float drive_norm = fl->drive > 0.0f ? 1.0f / soft(fl->drive) : 1.0f;
    // FM: index from P DEPTH, falling over 3x P DECAY to 30%.
    const float index0 = 0.5f + 1.1f * p->depth_oct;
    const float index_coef = fw_expf(-1.0f / fw_maxf(3.0f * p->p_decay * sr, 1.0f));

    int body_alive = 1;
    for (int s = 0; s < n; ++s, ++v->n) {
        const float t = (float)v->n * inv_sr;
        const float e = fw_kick_pitch_shape(t * inv_sweep, curve);
        const float hz = fw_minf(p->base_hz * fw_exp2f(depth * e), max_hz);
        float body;
        const float ph = (float)v->phase + p->start_phase;
        switch (fl->body) {
        case BODY_SOFT: body = soft(fl->drive * fw_sin2pi(ph)) * drive_norm; break;
        case BODY_CLIP: body = clip3(fl->drive * fw_sin2pi(ph)); break;
        case BODY_FM: {
            // sin(2 pi ph + I sin(2 pi mph)), in cycles: the index over 2 pi.
            const float idx = index0 * (0.3f + 0.7f * v->idx_env);
            v->idx_env *= index_coef;
            body = fw_sin2pi(ph + idx * (1.0f / FW_TWO_PI) * fw_sin2pi((float)v->mphase));
            v->mphase += fw_minf(hz * FM_RATIO, max_hz) * inv_sr;
            if (v->mphase >= 1.0) v->mphase -= 1.0;
            break;
        }
        default: body = fw_sin2pi(ph); break;
        }
        v->phase += hz * inv_sr;
        if (v->phase >= 1.0) v->phase -= 1.0;

        float a;
        if (v->n < attack_n) {
            a = 0.5f - 0.5f * fw_sin2pi(0.25f + 0.5f * (float)v->n * inv_attack);
        } else if (v->n < hold_end) {
            a = 1.0f;
        } else {
            a = v->amp;
            v->amp *= decay_coef;
        }
        body_alive = v->amp > SILENT;

        float trs = 0.0f;
        if (v->noise_env > SILENT || v->click_env > SILENT) {
            const float ramp = fw_minf((float)v->n / ramp_n, 1.0f);
            float click = fw_sin2pi(v->click_phase) * v->click_env;
            if (fl->body == BODY_CLIP) click = clip3(2.0f * click); // PUNCH: a hard, square-ish click
            v->click_phase += click_inc;
            if (v->click_phase >= 1.0f) v->click_phase -= 1.0f;
            const float x = fw_rng_bipolar(&v->rng);
            const float v3 = x - v->ic2;
            const float v1 = a1 * v->ic1 + a2 * v3;
            const float v2 = v->ic2 + a2 * v->ic1 + a3 * v3;
            v->ic1 = 2.0f * v1 - v->ic1;
            v->ic2 = 2.0f * v2 - v->ic2;
            trs = ramp * (0.55f * fl->click_gain * click + 2.0f * fl->noise_gain * v1 * v->noise_env);
            v->click_env *= click_coef;
            v->noise_env *= noise_coef;
        }
        out[s] = body * a * body_gain + trs * trs_gain;
    }
    if (!body_alive && v->noise_env <= SILENT && v->click_env <= SILENT) v->active = 0;
    return v->active;
}

#define MODEL(name_, ident, flavor, tail_)                                                                     \
    static int ident##_render(void* voice, const FwKickParams* p, float* out, int n) {                        \
        return v_render(voice, p, out, n, &flavor);                                                           \
    }                                                                                                          \
    const FwKickModel fw_kick_model_##ident = {name_, sizeof(Voice), v_init, v_trigger, ident##_render, tail_};

MODEL("ANALOG BOOM", boom, k_boom, 0.0f)
MODEL("PUNCH CLICK", punch, k_punch, 0.0f)
MODEL("FM", fm, k_fm, 0.0f)
MODEL("RUMBLE", rumble, k_rumble, 1.0f)

static const FwKickModel* const k_models[FW_KICK_NUM_MODELS] = {
    &fw_kick_model_classic, &fw_kick_model_boom, &fw_kick_model_punch, &fw_kick_model_fm, &fw_kick_model_rumble,
};

const FwKickModel* fw_kick_model_at(int i) { return k_models[i < 0 ? 0 : i >= FW_KICK_NUM_MODELS ? FW_KICK_NUM_MODELS - 1 : i]; }

int fw_kick_model_index(const FwKickModel* m) {
    for (int i = 0; i < FW_KICK_NUM_MODELS; ++i)
        if (k_models[i] == m) return i;
    return 0;
}
