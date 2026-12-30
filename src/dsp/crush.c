#include "dsp/crush.h"

#include <math.h>

static const FwPortDesc k_in[FW_CRUSH_NUM_IN] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 1 + FW_CRUSH_IN_L}, // unpatched R copies L
};
static const FwPortDesc k_out[FW_CRUSH_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_CRUSH_NUM_PARAMS] = {
    {"BITS", "", 2.0f, 16.0f, 8.0f, FW_CURVE_LINEAR, 20.0f},
    {"RATE", "Hz", 500.0f, 48000.0f, 12000.0f, FW_CURVE_EXP, 20.0f},
    {"MIX", "%", 0.0f, 1.0f, 1.0f, FW_CURVE_LINEAR, 20.0f},
};

static void crush_reset(FwModule* m) {
    FwCrush* c = (FwCrush*)m;
    c->phase = 1.0f; // take the first sample at once
    c->held[0] = c->held[1] = 0.0f;
}

static void crush_process(FwModule* m, int n) {
    FwCrush* c = (FwCrush*)m;
    const float* in[2] = {fw_in_c(m, FW_CRUSH_IN_L, 0), fw_in_c(m, FW_CRUSH_IN_R, 0)};
    float* out[2] = {fw_out_c(m, FW_CRUSH_OUT_L, 0), fw_out_c(m, FW_CRUSH_OUT_R, 0)};
    for (int s = 0; s < n; ++s) {
        const float bits = roundf(fw_param_next(&m->params[FW_CRUSH_P_BITS]));
        const float rate = fw_param_next(&m->params[FW_CRUSH_P_RATE]);
        const float mix = fw_param_next(&m->params[FW_CRUSH_P_MIX]);
        const float step = 5.0f / exp2f(bits - 1.0f);
        const float inc = fminf(1.0f, rate / m->sample_rate);
        c->phase += inc;
        const int take = c->phase >= 1.0f;
        if (take) c->phase -= floorf(c->phase);
        for (int i = 0; i < 2; ++i) {
            const float x = in[i][s];
            if (take) c->held[i] = x;
            const float wet = step * roundf(c->held[i] / step);
            out[i][s] = x + mix * (wet - x);
        }
    }
}

const FwModuleClass fw_crush_class = {
    "CRUSH", FW_CRUSH_NUM_IN, FW_CRUSH_NUM_OUT, FW_CRUSH_NUM_PARAMS, k_in, k_out, k_params, crush_reset, crush_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_crush_init(FwCrush* c, const char* label, float sample_rate) {
    fw_module_init(&c->m, &fw_crush_class, label, sample_rate);
}
