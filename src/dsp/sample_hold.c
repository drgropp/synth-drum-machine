#include "dsp/sample_hold.h"

#include "dsp/dsp_math.h"

static const FwPortDesc k_in[FW_SH_NUM_IN] = {
    {"in", FW_PORT_CV, 0.0f, 0},
    {"trig", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_SH_NUM_OUT] = {
    {"out", FW_PORT_CV, 0.0f, 0},
};

static void voice_reset(FwShVoice* h) {
    h->trig_high = 0;
    h->held = 0.0f;
}

static void sh_reset(FwModule* m) {
    FwSampleHold* sh = (FwSampleHold*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&sh->v[c]);
    sh->n_ch = 1;
}

static void sh_process(FwModule* m, int n) {
    FwSampleHold* sh = (FwSampleHold*)m;
    const int noise = !fw_input_connected(m, FW_SH_IN);
    const int nch = fw_poly_channels(m);
    for (int c = sh->n_ch; c < nch; ++c) voice_reset(&sh->v[c]);
    sh->n_ch = nch;
    for (int c = 0; c < nch; ++c) {
        FwShVoice* h = &sh->v[c];
        const float* in = fw_in_c(m, FW_SH_IN, c);
        const float* trig = fw_in_c(m, FW_SH_IN_TRIG, c);
        float* out = fw_out_c(m, FW_SH_OUT, c);
        for (int s = 0; s < n; ++s) {
            const int t = fw_gate_read(h->trig_high, trig[s]);
            if (t && !h->trig_high) h->held = noise ? fw_rng_bipolar(&h->rng) * FW_AUDIO_V : in[s];
            h->trig_high = t;
            out[s] = h->held;
        }
    }
    fw_set_out_channels(m, FW_SH_OUT, nch);
}

const FwModuleClass fw_sample_hold_class = {
    "S&H", FW_SH_NUM_IN, FW_SH_NUM_OUT, FW_SH_NUM_PARAMS, k_in, k_out, NULL, sh_reset, sh_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_sample_hold_init(FwSampleHold* h, const char* label, float sample_rate, uint32_t seed) {
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) fw_rng_seed(&h->v[c].rng, fw_seed_mix(seed, c == 0 ? 13u : 13u + 0x1000u * (uint32_t)c));
    fw_module_init(&h->m, &fw_sample_hold_class, label, sample_rate);
    fw_module_poly_out(&h->m, FW_SH_OUT, h->poly[FW_SH_OUT]);
}
