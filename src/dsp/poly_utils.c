#include "dsp/poly_utils.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"

// ---------------------------------------------------------------- MERGE

static const FwPortDesc k_merge_in[FW_MERGE_NUM_IN] = {
    {"1", FW_PORT_CV, 0.0f, 0},  {"2", FW_PORT_CV, 0.0f, 0},  {"3", FW_PORT_CV, 0.0f, 0},  {"4", FW_PORT_CV, 0.0f, 0},
    {"5", FW_PORT_CV, 0.0f, 0},  {"6", FW_PORT_CV, 0.0f, 0},  {"7", FW_PORT_CV, 0.0f, 0},  {"8", FW_PORT_CV, 0.0f, 0},
    {"9", FW_PORT_CV, 0.0f, 0},  {"10", FW_PORT_CV, 0.0f, 0}, {"11", FW_PORT_CV, 0.0f, 0}, {"12", FW_PORT_CV, 0.0f, 0},
    {"13", FW_PORT_CV, 0.0f, 0}, {"14", FW_PORT_CV, 0.0f, 0}, {"15", FW_PORT_CV, 0.0f, 0}, {"16", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_merge_out[FW_MERGE_NUM_OUT] = {{"poly", FW_PORT_CV, 0.0f, 0}};
static const FwParamDesc k_merge_params[FW_MERGE_NUM_PARAMS] = {
    {"CHANNELS", "", 0.0f, 16.0f, 0.0f, FW_CURVE_STEP, 0.0f}, // 0 = auto
};

static void merge_process(FwModule* m, int n) {
    int nch = (int)lroundf(fw_param_advance(&m->params[FW_MERGE_P_CHANNELS], n));
    if (nch <= 0) { // auto: up to the highest patched input
        nch = 1;
        for (int i = 0; i < FW_MERGE_NUM_IN; ++i)
            if (m->patched & (1u << i)) nch = i + 1;
    }
    if (nch > FW_MAX_CHANNELS) nch = FW_MAX_CHANNELS;
    for (int c = 0; c < nch; ++c) memcpy(fw_out_c(m, FW_MERGE_OUT, c), m->in[c], sizeof(float) * (size_t)n);
    fw_set_out_channels(m, FW_MERGE_OUT, nch);
}

const FwModuleClass fw_merge_class = {
    "MERGE", FW_MERGE_NUM_IN, FW_MERGE_NUM_OUT, FW_MERGE_NUM_PARAMS, k_merge_in, k_merge_out, k_merge_params, NULL,
    merge_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_merge_init(FwMerge* x, const char* label, float sample_rate) {
    fw_module_init(&x->m, &fw_merge_class, label, sample_rate);
    fw_module_poly_out(&x->m, FW_MERGE_OUT, x->poly[FW_MERGE_OUT]);
}

// ---------------------------------------------------------------- SPLIT

static const FwPortDesc k_split_in[FW_SPLIT_NUM_IN] = {{"poly", FW_PORT_CV, 0.0f, 0}};
static const FwPortDesc k_split_out[FW_SPLIT_NUM_OUT] = {
    {"1", FW_PORT_CV, 0.0f, 0},  {"2", FW_PORT_CV, 0.0f, 0},  {"3", FW_PORT_CV, 0.0f, 0},  {"4", FW_PORT_CV, 0.0f, 0},
    {"5", FW_PORT_CV, 0.0f, 0},  {"6", FW_PORT_CV, 0.0f, 0},  {"7", FW_PORT_CV, 0.0f, 0},  {"8", FW_PORT_CV, 0.0f, 0},
    {"9", FW_PORT_CV, 0.0f, 0},  {"10", FW_PORT_CV, 0.0f, 0}, {"11", FW_PORT_CV, 0.0f, 0}, {"12", FW_PORT_CV, 0.0f, 0},
    {"13", FW_PORT_CV, 0.0f, 0}, {"14", FW_PORT_CV, 0.0f, 0}, {"15", FW_PORT_CV, 0.0f, 0}, {"16", FW_PORT_CV, 0.0f, 0},
};

static void split_process(FwModule* m, int n) {
    FwSplit* x = (FwSplit*)m;
    const int ch = fw_in_channels(m, FW_SPLIT_IN);
    for (int c = 0; c < FW_SPLIT_NUM_OUT; ++c) {
        if (c < ch) memcpy(m->out[c], fw_in_c(m, FW_SPLIT_IN, c), sizeof(float) * (size_t)n);
        else memset(m->out[c], 0, sizeof(float) * (size_t)n);
    }
    atomic_store_explicit(&x->channels, ch, memory_order_relaxed);
}

const FwModuleClass fw_split_class = {
    "SPLIT", FW_SPLIT_NUM_IN, FW_SPLIT_NUM_OUT, FW_SPLIT_NUM_PARAMS, k_split_in, k_split_out, NULL, NULL,
    split_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_split_init(FwSplit* x, const char* label, float sample_rate) {
    atomic_init(&x->channels, 1);
    fw_module_init(&x->m, &fw_split_class, label, sample_rate);
}

int fw_split_channels(const FwSplit* x) { return atomic_load_explicit(&((FwSplit*)x)->channels, memory_order_relaxed); }

// ---------------------------------------------------------------- POLY SUM

static const FwPortDesc k_psum_in[FW_PSUM_NUM_IN] = {
    {"in", FW_PORT_AUDIO, 0.0f, 0},
    {"pan", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_psum_out[FW_PSUM_NUM_OUT] = {
    {"mono", FW_PORT_AUDIO, 0.0f, 0},
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_psum_params[FW_PSUM_NUM_PARAMS] = {
    {"LEVEL", "dB", 0.0f, 2.0f, 1.0f, FW_CURVE_SQUARE, 15.0f},
    {"SPREAD", "%", 0.0f, 1.0f, 0.6f, FW_CURVE_LINEAR, 20.0f},
};

void fw_poly_pan(float p, float* gl, float* gr) {
    p = fw_clampf(p, -1.0f, 1.0f);
    const float a = (p + 1.0f) * (FW_PI * 0.25f); // 0 .. pi/2
    *gl = cosf(a) * 1.41421356f;
    *gr = sinf(a) * 1.41421356f;
}

static void psum_process(FwModule* m, int n) {
    FwPolySum* x = (FwPolySum*)m;
    const int ch = fw_in_channels(m, FW_PSUM_IN);
    const int have_pan = fw_input_connected(m, FW_PSUM_IN_PAN);
    const float spread = fw_param_advance(&m->params[FW_PSUM_P_SPREAD], n);
    float lv[FW_BLOCK];
    for (int s = 0; s < n; ++s) lv[s] = fw_param_next(&m->params[FW_PSUM_P_LEVEL]);
    float* mono = m->out[FW_PSUM_OUT_MONO];
    float* l = m->out[FW_PSUM_OUT_L];
    float* r = m->out[FW_PSUM_OUT_R];
    memset(mono, 0, sizeof(float) * (size_t)n);
    memset(l, 0, sizeof(float) * (size_t)n);
    memset(r, 0, sizeof(float) * (size_t)n);
    for (int c = 0; c < ch; ++c) {
        const float* in = fw_in_c(m, FW_PSUM_IN, c);
        if (have_pan) {
            const float* pan = fw_in_c(m, FW_PSUM_IN_PAN, c);
            for (int s = 0; s < n; ++s) {
                float gl, gr;
                fw_poly_pan(pan[s] * 0.2f * spread, &gl, &gr);
                mono[s] += in[s];
                l[s] += in[s] * gl;
                r[s] += in[s] * gr;
            }
        } else {
            const float p = ch > 1 ? spread * (2.0f * (float)c / (float)(ch - 1) - 1.0f) : 0.0f;
            float gl, gr;
            fw_poly_pan(p, &gl, &gr);
            for (int s = 0; s < n; ++s) {
                mono[s] += in[s];
                l[s] += in[s] * gl;
                r[s] += in[s] * gr;
            }
        }
    }
    for (int s = 0; s < n; ++s) mono[s] *= lv[s], l[s] *= lv[s], r[s] *= lv[s];
    atomic_store_explicit(&x->channels, ch, memory_order_relaxed);
}

const FwModuleClass fw_poly_sum_class = {
    "POLY SUM", FW_PSUM_NUM_IN, FW_PSUM_NUM_OUT, FW_PSUM_NUM_PARAMS, k_psum_in, k_psum_out, k_psum_params, NULL,
    psum_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_poly_sum_init(FwPolySum* x, const char* label, float sample_rate) {
    atomic_init(&x->channels, 1);
    fw_module_init(&x->m, &fw_poly_sum_class, label, sample_rate);
}

int fw_poly_sum_channels(const FwPolySum* x) { return atomic_load_explicit(&((FwPolySum*)x)->channels, memory_order_relaxed); }
