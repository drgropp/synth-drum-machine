#include "dsp/output.h"
#include "dsp/mixer.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"

#define DC_HZ 5.0f

static const FwPortDesc k_in[FW_OUT_NUM_IN] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 1 + FW_OUT_IN_L}, // unpatched R copies L
};
static const FwPortDesc k_out[FW_OUT_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_OUT_NUM_PARAMS] = {
    {"LEVEL", "dB", 0.0f, 2.0f, 1.0f, FW_CURVE_SQUARE, 20.0f},
};

static uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

static float bitsf(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

float fw_soft_limit(float x) {
    const float a = fabsf(x);
    if (a <= FW_OUT_KNEE) return x;
    const float span = FW_OUT_CEILING - FW_OUT_KNEE;
    // tanh knee: slope 1 at the knee (no corner), approaches the ceiling.
    const float y = FW_OUT_KNEE + span * fw_tanh((a - FW_OUT_KNEE) / span);
    return x < 0.0f ? -y : y;
}

static void meter_max(atomic_uint* slot, float v) {
    // Single writer (audio thread). If the UI resets in between, at most one
    // block's peak is lost: harmless for a meter.
    float cur = bitsf(atomic_load_explicit(slot, memory_order_relaxed));
    if (v > cur) atomic_store_explicit(slot, fbits(v), memory_order_relaxed);
}

static void out_reset(FwModule* m) {
    FwOutput* o = (FwOutput*)m;
    for (int c = 0; c < 2; ++c) {
        o->dc_x1[c] = o->dc_y1[c] = 0.0f;
        fw_os_init(&o->os[c]);
    }
}

static void out_process(FwModule* m, int n) {
    FwOutput* o = (FwOutput*)m;
    // R is normalled to L; every channel of a poly cable is summed (7a).
    float sum_l[FW_BLOCK], sum_r[FW_BLOCK];
    const float* src[2] = {fw_mix_sum_channels(m, FW_OUT_IN_L, sum_l, n), fw_mix_sum_channels(m, FW_OUT_IN_R, sum_r, n)};
    float peak[2] = {0.0f, 0.0f};
    float peak_pre = 0.0f;

    for (int s = 0; s < n; ++s) {
        const float level = fw_param_next(&m->params[FW_OUT_P_LEVEL]);
        for (int c = 0; c < 2; ++c) {
            const float x = src[c][s] * FW_OUT_VOLTS_TO_FS;
            // DC blocker: one-pole high-pass.
            float y = x - o->dc_x1[c] + o->dc_r * o->dc_y1[c];
            if (fabsf(y) < 1e-20f) y = 0.0f;
            o->dc_x1[c] = x;
            o->dc_y1[c] = y;

            const float pre = y * level;
            peak_pre = fw_maxf(peak_pre, fabsf(pre));

            float up[2];
            fw_os_up(&o->os[c], pre, up);
            up[0] = fw_soft_limit(up[0]);
            up[1] = fw_soft_limit(up[1]);
            // The decimation filter can ring a hair over the ceiling: clamp.
            const float out = fw_clampf(fw_os_down(&o->os[c], up), -1.0f, 1.0f);

            m->out[c][s] = out;
            peak[c] = fw_maxf(peak[c], fabsf(out));
        }
    }
    meter_max(&o->peak[0], peak[0]);
    meter_max(&o->peak[1], peak[1]);
    meter_max(&o->peak_pre, peak_pre);
}

const FwModuleClass fw_output_class = {
    "OUTPUT", FW_OUT_NUM_IN, FW_OUT_NUM_OUT, FW_OUT_NUM_PARAMS, k_in, k_out, k_params, out_reset, out_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_output_init(FwOutput* o, const char* label, float sample_rate) {
    o->dc_r = expf(-FW_TWO_PI * DC_HZ / sample_rate);
    atomic_init(&o->peak[0], 0u);
    atomic_init(&o->peak[1], 0u);
    atomic_init(&o->peak_pre, 0u);
    fw_module_init(&o->m, &fw_output_class, label, sample_rate);
}

void fw_output_take_peaks(FwOutput* o, float* peak_l, float* peak_r, float* peak_pre) {
    if (peak_l) *peak_l = bitsf(atomic_exchange_explicit(&o->peak[0], 0u, memory_order_relaxed));
    if (peak_r) *peak_r = bitsf(atomic_exchange_explicit(&o->peak[1], 0u, memory_order_relaxed));
    if (peak_pre) *peak_pre = bitsf(atomic_exchange_explicit(&o->peak_pre, 0u, memory_order_relaxed));
}
