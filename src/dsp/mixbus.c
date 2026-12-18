#include "dsp/mixbus.h"

static const FwPortDesc k_in[FW_BUS_NUM_IN] = {
    {"synth", FW_PORT_AUDIO, 0.0f, 0},
    {"kick", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwPortDesc k_out[FW_BUS_NUM_OUT] = {
    {"out", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_BUS_NUM_PARAMS] = {
    // Synth sits ~3 dB under the kick so a full-velocity kick plus a synth
    // note stays below the output limiter's knee at default settings.
    {"SYNTH", "dB", 0.0f, 2.0f, 0.7f, FW_CURVE_SQUARE, 15.0f},
    {"KICK", "dB", 0.0f, 2.0f, 1.0f, FW_CURVE_SQUARE, 15.0f},
};

static void bus_process(FwModule* m, int n) {
    const float* a = m->in[FW_BUS_IN_SYNTH];
    const float* b = m->in[FW_BUS_IN_KICK];
    float* out = m->out[FW_BUS_OUT];
    for (int s = 0; s < n; ++s) {
        const float ga = fw_param_next(&m->params[FW_BUS_P_SYNTH]);
        const float gb = fw_param_next(&m->params[FW_BUS_P_KICK]);
        out[s] = a[s] * ga + b[s] * gb;
    }
}

const FwModuleClass fw_mixbus_class = {
    "MIX", FW_BUS_NUM_IN, FW_BUS_NUM_OUT, FW_BUS_NUM_PARAMS, k_in, k_out, k_params, NULL, bus_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_mixbus_init(FwMixBus* b, const char* label, float sample_rate) {
    fw_module_init(&b->m, &fw_mixbus_class, label, sample_rate);
}
