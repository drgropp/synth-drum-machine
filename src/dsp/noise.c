#include "dsp/noise.h"

#include <string.h>

#include "dsp/dsp_math.h"

static const FwParamDesc k_params[FW_NOISE_NUM_PARAMS] = {
    {"LEVEL", "dB", 0.0f, 1.0f, 1.0f, FW_CURVE_SQUARE, 15.0f},
};
static const FwPortDesc k_out[FW_NOISE_NUM_OUT] = {
    {"white", FW_PORT_AUDIO, 0.0f, 0},
    {"pink", FW_PORT_AUDIO, 0.0f, 0},
};

static void noise_reset(FwModule* m) {
    FwNoise* x = (FwNoise*)m;
    memset(x->b, 0, sizeof x->b);
}

static void noise_process(FwModule* m, int n) {
    FwNoise* x = (FwNoise*)m;
    float* w = m->out[FW_NOISE_OUT_WHITE];
    float* p = m->out[FW_NOISE_OUT_PINK];
    float* b = x->b;
    for (int s = 0; s < n; ++s) {
        const float level = fw_param_next(&m->params[FW_NOISE_P_LEVEL]);
        const float white = fw_rng_bipolar(&x->rng);
        // Pink: Paul Kellet's refined filter (accurate to ~0.05 dB above 9 Hz).
        b[0] = 0.99886f * b[0] + white * 0.0555179f;
        b[1] = 0.99332f * b[1] + white * 0.0750759f;
        b[2] = 0.96900f * b[2] + white * 0.1538520f;
        b[3] = 0.86650f * b[3] + white * 0.3104856f;
        b[4] = 0.55000f * b[4] + white * 0.5329522f;
        b[5] = -0.7616f * b[5] - white * 0.0168980f;
        const float pink = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + white * 0.5362f;
        b[6] = white * 0.115926f;
        w[s] = white * FW_AUDIO_V * level;
        p[s] = pink * (0.2f * FW_AUDIO_V) * level; // ~unity-peak scaling
    }
}

const FwModuleClass fw_noise_class = {
    "NOISE", FW_NOISE_NUM_IN, FW_NOISE_NUM_OUT, FW_NOISE_NUM_PARAMS, NULL, k_out, k_params, noise_reset, noise_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_noise_init(FwNoise* x, const char* label, float sample_rate, unsigned seed) {
    fw_rng_seed(&x->rng, fw_seed_mix(seed, 7));
    fw_module_init(&x->m, &fw_noise_class, label, sample_rate);
}
