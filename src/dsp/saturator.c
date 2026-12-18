#include "dsp/saturator.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"
#include "dsp/simd.h"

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

// Four voices, all on, oversampled, amount > 0: the loop above on lanes.
static void sat4(FwSat* const s[4], float* const x[4], int n, float amount, float range_v, float sample_rate) {
    const int factor = fw_quality_os_factor(fw_quality());
    for (int l = 0; l < 4; ++l) {
        if (!s[l]->on) {
            fw_osn_init(&s[l]->os, factor);
            s[l]->fade = 0.0f;
            s[l]->on = 1;
        }
        fw_osn_set_factor(&s[l]->os, factor);
    }
    FwOversampler4 os;
    FwOversampler* osv[4] = {&s[0]->os, &s[1]->os, &s[2]->os, &s[3]->os};
    fw_osn4_gather(&os, osv);
    const float step = 1.0f / (FADE_MS * 0.001f * sample_rate);
    const float inv_r = 1.0f / range_v;
    const FwV4 vinv = fw_v4_set1(inv_r), vamt = fw_v4_set1(amount), vr = fw_v4_set1(range_v);
    const FwV4 vstep = fw_v4_set1(step), one = fw_v4_set1(1.0f);
    float fl[4] = {s[0]->fade, s[1]->fade, s[2]->fade, s[3]->fade};
    FwV4 fade = fw_v4_load(fl);
    for (int i = 0; i < n; ++i) {
        float xi[4] = {x[0][i], x[1][i], x[2][i], x[3][i]};
        float up[FW_OS_MAX_FACTOR * 4];
        fw_osn4_up(&os, xi, up);
        for (int j = 0; j < factor; ++j) {
            const FwV4 u = fw_v4_load(up + 4 * j);
            const FwV4 v = fw_v4_mul(u, vinv);
            const FwV4 c = fw_v4_mul(fw_v4_mul(vr, v), fw_v4_rsqrt1p(fw_v4_mul(v, v)));
            fw_v4_store(up + 4 * j, fw_v4_add(u, fw_v4_mul(vamt, fw_v4_sub(c, u))));
        }
        float wet[4];
        fw_osn4_down(&os, up, wet);
        const FwV4 f1 = fw_v4_add(fade, vstep);
        fade = fw_v4_select(fw_v4_lt(f1, one), f1, one); // fw_minf(fade + step, 1)
        const FwV4 xv = fw_v4_load(xi);
        float r[4];
        fw_v4_store(r, fw_v4_add(xv, fw_v4_mul(fade, fw_v4_sub(fw_v4_load(wet), xv))));
        for (int l = 0; l < 4; ++l) x[l][i] = r[l];
    }
    fw_osn4_scatter(&os, osv);
    fw_v4_store(fl, fade);
    for (int l = 0; l < 4; ++l) s[l]->fade = fl[l];
}

static int all_zero(const float* x, int n) {
    for (int i = 0; i < n; ++i)
        if (x[i] != 0.0f) return 0;
    return 1;
}

int fw_sat_idle(const FwSat* s, float amount) {
    if (!s->on) return amount <= 0.0f;
    if (amount <= 0.0f || s->fade != 1.0f || s->force_1x) return 0;
    const FwOversampler* o = &s->os;
    if (o->factor != fw_quality_os_factor(fw_quality())) return 0;
    return all_zero(o->a_up.hist, FW_OSA_PHASE * 2) && all_zero(o->a_down_a.hist, FW_OSA_PHASE * 2) &&
           all_zero(o->a_down_b.hist, FW_OSA_PHASE * 2) && all_zero(o->b_up.hist, FW_OS2_PHASE * 2) &&
           all_zero(o->b_down_a.hist, FW_OS2_PHASE * 2) && all_zero(o->b_down_b.hist, FW_OS2_PHASE * 2);
}

void fw_sat_block_poly(FwSat* const* s, float* const* x, int count, int n, float amount, float range_v,
                       float sample_rate) {
    static _Thread_local FwSat scratch;
    static _Thread_local float scratch_x[FW_OS_MAX_FACTOR * 64];
    for (int c0 = 0; c0 < count; c0 += 4) {
        const int m = count - c0 < 4 ? count - c0 : 4;
        int simd = amount > 0.0f && m > 1 && n <= 64;
        for (int l = 0; l < m; ++l) simd &= !s[c0 + l]->force_1x;
        if (!simd) { // the plain path: fading out, bypassed, a test's 1x, or one voice
            for (int l = 0; l < m; ++l) fw_sat_block(s[c0 + l], x[c0 + l], n, amount, range_v, sample_rate);
            continue;
        }
        FwSat* ss[4];
        float* xx[4];
        for (int l = 0; l < 4; ++l) {
            if (l < m) ss[l] = s[c0 + l], xx[l] = x[c0 + l];
            else ss[l] = &scratch, xx[l] = scratch_x; // a spare lane: thrown away
        }
        scratch.force_1x = 0;
        sat4(ss, xx, n, amount, range_v, sample_rate);
    }
}
