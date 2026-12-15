#include "dsp/mixer.h"

static const FwPortDesc k_in[FW_MIX_NUM_IN] = {
    {"in1", FW_PORT_AUDIO, 0.0f, 0},
    {"in2", FW_PORT_AUDIO, 0.0f, 0},
    {"in3", FW_PORT_AUDIO, 0.0f, 0},
    {"in4", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwPortDesc k_out[FW_MIX_NUM_OUT] = {
    {"out", FW_PORT_AUDIO, 0.0f, 0},
};
// Levels are linear gains shown in dB; the square curve gives an audio taper.
static const FwParamDesc k_params[FW_MIX_NUM_PARAMS] = {
    {"LEVEL 1", "dB", 0.0f, 1.0f, 1.0f, FW_CURVE_SQUARE, 15.0f},
    {"LEVEL 2", "dB", 0.0f, 1.0f, 0.0f, FW_CURVE_SQUARE, 15.0f},
    {"LEVEL 3", "dB", 0.0f, 1.0f, 0.0f, FW_CURVE_SQUARE, 15.0f},
    {"LEVEL 4", "dB", 0.0f, 1.0f, 0.0f, FW_CURVE_SQUARE, 15.0f},
    {"MASTER", "dB", 0.0f, 2.0f, 1.0f, FW_CURVE_SQUARE, 15.0f},
};

static void mixer_process(FwModule* m, int n) {
    float* out = m->out[FW_MIX_OUT];
    for (int s = 0; s < n; ++s) {
        float sum = 0.0f;
        for (int i = 0; i < FW_MIX_NUM_IN; ++i) sum += m->in[i][s] * fw_param_next(&m->params[FW_MIX_P_L1 + i]);
        out[s] = sum * fw_param_next(&m->params[FW_MIX_P_MASTER]);
    }
}

const FwModuleClass fw_mixer_class = {
    "MIXER", FW_MIX_NUM_IN, FW_MIX_NUM_OUT, FW_MIX_NUM_PARAMS, k_in, k_out, k_params, NULL, mixer_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_mixer_init(FwMixer* x, const char* label, float sample_rate) {
    fw_module_init(&x->m, &fw_mixer_class, label, sample_rate);
}
