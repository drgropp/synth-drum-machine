#include "dsp/free_time.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/rng.h"

static const FwPortDesc k_in[FW_FT_NUM_IN] = {
    {"in1", FW_PORT_GATE, 0.0f, 0},  {"in2", FW_PORT_GATE, 0.0f, 0},  {"in3", FW_PORT_GATE, 0.0f, 0},
    {"in4", FW_PORT_GATE, 0.0f, 0},  {"in5", FW_PORT_GATE, 0.0f, 0},  {"in6", FW_PORT_GATE, 0.0f, 0},
    {"in7", FW_PORT_GATE, 0.0f, 0},  {"in8", FW_PORT_GATE, 0.0f, 0},
    {"acc1", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0}, {"acc2", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0},
    {"acc3", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0}, {"acc4", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0},
    {"acc5", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0}, {"acc6", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0},
    {"acc7", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0}, {"acc8", FW_PORT_CV, FW_FT_ACC_NORMAL_V, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_FT_NUM_OUT] = {
    {"out1", FW_PORT_GATE, 0, 0}, {"out2", FW_PORT_GATE, 0, 0}, {"out3", FW_PORT_GATE, 0, 0},
    {"out4", FW_PORT_GATE, 0, 0}, {"out5", FW_PORT_GATE, 0, 0}, {"out6", FW_PORT_GATE, 0, 0},
    {"out7", FW_PORT_GATE, 0, 0}, {"out8", FW_PORT_GATE, 0, 0},
    {"vel1", FW_PORT_CV, 0, 0},   {"vel2", FW_PORT_CV, 0, 0},   {"vel3", FW_PORT_CV, 0, 0},
    {"vel4", FW_PORT_CV, 0, 0},   {"vel5", FW_PORT_CV, 0, 0},   {"vel6", FW_PORT_CV, 0, 0},
    {"vel7", FW_PORT_CV, 0, 0},   {"vel8", FW_PORT_CV, 0, 0},
    {"poly", FW_PORT_GATE, 0, 0}, {"poly vel", FW_PORT_CV, 0, 0},
};

#define LANE_PARAMS(name, unit, lo, hi)                                                                              \
    {name " 1", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, {name " 2", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, \
        {name " 3", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, {name " 4", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, \
        {name " 5", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, {name " 6", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, \
        {name " 7", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}, {name " 8", unit, lo, hi, 0.0f, FW_CURVE_LINEAR, 0.0f}

static const FwParamDesc k_params[FW_FT_NUM_PARAMS] = {
    LANE_PARAMS("NUDGE", "ms", -50.0f, 50.0f),
    LANE_PARAMS("DRIFT", "ms", 0.0f, 40.0f),
    LANE_PARAMS("JITTER", "ms", 0.0f, 20.0f),
    {"FEEL", "ms", -30.0f, 30.0f, 0.0f, FW_CURVE_LINEAR, 0.0f},
    {"VELOCITY", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 0.0f},
    {"GHOST", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 0.0f},
    {"GHOST LVL", "%", 0.0f, 1.0f, 0.35f, FW_CURVE_LINEAR, 0.0f},
    {"GHOST AT", "ms", 10.0f, 250.0f, 60.0f, FW_CURVE_LINEAR, 0.0f},
    {"GHOST SIDE", "|before|after|both", 0.0f, 2.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"LOOKAHEAD", "ms", 0.0f, 100.0f, 0.0f, FW_CURVE_LINEAR, 0.0f}, // 0: no added latency
};

static uint32_t f_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static float bits_f(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static float unit_of(uint32_t h) { return (float)(h >> 8) * (2.0f / 16777216.0f) - 1.0f; }

float fw_free_time_rand(uint32_t seed, int lane, uint32_t hit, int which) {
    return unit_of(fw_seed_mix(fw_seed_mix(seed, (uint32_t)lane), hit * 8u + (uint32_t)which));
}

float fw_free_time_drift(uint32_t seed, int lane, int64_t t, float sample_rate) {
    const double x = (double)(t < 0 ? 0 : t) / (FW_FT_DRIFT_PERIOD_S * (double)sample_rate);
    const int64_t i = (int64_t)floor(x);
    const float f = (float)(x - (double)i);
    const uint32_t ls = fw_seed_mix(seed, 1000u + (uint32_t)lane);
    const float a = unit_of(fw_seed_mix(ls, (uint32_t)i)), b = unit_of(fw_seed_mix(ls, (uint32_t)(i + 1)));
    const float s = f * f * (3.0f - 2.0f * f);
    return a + (b - a) * s;
}

uint32_t fw_free_time_seed(const FwFreeTime* f) {
    return fw_seed_mix(f->seed, fw_data_get(&f->m, 0));
}

float fw_free_time_latency_ms(const FwFreeTime* f) {
    return bits_f(atomic_load_explicit(&((FwFreeTime*)f)->ui_latency, memory_order_relaxed));
}
unsigned fw_free_time_hits(const FwFreeTime* f) {
    return atomic_load_explicit(&((FwFreeTime*)f)->ui_hits, memory_order_relaxed);
}
int fw_free_time_early_clipped(const FwFreeTime* f) {
    return atomic_load_explicit(&((FwFreeTime*)f)->ui_clip_lit, memory_order_relaxed);
}
unsigned fw_free_time_clipped_hits(const FwFreeTime* f) {
    return atomic_load_explicit(&((FwFreeTime*)f)->ui_clipped, memory_order_relaxed);
}

static void ft_reset(FwModule* m) {
    FwFreeTime* f = (FwFreeTime*)m;
    f->now = 0;
    f->since = 0;
    f->reset_high = 0;
    memset(f->lane, 0, sizeof f->lane);
    f->last_clip = INT64_MIN / 2;
    atomic_store_explicit(&f->ui_latency, f_bits(0.0f), memory_order_relaxed);
    atomic_store_explicit(&f->ui_clip_lit, 0, memory_order_relaxed);
}

// Insert keeping time order; equal times: falls first (a rise right after a fall still makes an edge).
static int push(FwFtLane* l, int64_t t, int rise, float level) {
    if (l->n >= FW_FT_QUEUE) return 0;
    int i = l->n;
    while (i > 0 && (l->ev[i - 1].t > t || (l->ev[i - 1].t == t && l->ev[i - 1].rise && !rise))) {
        l->ev[i] = l->ev[i - 1];
        --i;
    }
    l->ev[i] = (FwFtEvent){t, level, (int8_t)rise};
    ++l->n;
    return 1;
}

static void ft_process(FwModule* m, int n) {
    FwFreeTime* f = (FwFreeTime*)m;
    const float sr = m->sample_rate, ms = sr * 0.001f;
    float nudge[FW_FT_LANES], drift[FW_FT_LANES], jitter[FW_FT_LANES];
    for (int k = 0; k < FW_FT_LANES; ++k) {
        nudge[k] = fw_param_advance(&m->params[FW_FT_P_NUDGE(k)], n);
        drift[k] = fw_param_advance(&m->params[FW_FT_P_DRIFT(k)], n);
        jitter[k] = fw_param_advance(&m->params[FW_FT_P_JITTER(k)], n);
    }
    const float feel = fw_param_advance(&m->params[FW_FT_P_FEEL], n);
    const float vel_var = fw_param_advance(&m->params[FW_FT_P_VELOCITY], n);
    const float ghost = fw_param_advance(&m->params[FW_FT_P_GHOST], n);
    const float ghost_lvl = fw_param_advance(&m->params[FW_FT_P_GHOST_LVL], n);
    const float ghost_at = fw_param_advance(&m->params[FW_FT_P_GHOST_AT], n);
    const int side = (int)lroundf(fw_param_advance(&m->params[FW_FT_P_GHOST_SIDE], n));
    const float look_ms = fw_param_advance(&m->params[FW_FT_P_LOOKAHEAD], n);
    const int64_t look = (int64_t)lroundf(look_ms * ms);
    const int64_t max_late = (int64_t)lroundf(FW_FT_MAX_LATE_MS * ms);
    const int64_t ghost_len = (int64_t)lroundf(FW_FT_GHOST_TRIG_MS * ms), ghost_gap = (int64_t)lroundf(ghost_at * ms);
    const uint32_t seed = fw_free_time_seed(f);
    atomic_store_explicit(&f->ui_latency, f_bits((float)look / ms), memory_order_relaxed);

    // Where each lane reads: its own jack, or a channel of a poly cable in in1 / acc1.
    const float* in[FW_FT_LANES];
    const float* acc[FW_FT_LANES];
    for (int k = 0; k < FW_FT_LANES; ++k) {
        in[k] = m->in[FW_FT_IN(k)];
        if (k > 0 && !(m->patched >> FW_FT_IN(k) & 1u) && m->in_ch[FW_FT_IN(0)] > k) in[k] = fw_in_c(m, FW_FT_IN(0), k);
        acc[k] = m->in[FW_FT_IN_ACC(k)];
        if (k > 0 && !(m->patched >> FW_FT_IN_ACC(k) & 1u) && m->in_ch[FW_FT_IN_ACC(0)] > k)
            acc[k] = fw_in_c(m, FW_FT_IN_ACC(0), k);
    }
    const float* rst = m->in[FW_FT_IN_RESET];
    unsigned out_hits = 0, clipped = 0;
    for (int s = 0; s < n; ++s) {
        const int64_t at = f->now + s;
        const int r = fw_gate_read(f->reset_high, rst[s]);
        if (r && !f->reset_high) {
            f->since = at;
            for (int k = 0; k < FW_FT_LANES; ++k) f->lane[k].hits = 0;
        }
        f->reset_high = r;
        for (int k = 0; k < FW_FT_LANES; ++k) {
            FwFtLane* l = &f->lane[k];
            const int hi = fw_gate_read(l->in_high, in[k][s]);
            if (hi && !l->in_high) { // a hit: where it goes
                const uint32_t h = l->hits++;
                const float off_ms = nudge[k] + feel + drift[k] * fw_free_time_drift(seed, k, at - f->since, sr) +
                                     jitter[k] * fw_free_time_rand(seed, k, h, 0);
                int64_t o = (int64_t)llround((double)off_ms * (double)ms);
                if (o < -look) { // earlier than the lookahead can cover: as early as it can be
                    o = -look;
                    ++clipped;
                    f->last_clip = at;
                }
                o = o > max_late ? max_late : o;
                const int64_t t = at + look + o;
                float level = acc[k][s] * (1.0f + 0.5f * vel_var * fw_free_time_rand(seed, k, h, 1));
                level = level < 0.0f ? 0.0f : level > FW_GATE_HIGH_V ? FW_GATE_HIGH_V : level;
                l->in_shift = -1; // (dropped if the queue is full)
                if (l->n <= FW_FT_QUEUE - 4 && push(l, t, 1, level)) {
                    l->in_shift = look + o;
                    if (ghost > 0.0f && 0.5f * (fw_free_time_rand(seed, k, h, 2) + 1.0f) < ghost) {
                        const int before =
                            side == FW_FT_SIDE_BEFORE || (side == FW_FT_SIDE_BOTH && fw_free_time_rand(seed, k, h, 3) < 0.0f);
                        int64_t tg = before ? t - ghost_gap : t + ghost_gap;
                        if (tg < at) tg = at; // never before the hit came in
                        if (!before || tg + ghost_len < t) {
                            push(l, tg, 1, level * ghost_lvl);
                            push(l, tg + ghost_len, 0, 0.0f);
                        }
                    }
                }
            } else if (!hi && l->in_high && l->in_shift >= 0) {
                push(l, at + l->in_shift, 0, 0.0f);
            }
            l->in_high = hi;
            // Events due now.
            const int was = l->holds > 0;
            int gap = 0;
            while (l->n > 0 && l->ev[0].t <= at) {
                const FwFtEvent e = l->ev[0];
                memmove(&l->ev[0], &l->ev[1], sizeof l->ev[0] * (size_t)(l->n - 1));
                --l->n;
                if (e.rise) {
                    if (was || l->holds > 0) gap = 1; // already high: drop for a sample so it's a new edge
                    ++l->holds;
                    l->vel = e.level;
                    ++out_hits;
                } else if (l->holds > 0) {
                    --l->holds;
                }
            }
            const float g = l->holds > 0 && !gap ? FW_GATE_HIGH_V : 0.0f;
            m->out[FW_FT_OUT(k)][s] = g;
            m->out[FW_FT_OUT_VEL(k)][s] = l->vel;
            fw_out_c(m, FW_FT_OUT_POLY, k)[s] = g;
            fw_out_c(m, FW_FT_OUT_POLY_VEL, k)[s] = l->vel;
        }
    }
    f->now += n;
    fw_set_out_channels(m, FW_FT_OUT_POLY, FW_FT_LANES);
    fw_set_out_channels(m, FW_FT_OUT_POLY_VEL, FW_FT_LANES);
    if (out_hits) atomic_fetch_add_explicit(&f->ui_hits, out_hits, memory_order_relaxed);
    if (clipped) atomic_fetch_add_explicit(&f->ui_clipped, clipped, memory_order_relaxed);
    atomic_store_explicit(&f->ui_clip_lit, f->now - f->last_clip < (int64_t)(FW_FT_CLIP_HOLD_S * sr), memory_order_relaxed);
}

// Patch loaded while playing: the queued hits and the groove's place carry over.
static void ft_carry(FwModule* to, const FwModule* from) {
    FwFreeTime* d = (FwFreeTime*)to;
    const FwFreeTime* s = (const FwFreeTime*)from;
    d->now = s->now;
    d->since = s->since;
    d->reset_high = s->reset_high;
    d->last_clip = s->last_clip;
    memcpy(d->lane, s->lane, sizeof d->lane);
}

const FwModuleClass fw_free_time_class = {
    "FREE TIME", FW_FT_NUM_IN, FW_FT_NUM_OUT, FW_FT_NUM_PARAMS, k_in, k_out, k_params, ft_reset, ft_process, NULL,
    FW_MODF_POLY, ft_carry, FW_FT_WORDS, offsetof(FwFreeTime, data), NULL, 0, NULL, NULL, NULL,
};

void fw_free_time_init(FwFreeTime* f, const char* label, float sample_rate, uint32_t seed) {
    atomic_init(&f->data[0], 0u);
    atomic_init(&f->ui_latency, f_bits(0.0f));
    atomic_init(&f->ui_hits, 0u);
    atomic_init(&f->ui_clipped, 0u);
    atomic_init(&f->ui_clip_lit, 0);
    f->last_clip = INT64_MIN / 2;
    f->seed = fw_seed_mix(seed, 23);
    fw_module_init(&f->m, &fw_free_time_class, label, sample_rate);
    fw_module_poly_out(&f->m, FW_FT_OUT_POLY, f->poly[0]);
    fw_module_poly_out(&f->m, FW_FT_OUT_POLY_VEL, f->poly[1]);
}
