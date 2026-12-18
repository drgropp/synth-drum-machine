#include "dsp/drum_seq.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "dsp/dsp_math.h"

#define TRIG_MS 2.0f

static const FwPortDesc k_in[FW_DSEQ_NUM_IN] = {
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_DSEQ_NUM_OUT] = {
    {"trig1", FW_PORT_GATE, 0, 0}, {"acc1", FW_PORT_CV, 0, 0}, {"trig2", FW_PORT_GATE, 0, 0},
    {"acc2", FW_PORT_CV, 0, 0},    {"trig3", FW_PORT_GATE, 0, 0}, {"acc3", FW_PORT_CV, 0, 0},
    {"trig4", FW_PORT_GATE, 0, 0}, {"acc4", FW_PORT_CV, 0, 0},    {"trig5", FW_PORT_GATE, 0, 0},
    {"acc5", FW_PORT_CV, 0, 0},    {"trig6", FW_PORT_GATE, 0, 0}, {"acc6", FW_PORT_CV, 0, 0},
};
static const FwParamDesc k_params[FW_DSEQ_NUM_PARAMS] = {
    {"SWING", "%", 0.5f, 0.75f, 0.5f, FW_CURVE_LINEAR, 0.0f},
    {"PATTERN", "|A|B|C|D", 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

int fw_drum_seq_pos(const FwDrumSeq* d, int track) {
    return atomic_load_explicit(&((FwDrumSeq*)d)->ui_pos[track], memory_order_relaxed);
}
int fw_drum_seq_pattern(const FwDrumSeq* d) { return atomic_load_explicit(&((FwDrumSeq*)d)->ui_pattern, memory_order_relaxed); }
unsigned fw_drum_seq_hits(const FwDrumSeq* d, int track) {
    return atomic_load_explicit(&((FwDrumSeq*)d)->ui_hits[track], memory_order_relaxed);
}

static uint32_t fw_float_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static float fw_bits_float(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

int fw_drum_seq_position(const FwDrumSeq* d, int64_t* steps, int64_t* bar_step, int64_t* fired) {
    FwDrumSeq* x = (FwDrumSeq*)d;
    const int64_t st = atomic_load_explicit(&x->ui_steps, memory_order_acquire);
    if (st < 0) return 0;
    if (steps) *steps = st;
    if (bar_step) *bar_step = atomic_load_explicit(&x->ui_bar_step, memory_order_acquire);
    if (fired) *fired = atomic_load_explicit(&x->ui_fired, memory_order_acquire);
    return 1;
}

int fw_drum_seq_live(const FwDrumSeq* d, int64_t* bar_step, float* frac) {
    FwDrumSeq* x = (FwDrumSeq*)d;
    const float f = fw_bits_float(atomic_load_explicit(&x->ui_live_frac, memory_order_acquire));
    const int64_t b = atomic_load_explicit(&x->ui_live_bar, memory_order_relaxed);
    if (f < 0.0f || b < 0) return 0;
    *bar_step = b;
    *frac = f;
    return 1;
}

void fw_drum_seq_skip_once(FwDrumSeq* d, int track, int64_t steps) {
    if (track >= 0 && track < FW_DSEQ_TRACKS) atomic_store_explicit(&d->skip_at[track], steps, memory_order_release);
}

static void dseq_reset(FwModule* m) {
    FwDrumSeq* d = (FwDrumSeq*)m;
    fw_seq_transport_reset(&d->tr);
    fw_rng_seed(&d->rng, d->seed);
    d->steps = -1;
    d->due = -1;
    d->fire_steps = -1;
    d->pending_pattern = 0;
    for (int k = 0; k < FW_DSEQ_TRACKS; ++k) {
        d->pending_pos[k] = 0;
        d->trig_left[k] = 0;
        d->acc_v[k] = 0.0f;
        atomic_store_explicit(&d->ui_pos[k], -1, memory_order_relaxed);
        atomic_store_explicit(&d->skip_at[k], -1, memory_order_relaxed);
    }
    atomic_store_explicit(&d->ui_pattern, 0, memory_order_relaxed);
    atomic_store_explicit(&d->ui_steps, -1, memory_order_relaxed);
    atomic_store_explicit(&d->ui_live_bar, -1, memory_order_relaxed);
    atomic_store_explicit(&d->ui_live_frac, fw_float_bits(-1.0f), memory_order_relaxed);
    atomic_store_explicit(&d->ui_bar_step, -1, memory_order_relaxed);
    atomic_store_explicit(&d->ui_fired, -1, memory_order_relaxed);
}

static void fire(FwDrumSeq* d) {
    const int trig = (int)(TRIG_MS * 0.001f * d->m.sample_rate);
    for (int k = 0; k < FW_DSEQ_TRACKS; ++k) {
        const uint32_t set = fw_data_get(&d->m, FW_DSEQ_SETTINGS + k);
        const uint32_t w = fw_data_get(&d->m, d->pending_pattern * FW_DSEQ_TRACKS + k);
        const int i = d->pending_pos[k];
        atomic_store_explicit(&d->ui_pos[k], i, memory_order_relaxed);
        const int roll = (int)(fw_rng_next(&d->rng) % 100u); // rolled every step: edits don't shift other tracks' rolls
        const int64_t skip = atomic_load_explicit(&d->skip_at[k], memory_order_acquire);
        if (skip >= 0 && skip <= d->fire_steps) { // reached (or passed): use it up
            long long expected = skip;
            atomic_compare_exchange_strong(&d->skip_at[k], &expected, -1LL);
            if (skip == d->fire_steps) continue; // recorded just now and already heard live
        }
        if (!((w >> i) & 1u) || fw_dseq_muted(set) || roll >= fw_dseq_prob(set)) continue;
        d->trig_left[k] = trig;
        d->acc_v[k] = (w >> (16 + i)) & 1u ? FW_GATE_HIGH_V : FW_DSEQ_ACC_NORMAL_V;
        atomic_fetch_add_explicit(&d->ui_hits[k], 1u, memory_order_relaxed);
    }
    atomic_store_explicit(&d->ui_pattern, d->pending_pattern, memory_order_relaxed);
    atomic_store_explicit(&d->ui_fired, d->fire_steps, memory_order_release);
    d->due = -1;
}

static void dseq_process(FwModule* m, int n) {
    FwDrumSeq* d = (FwDrumSeq*)m;
    const float swing = fw_param_advance(&m->params[FW_DSEQ_P_SWING], n);
    const int want = (int)lroundf(fw_param_advance(&m->params[FW_DSEQ_P_PATTERN], n));
    const float* clk = m->in[FW_DSEQ_IN_CLOCK];
    const float* rst = m->in[FW_DSEQ_IN_RESET];
    for (int s = 0; s < n; ++s) {
        const int64_t at = d->tr.now + s;
        const FwSeqEvent ev = fw_seq_transport_sample(&d->tr, s, clk[s], rst[s], want);
        if (ev.step) {
            if (d->due >= 0) fire(d); // a swung step still waiting: play it now, before the next
            d->steps = ev.restart ? 0 : d->steps + 1;
            if (ev.restart)
                for (int k = 0; k < FW_DSEQ_TRACKS; ++k) atomic_store_explicit(&d->skip_at[k], -1, memory_order_relaxed);
            d->fire_steps = d->steps;
            atomic_store_explicit(&d->ui_bar_step, d->tr.bar_step, memory_order_relaxed);
            atomic_store_explicit(&d->ui_steps, d->steps, memory_order_release);
            for (int k = 0; k < FW_DSEQ_TRACKS; ++k)
                d->pending_pos[k] = (int)(d->steps % fw_dseq_len(fw_data_get(m, FW_DSEQ_SETTINGS + k)));
            d->pending_pattern = d->tr.pattern;
            // Swing: every second step of the bar comes late.
            const int64_t delay = d->tr.bar_step % 2 == 1
                                      ? (int64_t)lround((swing - 0.5) * 2.0 * (double)fw_seq_period(&d->tr, m->sample_rate))
                                      : 0;
            d->due = at + delay;
        }
        if (d->due >= 0 && at >= d->due) fire(d);
        for (int k = 0; k < FW_DSEQ_TRACKS; ++k) {
            m->out[FW_DSEQ_OUT_TRIG(k)][s] = d->trig_left[k] > 0 ? FW_GATE_HIGH_V : 0.0f;
            if (d->trig_left[k] > 0) --d->trig_left[k];
            m->out[FW_DSEQ_OUT_ACC(k)][s] = d->acc_v[k];
        }
    }
    d->tr.now += n;
    // Where the sequence is right now, for live record without a PADS clock.
    float frac = -1.0f;
    if (d->tr.bar_step >= 0 && d->tr.last_edge >= 0 && !fw_seq_stopped(&d->tr, d->tr.now, m->sample_rate)) {
        frac = (float)((double)(d->tr.now - d->tr.last_edge) / (double)fw_seq_period(&d->tr, m->sample_rate));
        frac = frac < 0.0f ? 0.0f : frac > 0.999f ? 0.999f : frac;
    }
    atomic_store_explicit(&d->ui_live_bar, frac >= 0.0f ? d->tr.bar_step : -1, memory_order_relaxed);
    atomic_store_explicit(&d->ui_live_frac, fw_float_bits(frac), memory_order_release);
}

static void dseq_carry(FwModule* to, const FwModule* from) {
    FwDrumSeq* d = (FwDrumSeq*)to;
    const FwDrumSeq* s = (const FwDrumSeq*)from;
    d->tr = s->tr;
    d->steps = s->steps;
}

const FwModuleClass fw_drum_seq_class = {
    "DRUM SEQ", FW_DSEQ_NUM_IN, FW_DSEQ_NUM_OUT, FW_DSEQ_NUM_PARAMS, k_in, k_out, k_params, dseq_reset, dseq_process,
    NULL, 0, dseq_carry, FW_DSEQ_WORDS, offsetof(FwDrumSeq, data), NULL, 0, NULL, NULL, NULL,
};

void fw_drum_seq_init(FwDrumSeq* d, const char* label, float sample_rate, uint32_t seed) {
    for (int i = 0; i < FW_DSEQ_WORDS; ++i) atomic_init(&d->data[i], 0u);
    for (int k = 0; k < FW_DSEQ_TRACKS; ++k) {
        atomic_init(&d->data[FW_DSEQ_SETTINGS + k], fw_dseq_settings(16, 0, 100));
        atomic_init(&d->ui_pos[k], -1);
        atomic_init(&d->ui_hits[k], 0u);
        atomic_init(&d->skip_at[k], -1);
    }
    atomic_init(&d->ui_steps, -1);
    atomic_init(&d->ui_live_bar, -1);
    atomic_init(&d->ui_live_frac, fw_float_bits(-1.0f));
    atomic_init(&d->ui_bar_step, -1);
    atomic_init(&d->ui_fired, -1);
    atomic_init(&d->ui_pattern, 0);
    d->seed = fw_seed_mix(seed, 19);
    fw_module_init(&d->m, &fw_drum_seq_class, label, sample_rate);
}
