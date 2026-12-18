#include "dsp/snare.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/rng.h"

static const FwPortDesc k_in[FW_SNARE_NUM_IN] = {
    {"trig", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 10.0f, 0},
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
};
static const FwPortDesc k_out[FW_SNARE_NUM_OUT] = {{"out", FW_PORT_AUDIO, 0.0f, 0}};
static const FwParamDesc k_params[FW_SNARE_NUM_PARAMS] = {
    {"TUNE", "Hz", 100.0f, 400.0f, 185.0f, FW_CURVE_EXP, 20.0f},
    {"TONE", "%", 0.0f, 1.0f, 0.55f, FW_CURVE_LINEAR, 20.0f},
    {"BODY", "s", 0.03f, 0.6f, 0.14f, FW_CURVE_EXP, 20.0f},
    {"SNAP", "s", 0.04f, 0.8f, 0.22f, FW_CURVE_EXP, 20.0f},
    {"COLOR", "Hz", 600.0f, 6000.0f, 1800.0f, FW_CURVE_EXP, 20.0f},
    {"DRIVE", "%", 0.0f, 1.0f, 0.15f, FW_CURVE_LINEAR, 20.0f},
    {"ACCENT", "%", 0.0f, 1.0f, 0.6f, FW_CURVE_LINEAR, 20.0f},
    {"LEVEL", "dB", 0.0f, 1.0f, 1.0f, FW_CURVE_SQUARE, 20.0f},
};

// ---- model v1 ---------------------------------------------------------------

#define PITCH_DROP 0.6f    // body starts this much above TUNE
#define PITCH_TAU_S 0.012f
#define MODE2 1.59f
#define WIRE_ATTACK_S 0.0008f

typedef struct {
    FwRng rng;
    float sr, ph1, ph2, penv, kp;
    float amp_b, kb, amp_n, kn;
    float vel, tone;
    float hp_x1, hp_y1, hp_r, lp_y, lp_a;
    float atk, atk_step;
} SnareVoice;

static void sv_init(void* v, uint32_t seed) { fw_rng_seed(&((SnareVoice*)v)->rng, seed); }

static void sv_trigger(void* vv, const FwDrumParams* p, float velocity, int kind) {
    (void)kind;
    SnareVoice* v = vv;
    const float sr = p->sample_rate;
    v->sr = sr;
    v->ph1 = v->ph2 = 0.0f; // sines start at zero: no click from the body
    v->penv = 1.0f;
    v->kp = expf(-1.0f / (PITCH_TAU_S * sr));
    v->amp_b = v->amp_n = 1.0f;
    v->kb = fw_drum_decay_coeff(p->p[FW_SNARE_P_BODY], sr);
    v->kn = fw_drum_decay_coeff(p->p[FW_SNARE_P_SNAP], sr);
    v->vel = velocity;
    v->tone = p->p[FW_SNARE_P_TONE];
    const float color = p->p[FW_SNARE_P_COLOR];
    v->hp_r = expf(-FW_TWO_PI * color / sr);
    v->lp_a = 1.0f - expf(-FW_TWO_PI * fw_minf(color * 4.0f, 0.45f * sr) / sr);
    v->hp_x1 = v->hp_y1 = v->lp_y = 0.0f;
    v->atk = 0.0f;
    v->atk_step = 1.0f / (WIRE_ATTACK_S * sr);
}

static int sv_render(void* vv, const FwDrumParams* p, float* out, int n) {
    SnareVoice* v = vv;
    const float f0 = p->p[FW_SNARE_P_TUNE] / v->sr;
    const float gb = 3.6f * v->vel * (1.0f - 0.75f * v->tone);
    const float gn = 3.6f * v->vel * 2.2f * v->tone;
    for (int i = 0; i < n; ++i) {
        const float f = f0 * (1.0f + PITCH_DROP * v->penv);
        v->penv *= v->kp;
        v->ph1 += f;
        v->ph1 -= floorf(v->ph1);
        v->ph2 += f * MODE2;
        v->ph2 -= floorf(v->ph2);
        const float body = (0.8f * fw_sin2pi(v->ph1) + 0.35f * fw_sin2pi(v->ph2)) * v->amp_b;
        const float w = fw_rng_bipolar(&v->rng);
        const float hp = w - v->hp_x1 + v->hp_r * v->hp_y1;
        v->hp_x1 = w;
        v->hp_y1 = hp;
        v->lp_y += v->lp_a * (hp - v->lp_y);
        v->atk = fw_minf(v->atk + v->atk_step, 1.0f);
        out[i] = gb * body + gn * v->lp_y * v->amp_n * v->atk;
        v->amp_b *= v->kb;
        v->amp_n *= v->kn;
    }
    return v->amp_b > 1e-4f || v->amp_n > 1e-4f;
}

const FwDrumModel fw_snare_model_v1 = {"v1", sizeof(SnareVoice), sv_init, sv_trigger, sv_render};

// ---- module -------------------------------------------------------------------

static void snapshot(FwSnare* s, int n) {
    FwModule* m = &s->m;
    s->snap.sample_rate = m->sample_rate;
    for (int i = 0; i <= FW_SNARE_P_COLOR; ++i) s->snap.p[i] = fw_param_advance(&m->params[i], n);
    s->snap.p[FW_SNARE_P_TUNE] *= fw_exp2f(fw_clampf(m->in[FW_SNARE_IN_PITCH][0], -3.0f, 3.0f));
    s->acc_amt = fw_param_advance(&m->params[FW_SNARE_P_ACCENT], n);
}

static void snare_reset(FwModule* m) { fw_drum_host_reset(&((FwSnare*)m)->host); }

static void snare_process(FwModule* m, int n) {
    FwSnare* s = (FwSnare*)m;
    snapshot(s, n);
    const float* trig[1] = {m->in[FW_SNARE_IN_TRIG]};
    fw_drum_host_process(&s->host, &s->snap, trig, 1, m->in[FW_SNARE_IN_ACCENT], s->acc_amt, &m->params[FW_SNARE_P_DRIVE],
                         &m->params[FW_SNARE_P_LEVEL], m->out[FW_SNARE_OUT], n);
}

const FwModuleClass fw_snare_class = {
    "SNARE", FW_SNARE_NUM_IN, FW_SNARE_NUM_OUT, FW_SNARE_NUM_PARAMS, k_in, k_out, k_params, snare_reset, snare_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_snare_init(FwSnare* s, const char* label, float sample_rate, uint32_t seed) {
    fw_module_init(&s->m, &fw_snare_class, label, sample_rate);
    fw_drum_host_init(&s->host, &fw_snare_model_v1, sample_rate, seed);
    snapshot(s, 0);
}

void fw_snare_trigger(FwSnare* s, float velocity) { fw_drum_host_trigger(&s->host, velocity, 0); }
void fw_snare_hit(FwSnare* s, float velocity) {
    fw_drum_host_hit(&s->host, &s->snap, (1.0f - s->acc_amt) + s->acc_amt * fw_clampf(velocity, 0.0f, 1.0f), 0);
}
unsigned fw_snare_hits(const FwSnare* s) { return fw_drum_host_hits(&s->host); }
