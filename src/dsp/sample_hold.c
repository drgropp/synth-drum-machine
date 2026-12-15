#include "dsp/sample_hold.h"

#include "dsp/dsp_math.h"

static const FwPortDesc k_in[FW_SH_NUM_IN] = {
    {"in", FW_PORT_CV, 0.0f, 0},
    {"trig", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_SH_NUM_OUT] = {
    {"out", FW_PORT_CV, 0.0f, 0},
};

static void sh_reset(FwModule* m) {
    FwSampleHold* h = (FwSampleHold*)m;
    h->trig_high = 0;
    h->held = 0.0f;
}

static void sh_process(FwModule* m, int n) {
    FwSampleHold* h = (FwSampleHold*)m;
    const int noise = !fw_input_connected(m, FW_SH_IN);
    const float* in = m->in[FW_SH_IN];
    const float* trig = m->in[FW_SH_IN_TRIG];
    float* out = m->out[FW_SH_OUT];
    for (int s = 0; s < n; ++s) {
        const int t = fw_gate_read(h->trig_high, trig[s]);
        if (t && !h->trig_high) h->held = noise ? fw_rng_bipolar(&h->rng) * FW_AUDIO_V : in[s];
        h->trig_high = t;
        out[s] = h->held;
    }
}

const FwModuleClass fw_sample_hold_class = {
    "S&H", FW_SH_NUM_IN, FW_SH_NUM_OUT, FW_SH_NUM_PARAMS, k_in, k_out, NULL, sh_reset, sh_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_sample_hold_init(FwSampleHold* h, const char* label, float sample_rate, uint32_t seed) {
    fw_rng_seed(&h->rng, fw_seed_mix(seed, 13));
    fw_module_init(&h->m, &fw_sample_hold_class, label, sample_rate);
}
