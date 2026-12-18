#include "dsp/saturator.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"

#define FADE_MS 10.0f

void fw_sat_init(FwSat* s) {
    s->fade = 0.0f;
    s->on = 0;
    s->force_1x = 0;
}

void fw_sat_block(FwSat* s, float* x, int n, float amount, float range_v, float sample_rate) {
    if (amount <= 0.0f && !s->on) return; // exact bypass
    const int factor = fw_quality_os_factor(fw_quality());
    if (!s->on) {
        fw_osn_init(&s->os, factor);
        s->fade = 0.0f;
        s->on = 1;
    }
    fw_osn_set_factor(&s->os, factor);
    const float step = 1.0f / (FADE_MS * 0.001f * sample_rate);
    const float inv_r = 1.0f / range_v;
    for (int i = 0; i < n; ++i) {
        float wet;
        if (s->force_1x) {
            const float v = x[i] * inv_r;
            wet = x[i] + amount * (range_v * v * fw_rsqrt1p(v * v) - x[i]);
        } else {
            float up[FW_OS_MAX_FACTOR];
            fw_osn_up(&s->os, x[i], up);
            for (int j = 0; j < factor; ++j) {
                const float v = up[j] * inv_r;
                up[j] += amount * (range_v * v * fw_rsqrt1p(v * v) - up[j]);
            }
            wet = fw_osn_down(&s->os, up);
        }
        s->fade = amount > 0.0f ? fw_minf(s->fade + step, 1.0f) : fw_maxf(s->fade - step, 0.0f);
        x[i] += s->fade * (wet - x[i]);
    }
    if (s->fade == 0.0f && amount <= 0.0f) s->on = 0;
}
