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

static void adsr_reset(FwModule* m) {
    FwAdsr* a = (FwAdsr*)m;
    a->stage = FW_ENV_IDLE;
    a->level = 0.0f;
    a->gate_high = a->trig_high = 0;
}

static void adsr_process(FwModule* m, int n) {
    FwAdsr* a = (FwAdsr*)m;
    const float sr = m->sample_rate;
    const float* gate = m->in[FW_ADSR_IN_GATE];
    const float* trig = m->in[FW_ADSR_IN_TRIG];
    float* out = m->out[FW_ADSR_OUT_ENV];

    // Rates are smoothed, then turned into coefficients once per block.
    const float att = fw_param_advance(&m->params[FW_ADSR_P_ATTACK], n);
    const float dec = fw_param_advance(&m->params[FW_ADSR_P_DECAY], n);
    const float rel = fw_param_advance(&m->params[FW_ADSR_P_RELEASE], n);
    const float a_coef = stage_coeff(att, ATTACK_RATIO, sr);
    const float d_coef = stage_coeff(dec, DECAY_RATIO, sr);
    const float r_coef = stage_coeff(rel, DECAY_RATIO, sr);
    const float a_base = (1.0f + ATTACK_RATIO) * (1.0f - a_coef);
    const float r_base = -DECAY_RATIO * (1.0f - r_coef);

    float level = a->level;
    FwEnvStage stage = a->stage;

    for (int s = 0; s < n; ++s) {
        const float sus = fw_param_next(&m->params[FW_ADSR_P_SUSTAIN]);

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

const FwModuleClass fw_adsr_class = {
    "ADSR", FW_ADSR_NUM_IN, FW_ADSR_NUM_OUT, FW_ADSR_NUM_PARAMS, k_in, k_out, k_params, adsr_reset, adsr_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_adsr_init(FwAdsr* a, const char* label, float sample_rate) {
    fw_module_init(&a->m, &fw_adsr_class, label, sample_rate);
}
