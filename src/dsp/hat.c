#include "dsp/hat.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/polyblep.h"
#include "dsp/rng.h"

static const FwPortDesc k_in[FW_HAT_NUM_IN] = {
    {"closed", FW_PORT_GATE, 0.0f, 0},
    {"open", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 10.0f, 0},
};
static const FwPortDesc k_out[FW_HAT_NUM_OUT] = {{"out", FW_PORT_AUDIO, 0.0f, 0}};
static const FwParamDesc k_params[FW_HAT_NUM_PARAMS] = {
    {"TUNE", "Hz", 200.0f, 800.0f, 410.0f, FW_CURVE_EXP, 20.0f},
    {"TONE", "Hz", 4000.0f, 14000.0f, 8500.0f, FW_CURVE_EXP, 20.0f},
    {"CLOSED", "s", 0.01f, 0.25f, 0.05f, FW_CURVE_EXP, 20.0f},
    {"OPEN", "s", 0.08f, 1.5f, 0.5f, FW_CURVE_EXP, 20.0f},
    {"DRIVE", "%", 0.0f, 1.0f, 0.1f, FW_CURVE_LINEAR, 20.0f},
    {"ACCENT", "%", 0.0f, 1.0f, 0.6f, FW_CURVE_LINEAR, 20.0f},
    {"LEVEL", "dB", 0.0f, 1.0f, 1.0f, FW_CURVE_SQUARE, 20.0f},
};

// ---- model v1 ---------------------------------------------------------------

#define N_OSC 6
#define ATTACK_S 0.0003f
#define NOISE_MIX 0.25f
#define OUT_GAIN 9.0f
static const float k_ratio[N_OSC] = {1.0f, 1.4471f, 1.6170f, 1.9265f, 2.5028f, 2.6637f};

typedef struct {
    float a1, a2, a3, k, ic1, ic2;
} Svf; // TPT state-variable filter

static void svf_set(Svf* f, float fc, float q, float sr) {
    const float g = fw_tan_pi(fw_minf(fc / sr, 0.45f));
    f->k = 1.0f / q;
    f->a1 = 1.0f / (1.0f + g * (g + f->k));
    f->a2 = g * f->a1;
    f->a3 = g * f->a2;
}
static inline void svf_run(Svf* f, float x, float* bp, float* hp) {
    const float v3 = x - f->ic2;
    const float v1 = f->a1 * f->ic1 + f->a2 * v3;
    const float v2 = f->ic2 + f->a2 * f->ic1 + f->a3 * v3;
    f->ic1 = 2.0f * v1 - f->ic1;
    f->ic2 = 2.0f * v2 - f->ic2;
    *bp = v1;
    *hp = x - f->k * v1 - v2;
}

typedef struct {
    FwRng rng;
    float sr, ph[N_OSC];
    Svf band, low;
    float amp, k, vel, atk, atk_step;
} HatVoice;

static void hv_init(void* v, uint32_t seed) {
    HatVoice* h = v;
    fw_rng_seed(&h->rng, seed);
    // Free-running phases, spread so the first hit isn't all edges at once.
    for (int i = 0; i < N_OSC; ++i) h->ph[i] = fw_rng_unit(&h->rng);
}

static void hv_trigger(void* vv, const FwDrumParams* p, float velocity, int kind) {
    HatVoice* h = vv;
    const float sr = p->sample_rate;
    h->sr = sr;
    const float tone = p->p[FW_HAT_P_TONE];
    svf_set(&h->band, tone, 1.4f, sr);
    svf_set(&h->low, tone * 0.7f, 0.7f, sr);
    h->band.ic1 = h->band.ic2 = h->low.ic1 = h->low.ic2 = 0.0f;
    h->amp = 1.0f;
    h->k = fw_drum_decay_coeff(kind == FW_HAT_KIND_OPEN ? p->p[FW_HAT_P_OPEN] : p->p[FW_HAT_P_CLOSED], sr);
    h->vel = velocity;
    h->atk = 0.0f;
    h->atk_step = 1.0f / (ATTACK_S * sr);
}

static int hv_render(void* vv, const FwDrumParams* p, float* out, int n) {
    HatVoice* h = vv;
    const float base = p->p[FW_HAT_P_TUNE] / h->sr;
    const float g = OUT_GAIN * h->vel;
    for (int i = 0; i < n; ++i) {
        float sq = 0.0f;
        for (int o = 0; o < N_OSC; ++o) {
            const float dt = base * k_ratio[o];
            float t = h->ph[o] + dt;
            t -= floorf(t);
            h->ph[o] = t;
            float x = t < 0.5f ? 1.0f : -1.0f;
            x += fw_polyblep(t, dt);
            float t2 = t + 0.5f;
            t2 -= floorf(t2);
            x -= fw_polyblep(t2, dt);
            sq += x;
        }
        const float x = sq * (1.0f / N_OSC) + NOISE_MIX * fw_rng_bipolar(&h->rng);
        float bp, hp, bp2, hp2;
        svf_run(&h->band, x, &bp, &hp);
        svf_run(&h->low, bp, &bp2, &hp2);
        h->atk = fw_minf(h->atk + h->atk_step, 1.0f);
        out[i] = g * hp2 * h->amp * h->atk;
        h->amp *= h->k;
    }
    return h->amp > 1e-4f;
}

const FwDrumModel fw_hat_model_v1 = {"v1", sizeof(HatVoice), hv_init, hv_trigger, hv_render};

// ---- module -------------------------------------------------------------------

static void snapshot(FwHat* h, int n) {
    FwModule* m = &h->m;
    h->snap.sample_rate = m->sample_rate;
    for (int i = 0; i <= FW_HAT_P_OPEN; ++i) h->snap.p[i] = fw_param_advance(&m->params[i], n);
    h->acc_amt = fw_param_advance(&m->params[FW_HAT_P_ACCENT], n);
}

static void hat_reset(FwModule* m) { fw_drum_host_reset(&((FwHat*)m)->host); }

static void hat_process(FwModule* m, int n) {
    FwHat* h = (FwHat*)m;
    snapshot(h, n);
    const float* trig[2] = {m->in[FW_HAT_IN_CLOSED], m->in[FW_HAT_IN_OPEN]};
    fw_drum_host_process(&h->host, &h->snap, trig, 2, m->in[FW_HAT_IN_ACCENT], h->acc_amt, &m->params[FW_HAT_P_DRIVE],
                         &m->params[FW_HAT_P_LEVEL], m->out[FW_HAT_OUT], n);
}

const FwModuleClass fw_hat_class = {
    "HAT", FW_HAT_NUM_IN, FW_HAT_NUM_OUT, FW_HAT_NUM_PARAMS, k_in, k_out, k_params, hat_reset, hat_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_hat_init(FwHat* h, const char* label, float sample_rate, uint32_t seed) {
    fw_module_init(&h->m, &fw_hat_class, label, sample_rate);
    fw_drum_host_init(&h->host, &fw_hat_model_v1, sample_rate, seed);
    snapshot(h, 0);
}

void fw_hat_trigger(FwHat* h, float velocity, int open) { fw_drum_host_trigger(&h->host, velocity, open ? 1 : 0); }
void fw_hat_hit(FwHat* h, float velocity, int open) {
    fw_drum_host_hit(&h->host, &h->snap, (1.0f - h->acc_amt) + h->acc_amt * fw_clampf(velocity, 0.0f, 1.0f), open ? 1 : 0);
}
unsigned fw_hat_hits(const FwHat* h) { return fw_drum_host_hits(&h->host); }
