#include "dsp/chorus.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"

#define BBD_LP_HZ 9000.0f  // anti-aliasing / reconstruction filters
#define BBD_SAT_AMOUNT 0.35f
#define BBD_RANGE_V 4.0f
#define HISS 0.0015f       // volts rms, about -70 dB below a 5 V signal

static const FwPortDesc k_in[FW_CHO_NUM_IN] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 1 + FW_CHO_IN_L},
};
static const FwPortDesc k_out[FW_CHO_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_CHO_NUM_PARAMS] = {
    {"RATE", "Hz", 0.05f, 5.0f, 0.5f, FW_CURVE_EXP, 20.0f},
    {"DEPTH", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 20.0f},
    {"MIX", "%", 0.0f, 1.0f, 0.6f, FW_CURVE_LINEAR, 20.0f},
    {"MODE", "|SOFT|DEEP", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

static void chorus_reset(FwModule* m) {
    FwChorus* c = (FwChorus*)m;
    memset(c->buf, 0, sizeof c->buf);
    c->pos = 0;
    c->phase = 0.0;
    c->pre1 = c->pre2 = c->post_l1 = c->post_l2 = c->post_r1 = c->post_r2 = 0.0f;
    const int f1 = c->sat_l.force_1x, f2 = c->sat_r.force_1x;
    fw_sat_init(&c->sat_l);
    fw_sat_init(&c->sat_r);
    c->sat_l.force_1x = f1, c->sat_r.force_1x = f2;
}

static inline float tri(double ph) { // -1 .. 1 triangle, phase in cycles
    const float p = (float)(ph - floor(ph));
    return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
}

// Linear read `back` samples behind the write head (the BBD's own clock
// smears the signal anyway; the low-pass after it hides the rest).
static inline float read_at(const float* buf, int pos, float back) {
    const float rp = (float)pos - back;
    const float fl = floorf(rp);
    const float f = rp - fl;
    const int i = (int)fl;
    const float a = buf[i & (FW_CHO_LEN - 1)], b = buf[(i + 1) & (FW_CHO_LEN - 1)];
    return a + f * (b - a);
}

static void chorus_process(FwModule* m, int n) {
    FwChorus* c = (FwChorus*)m;
    const float sr = m->sample_rate;
    const int deep = fw_param_advance(&m->params[FW_CHO_P_MODE], n) > 0.5f;
    const float lp = 1.0f - fw_expf(-FW_TWO_PI * BBD_LP_HZ / sr);
    const float base = (deep ? 0.012f : 0.007f) * sr, sweep = (deep ? 0.006f : 0.0035f) * sr;
    const float* in_l = m->in[FW_CHO_IN_L];
    const float* in_r = m->in[FW_CHO_IN_R];
    float* out_l = m->out[FW_CHO_OUT_L];
    float* out_r = m->out[FW_CHO_OUT_R];
    float wl[FW_BLOCK], wr[FW_BLOCK], mixes[FW_BLOCK];
    for (int s = 0; s < n; ++s) {
        const float rate = fw_param_next(&m->params[FW_CHO_P_RATE]) * (deep ? 1.6f : 1.0f);
        const float depth = fw_param_next(&m->params[FW_CHO_P_DEPTH]);
        mixes[s] = fw_param_next(&m->params[FW_CHO_P_MIX]);
        c->phase += rate / sr;
        if (c->phase >= 1.0) c->phase -= 1.0;
        // Into the "chip": the mono sum, band-limited, with a little hiss.
        const float x = 0.5f * (in_l[s] + in_r[s]) + c->hiss * fw_rng_bipolar(&c->rng) * 1.73f;
        c->pre1 += lp * (x - c->pre1);
        c->pre2 += lp * (c->pre1 - c->pre2);
        c->buf[c->pos] = c->pre2;
        const float sw = sweep * depth;
        float l, r;
        if (deep) {
            const float t0 = read_at(c->buf, c->pos, base + sw * tri(c->phase));
            const float t1 = read_at(c->buf, c->pos, base + sw * tri(c->phase + 1.0 / 3.0));
            const float t2 = read_at(c->buf, c->pos, base + sw * tri(c->phase + 2.0 / 3.0));
            l = 0.62f * t0 + 0.31f * t1 + 0.07f * t2;
            r = 0.07f * t0 + 0.31f * t1 + 0.62f * t2;
        } else {
            l = read_at(c->buf, c->pos, base + sw * tri(c->phase));
            r = read_at(c->buf, c->pos, base - sw * tri(c->phase));
        }
        c->pos = (c->pos + 1) & (FW_CHO_LEN - 1);
        // Out of the chip: reconstruction low-pass.
        c->post_l1 += lp * (l - c->post_l1);
        c->post_l2 += lp * (c->post_l1 - c->post_l2);
        c->post_r1 += lp * (r - c->post_r1);
        c->post_r2 += lp * (c->post_r1 - c->post_r2);
        wl[s] = c->post_l2;
        wr[s] = c->post_r2;
    }
    // The chip's saturation, oversampled.
    fw_sat_block(&c->sat_l, wl, n, BBD_SAT_AMOUNT, BBD_RANGE_V, sr);
    fw_sat_block(&c->sat_r, wr, n, BBD_SAT_AMOUNT, BBD_RANGE_V, sr);
    for (int s = 0; s < n; ++s) {
        const float dry = 1.0f - 0.5f * mixes[s], wet = 0.5f * mixes[s]; // at 1: half and half
        out_l[s] = dry * in_l[s] + wet * wl[s];
        out_r[s] = dry * in_r[s] + wet * wr[s];
    }
}

const FwModuleClass fw_chorus_class = {
    "CHORUS", FW_CHO_NUM_IN, FW_CHO_NUM_OUT, FW_CHO_NUM_PARAMS, k_in, k_out, k_params, chorus_reset, chorus_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_chorus_init(FwChorus* c, const char* label, float sample_rate, uint32_t seed) {
    c->sat_l.force_1x = c->sat_r.force_1x = 0;
    c->hiss = HISS;
    fw_rng_seed(&c->rng, seed);
    fw_module_init(&c->m, &fw_chorus_class, label, sample_rate);
}
