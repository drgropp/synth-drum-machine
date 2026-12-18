#include "dsp/noise.h"

#include <string.h>

#include "dsp/dsp_math.h"

static const FwParamDesc k_params[FW_NOISE_NUM_PARAMS] = {
    {"LEVEL", "dB", 0.0f, 1.0f, 1.0f, FW_CURVE_SQUARE, 15.0f},
    {"CHANNELS", "", 1.0f, 16.0f, 1.0f, FW_CURVE_STEP, 0.0f},
};
static const FwPortDesc k_out[FW_NOISE_NUM_OUT] = {
    {"white", FW_PORT_AUDIO, 0.0f, 0},
    {"pink", FW_PORT_AUDIO, 0.0f, 0},
};

static void noise_reset(FwModule* m) {
    FwNoise* x = (FwNoise*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) memset(x->v[c].b, 0, sizeof x->v[c].b);
}

static void voice_run(FwNoiseVoice* x, const float* lv, float* w, float* p, int n);

static void noise_process(FwModule* m, int n) {
    FwNoise* x = (FwNoise*)m;
    float lv[FW_BLOCK];
    for (int s = 0; s < n; ++s) lv[s] = fw_param_next(&m->params[FW_NOISE_P_LEVEL]);
    int nch = (int)fw_param_advance(&m->params[FW_NOISE_P_CHANNELS], n);
    nch = nch < 1 ? 1 : nch > FW_MAX_CHANNELS ? FW_MAX_CHANNELS : nch;
    for (int c = 0; c < nch; ++c) voice_run(&x->v[c], lv, fw_out_c(m, FW_NOISE_OUT_WHITE, c), fw_out_c(m, FW_NOISE_OUT_PINK, c), n);
    fw_set_out_channels(m, FW_NOISE_OUT_WHITE, nch);
    fw_set_out_channels(m, FW_NOISE_OUT_PINK, nch);
}

static void voice_run(FwNoiseVoice* x, const float* lv, float* w, float* p, int n) {
    float* b = x->b;
    for (int s = 0; s < n; ++s) {
        const float level = lv[s];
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
    "NOISE", FW_NOISE_NUM_IN, FW_NOISE_NUM_OUT, FW_NOISE_NUM_PARAMS, NULL, k_out, k_params, noise_reset, noise_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_noise_init(FwNoise* x, const char* label, float sample_rate, unsigned seed) {
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) fw_rng_seed(&x->v[c].rng, fw_seed_mix(seed, c == 0 ? 7u : 7u + 0x1000u * (uint32_t)c));
    fw_module_init(&x->m, &fw_noise_class, label, sample_rate);
    for (int j = 0; j < FW_NOISE_NUM_OUT; ++j) fw_module_poly_out(&x->m, j, x->poly[j]);
}
