#include "dsp/vcf.h"

#include <math.h>

#include "dsp/dsp_math.h"

#define K_MAX 2.0f   // res 0: Q = 0.5
#define K_MIN 0.02f  // res 1: Q = 50, rings for a long time but never blows up

static const FwPortDesc k_in[FW_VCF_NUM_IN] = {
    {"in", FW_PORT_AUDIO, 0.0f, 0},
    {"cv", FW_PORT_CV, 0.0f, 0},
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"mod", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_VCF_NUM_OUT] = {
    {"lp", FW_PORT_AUDIO, 0.0f, 0},
    {"bp", FW_PORT_AUDIO, 0.0f, 0},
    {"hp", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_VCF_NUM_PARAMS] = {
    {"CUTOFF", "Hz", 20.0f, 20000.0f, 1000.0f, FW_CURVE_EXP, 15.0f},
    {"RES", "%", 0.0f, 1.0f, 0.2f, FW_CURVE_LINEAR, 15.0f},
    {"CV AMT", "oct/V", -1.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"KEYTRK", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"MOD AMT", "oct/V", -1.0f, 1.0f, 0.3f, FW_CURVE_LINEAR, 15.0f},
};

float fw_vcf_damping(float res) {
    res = fw_clampf(res, 0.0f, 1.0f);
    // Perceptually even: most of the knob travel is in the musical low-Q range.
    return K_MIN + (K_MAX - K_MIN) * (1.0f - res) * (1.0f - res);
}

static void vcf_reset(FwModule* m) {
    FwVcf* f = (FwVcf*)m;
    f->ic1eq = f->ic2eq = 0.0f;
}

static void vcf_process(FwModule* m, int n) {
    FwVcf* f = (FwVcf*)m;
    const float sr = m->sample_rate;
    const float max_fc = 0.45f * sr;
    const float* in = m->in[FW_VCF_IN_AUDIO];
    const float* cv = m->in[FW_VCF_IN_CV];
    const float* pitch = m->in[FW_VCF_IN_PITCH];
    const float* mod = m->in[FW_VCF_IN_MOD];
    float* lp = m->out[FW_VCF_OUT_LP];
    float* bp = m->out[FW_VCF_OUT_BP];
    float* hp = m->out[FW_VCF_OUT_HP];
    float ic1 = f->ic1eq, ic2 = f->ic2eq;

    for (int s = 0; s < n; ++s) {
        const float cutoff = fw_param_next(&m->params[FW_VCF_P_CUTOFF]);
        const float res = fw_param_next(&m->params[FW_VCF_P_RES]);
        const float cv_amt = fw_param_next(&m->params[FW_VCF_P_CV_AMT]);
        const float keytrk = fw_param_next(&m->params[FW_VCF_P_KEYTRACK]);
        const float mod_amt = fw_param_next(&m->params[FW_VCF_P_MOD_AMT]);

        float oct = cv[s] * cv_amt + pitch[s] * keytrk + mod[s] * mod_amt;
        oct = fw_clampf(oct, -12.0f, 12.0f);
        const float fc = fw_clampf(cutoff * fw_exp2f(oct), 5.0f, max_fc);

        const float g = fw_tan_pi(fc / sr);
        const float k = fw_vcf_damping(res);
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        // Resonance gain compensation: the LP peak grows like 1/k, so trim the
        // input by sqrt(k/2) (0 dB at res 0). Keeps loudness musical.
        const float v0 = in[s] * sqrtf(k * 0.5f);

        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;

        lp[s] = v2;
        bp[s] = v1;
        hp[s] = v0 - k * v1 - v2;
    }
    // Flush tiny states to zero (no denormals when the input goes silent).
    if (fabsf(ic1) < 1e-20f) ic1 = 0.0f;
    if (fabsf(ic2) < 1e-20f) ic2 = 0.0f;
    f->ic1eq = ic1;
    f->ic2eq = ic2;
}

const FwModuleClass fw_vcf_class = {
    "VCF", FW_VCF_NUM_IN, FW_VCF_NUM_OUT, FW_VCF_NUM_PARAMS, k_in, k_out, k_params, vcf_reset, vcf_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_vcf_init(FwVcf* f, const char* label, float sample_rate) {
    fw_module_init(&f->m, &fw_vcf_class, label, sample_rate);
}
