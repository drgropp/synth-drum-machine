#include "dsp/vca.h"

#include <math.h>

#include "dsp/dsp_math.h"

#define EXP_K 6.0f // exponential curve: ~52 dB of range across the CV

static const FwPortDesc k_in[FW_VCA_NUM_IN] = {
    {"in", FW_PORT_AUDIO, 0.0f, 0},
    {"cv", FW_PORT_CV, 0.0f, 0},
    {"vel", FW_PORT_CV, 10.0f, 0}, // unpatched: full velocity
};
static const FwPortDesc k_out[FW_VCA_NUM_OUT] = {
    {"out", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_VCA_NUM_PARAMS] = {
    {"GAIN", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"RESP", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 15.0f},
    {"VEL AMT", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 15.0f},
    FW_ANALOG_PARAM,
};

#define AN_GAIN 0.122f // +/-1 dB at full ANALOG (and the headroom: fw_analog_headroom)

float fw_vca_velocity(float v, float amount) {
    v = fw_clampf(v, 0.0f, 1.0f);
    return 1.0f - amount + amount * v * v;
}

static void vca_reset(FwModule* m) {
    ((FwVca*)m)->vel_now = 1.0f;
    fw_sat_init(&((FwVca*)m)->sat);
}

float fw_vca_curve(float x, float response) {
    x = fw_clampf(x, 0.0f, 1.0f);
    static const float k_norm = 1.0f / 402.428793f; // 1 / (e^6 - 1)
    const float ex = (fw_expf(EXP_K * x) - 1.0f) * k_norm;
    return x + (ex - x) * response;
}

static void vca_process(FwModule* m, int n) {
    const float* in = m->in[FW_VCA_IN_AUDIO];
    const float* cv = m->in[FW_VCA_IN_CV];
    const float* vel = m->in[FW_VCA_IN_VEL];
    FwVca* v = (FwVca*)m;
    float* out = m->out[FW_VCA_OUT_AUDIO];
    for (int s = 0; s < n; ++s) {
        const float gain = fw_param_next(&m->params[FW_VCA_P_GAIN]);
        const float resp = fw_param_next(&m->params[FW_VCA_P_RESPONSE]);
        const float amt = fw_param_next(&m->params[FW_VCA_P_VEL_AMT]);
        const float target = vel[s] * 0.1f;
        v->vel_now += (target - v->vel_now) * v->vel_coeff;
        out[s] = in[s] * fw_vca_curve(gain + cv[s] * 0.1f, resp) * fw_vca_velocity(v->vel_now, amt);
    }
    // ANALOG (skipped at 0).
    const float an = m->params[FW_VCA_P_ANALOG].value;
    fw_param_advance(&m->params[FW_VCA_P_ANALOG], n);
    if (an > 0.0f) {
        const float g = 1.0f + an * AN_GAIN * v->analog.tol[0];
        for (int s = 0; s < n; ++s) out[s] *= g;
    }
    fw_sat_block(&v->sat, out, n, an, fw_analog_headroom(FW_VCA_HEADROOM_V, an), m->sample_rate);
}

const FwModuleClass fw_vca_class = {
    "VCA", FW_VCA_NUM_IN, FW_VCA_NUM_OUT, FW_VCA_NUM_PARAMS, k_in, k_out, k_params, vca_reset, vca_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_vca_init(FwVca* v, const char* label, float sample_rate) {
    v->vel_coeff = fw_onepole_coeff(0.5f, sample_rate);
    fw_analog_seed(&v->analog, 0);
    fw_module_init(&v->m, &fw_vca_class, label, sample_rate);
}

void fw_vca_seed(FwVca* v, uint32_t seed) { fw_analog_seed(&v->analog, seed); }
