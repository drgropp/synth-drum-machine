#include "dsp/adsr.h"

#include <math.h>

#include "dsp/dsp_math.h"

#define ATTACK_RATIO 0.3f   // aim 30% past the top: analog-looking attack curve
#define DECAY_RATIO 0.001f  // decay/release reach their goal (-60 dB) in the set time

static const FwPortDesc k_in[FW_ADSR_NUM_IN] = {
    {"gate", FW_PORT_GATE, 0.0f, 0},
    {"trig", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_ADSR_NUM_OUT] = {
    {"env", FW_PORT_CV, 0.0f, 0},
};
static const FwParamDesc k_params[FW_ADSR_NUM_PARAMS] = {
    {"ATTACK", "s", 0.0005f, 10.0f, 0.005f, FW_CURVE_EXP, 20.0f},
    {"DECAY", "s", 0.001f, 10.0f, 0.25f, FW_CURVE_EXP, 20.0f},
    {"SUSTAIN", "%", 0.0f, 1.0f, 0.7f, FW_CURVE_LINEAR, 20.0f},
    {"RELEASE", "s", 0.001f, 10.0f, 0.3f, FW_CURVE_EXP, 20.0f},
};

// One-pole coefficient so a curve aimed `ratio` past its goal arrives in `time` s.
static float stage_coeff(float time, float ratio, float sr) {
    float samples = fw_maxf(time * sr, 1.0f);
    return expf(-logf((1.0f + ratio) / ratio) / samples);
}

static void voice_reset(FwAdsrVoice* a) {
    a->stage = FW_ENV_IDLE;
    a->level = 0.0f;
    a->gate_high = a->trig_high = 0;
}

static void adsr_reset(FwModule* m) {
    FwAdsr* a = (FwAdsr*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&a->v[c]);
    a->n_ch = 1;
}

typedef struct {
    float a_coef, d_coef, r_coef, a_base, r_base;
    const float* sus;
} Shared;

static void voice_run(FwAdsrVoice* a, const Shared* sh, const float* gate, const float* trig, float* out, int n);

static void adsr_process(FwModule* m, int n) {
    FwAdsr* ad = (FwAdsr*)m;
    const float sr = m->sample_rate;

    // Rates are smoothed, then turned into coefficients once per block.
    const float att = fw_param_advance(&m->params[FW_ADSR_P_ATTACK], n);
    const float dec = fw_param_advance(&m->params[FW_ADSR_P_DECAY], n);
    const float rel = fw_param_advance(&m->params[FW_ADSR_P_RELEASE], n);
    const float a_coef = stage_coeff(att, ATTACK_RATIO, sr);
    const float d_coef = stage_coeff(dec, DECAY_RATIO, sr);
    const float r_coef = stage_coeff(rel, DECAY_RATIO, sr);
    const float a_base = (1.0f + ATTACK_RATIO) * (1.0f - a_coef);
    const float r_base = -DECAY_RATIO * (1.0f - r_coef);
    float sus_buf[FW_BLOCK];
    for (int s = 0; s < n; ++s) sus_buf[s] = fw_param_next(&m->params[FW_ADSR_P_SUSTAIN]);
    const Shared sh = {a_coef, d_coef, r_coef, a_base, r_base, sus_buf};

    const int nch = fw_poly_channels(m);
    for (int c = ad->n_ch; c < nch; ++c) voice_reset(&ad->v[c]); // a channel coming on starts fresh
    ad->n_ch = nch;
    for (int c = 0; c < nch; ++c)
        voice_run(&ad->v[c], &sh, fw_in_c(m, FW_ADSR_IN_GATE, c), fw_in_c(m, FW_ADSR_IN_TRIG, c), fw_out_c(m, FW_ADSR_OUT_ENV, c), n);
    fw_set_out_channels(m, FW_ADSR_OUT_ENV, nch);
}

static void voice_run(FwAdsrVoice* a, const Shared* sh, const float* gate, const float* trig, float* out, int n) {
    const float a_coef = sh->a_coef, d_coef = sh->d_coef, r_coef = sh->r_coef, a_base = sh->a_base, r_base = sh->r_base;
    float level = a->level;
    FwEnvStage stage = a->stage;

    for (int s = 0; s < n; ++s) {
        const float sus = sh->sus[s];

        const int g = fw_gate_read(a->gate_high, gate[s]);
        const int t = fw_gate_read(a->trig_high, trig[s]);
        if (g && (!a->gate_high || (t && !a->trig_high))) {
            stage = FW_ENV_ATTACK; // rising gate, or retrigger while held
        } else if (!g && a->gate_high) {
            stage = FW_ENV_RELEASE;
        }
        a->gate_high = g;
        a->trig_high = t;

        switch (stage) {
        case FW_ENV_IDLE:
            level = 0.0f;
            break;
        case FW_ENV_ATTACK:
            level = a_base + level * a_coef;
            if (level >= 1.0f) {
                level = 1.0f;
                stage = FW_ENV_DECAY;
            }
            break;
        case FW_ENV_DECAY:
            level = (sus - DECAY_RATIO) * (1.0f - d_coef) + level * d_coef;
            if (level <= sus) {
                level = sus;
                stage = FW_ENV_SUSTAIN;
            }
            break;
        case FW_ENV_SUSTAIN:
            level = sus; // sustain knob is smoothed, so moving it never clicks
            break;
        case FW_ENV_RELEASE:
            level = r_base + level * r_coef;
            if (level <= 0.0f) {
                level = 0.0f;
                stage = FW_ENV_IDLE;
            }
            break;
        }
        out[s] = level * FW_GATE_HIGH_V;
    }
    a->level = level;
    a->stage = stage;
}

// Voice skipping (dsp/module.h): a channel is quiet this sub-block if it has
// finished (idle, gate low) and stays 0 V: its gate stays below the on
// threshold throughout (no attack can start: a trigger only retriggers
// while the gate is high). A held note at SUSTAIN 0 is not quiet.
static uint16_t adsr_quiet(const FwModule* m, int j, int n, int done, const FwPeek* pk) {
    const FwAdsr* ad = (const FwAdsr*)m;
    if (j != FW_ADSR_OUT_ENV) return 0;
    uint16_t own = 0;
    if (done) {
        const int nch = fw_out_channels(m, j);
        for (int c = 0; c < nch; ++c) // (finished and let go: not a held note at SUSTAIN 0)
            if (c < ad->n_ch && ad->v[c].stage == FW_ENV_IDLE && !ad->v[c].gate_high &&
                fw_block_is_zero(fw_out_c((FwModule*)m, j, c), n))
                own |= (uint16_t)(1u << c);
        return fw_quiet_view(own, nch);
    }
    const int gch = pk->in_ch(pk, FW_ADSR_IN_GATE), tch = pk->in_ch(pk, FW_ADSR_IN_TRIG);
    if (gch < 0 || tch < 0) return 0;
    const int nch = gch > tch ? (gch > 1 ? gch : 1) : (tch > 1 ? tch : 1);
    for (int c = 0; c < nch; ++c) {
        // (a channel not running yet starts fresh: idle, gate low)
        if (c < ad->n_ch && (ad->v[c].stage != FW_ENV_IDLE || ad->v[c].gate_high)) continue;
        const float* g = pk->in(pk, FW_ADSR_IN_GATE, c);
        if (!g) continue;
        int low = 1;
        for (int s = 0; s < n && low; ++s) low = !fw_gate_read(0, g[s]);
        if (low) own |= (uint16_t)(1u << c);
    }
    return fw_quiet_view(own, nch);
}

const FwModuleClass fw_adsr_class = {
    "ADSR", FW_ADSR_NUM_IN, FW_ADSR_NUM_OUT, FW_ADSR_NUM_PARAMS, k_in, k_out, k_params, adsr_reset, adsr_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, adsr_quiet, NULL,
};

void fw_adsr_init(FwAdsr* a, const char* label, float sample_rate) {
    fw_module_init(&a->m, &fw_adsr_class, label, sample_rate);
    fw_module_poly_out(&a->m, FW_ADSR_OUT_ENV, a->poly[FW_ADSR_OUT_ENV]);
}
