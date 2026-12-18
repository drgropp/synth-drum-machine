#include "dsp/mixer.h"

#include <math.h>
#include <string.h>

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
    FW_ANALOG_PARAM,
    {"MODE", "|SUM|POLY", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

#define AN_LEVEL 0.0965f // +/-0.8 dB at full ANALOG (and the headroom: fw_analog_headroom)

static void mixer_reset(FwModule* m) {
    FwMixer* x = (FwMixer*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) fw_sat_init(&x->v[c].sat);
    x->n_ch = 1;
}

const float* fw_mix_sum_channels(const FwModule* m, int i, float* buf, int n) {
    const int ch = fw_in_channels(m, i);
    if (ch <= 1) return m->in[i];
    for (int s = 0; s < n; ++s) buf[s] = m->in[i][s];
    for (int c = 1; c < ch; ++c) {
        const float* x = fw_in_c(m, i, c);
        for (int s = 0; s < n; ++s) buf[s] += x[s];
    }
    return buf;
}

// One mix: in[i] (n samples) at levels lv[i], master mst, through voice v.
static void mix_sum(FwMixerVoice* v, const float* const* in, float (*lv)[FW_BLOCK], const float* mst, float an, float* out,
                    int n) {
    if (an > 0.0f) {
        float tol[FW_MIX_NUM_IN];
        for (int i = 0; i < FW_MIX_NUM_IN; ++i) tol[i] = 1.0f + an * AN_LEVEL * v->analog.tol[i];
        for (int s = 0; s < n; ++s) {
            float sum = 0.0f;
            for (int i = 0; i < FW_MIX_NUM_IN; ++i) sum += in[i][s] * lv[i][s] * tol[i];
            out[s] = sum * mst[s];
        }
    } else {
        for (int s = 0; s < n; ++s) {
            float sum = 0.0f;
            for (int i = 0; i < FW_MIX_NUM_IN; ++i) sum += in[i][s] * lv[i][s];
            out[s] = sum * mst[s];
        }
    }
}

static void mix_one(FwMixerVoice* v, const float* const* in, float (*lv)[FW_BLOCK], const float* mst, float an, float* out,
                    int n, float sr) {
    mix_sum(v, in, lv, mst, an, out, n);
    fw_sat_block(&v->sat, out, n, an, fw_analog_headroom(FW_MIXER_HEADROOM_V, an), sr);
}

static void mixer_process(FwModule* m, int n) {
    FwMixer* x = (FwMixer*)m;
    const float an = m->params[FW_MIX_P_ANALOG].value;
    fw_param_advance(&m->params[FW_MIX_P_ANALOG], n);
    const int poly = lroundf(fw_param_advance(&m->params[FW_MIX_P_MODE], n)) == FW_MIX_MODE_POLY;
    float lv[FW_MIX_NUM_IN][FW_BLOCK], mst[FW_BLOCK];
    for (int s = 0; s < n; ++s) {
        for (int i = 0; i < FW_MIX_NUM_IN; ++i) lv[i][s] = fw_param_next(&m->params[FW_MIX_P_L1 + i]);
        mst[s] = fw_param_next(&m->params[FW_MIX_P_MASTER]);
    }
    const int nch = poly ? fw_poly_channels(m) : 1;
    for (int c = x->n_ch; c < nch; ++c) fw_sat_init(&x->v[c].sat);
    x->n_ch = nch;
    const float* in[FW_MIX_NUM_IN];
    if (!poly) {
        float sums[FW_MIX_NUM_IN][FW_BLOCK];
        for (int i = 0; i < FW_MIX_NUM_IN; ++i) in[i] = fw_mix_sum_channels(m, i, sums[i], n);
        mix_one(&x->v[0], in, lv, mst, an, m->out[FW_MIX_OUT], n, m->sample_rate);
    } else {
        FwSat* sats[FW_MAX_CHANNELS];
        float* outs[FW_MAX_CHANNELS];
        int k = 0;
        for (int c = 0; c < nch; ++c) {
            if (nch > 1 && ((m->skip >> c) & 1u)) { // voice skipping (dsp/module.h): left as it is, 0 V out
                memset(fw_out_c(m, FW_MIX_OUT, c), 0, sizeof(float) * (size_t)n);
                continue;
            }
            for (int i = 0; i < FW_MIX_NUM_IN; ++i) in[i] = fw_in_c(m, i, c);
            sats[k] = &x->v[c].sat, outs[k] = fw_out_c(m, FW_MIX_OUT, c);
            mix_sum(&x->v[c], in, lv, mst, an, outs[k++], n);
        }
        if (k) fw_sat_block_poly(sats, outs, k, n, an, fw_analog_headroom(FW_MIXER_HEADROOM_V, an), m->sample_rate);
    }
    fw_set_out_channels(m, FW_MIX_OUT, nch);
}

const FwModuleClass fw_mixer_class = {
    "MIXER", FW_MIX_NUM_IN, FW_MIX_NUM_OUT, FW_MIX_NUM_PARAMS, k_in, k_out, k_params, mixer_reset, mixer_process, NULL, FW_MODF_POLY | FW_MODF_VOICE, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_mixer_init(FwMixer* x, const char* label, float sample_rate) {
    fw_mixer_seed(x, 0);
    fw_module_init(&x->m, &fw_mixer_class, label, sample_rate);
    fw_module_poly_out(&x->m, FW_MIX_OUT, x->poly[FW_MIX_OUT]);
}

void fw_mixer_seed(FwMixer* x, uint32_t seed) { fw_analog_seed_voices(&x->v[0].analog, sizeof x->v[0], FW_MAX_CHANNELS, seed); }
