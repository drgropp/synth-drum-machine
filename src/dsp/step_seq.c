#include "dsp/step_seq.h"

#include <math.h>
#include <stddef.h>

#include "dsp/dsp_math.h"
#include "dsp/tuning_mod.h"

#define TRIG_MS 2.0f
#define RATCHET_GAP_MS 1.0f // the gate drops at least this long between ratchets

static const FwPortDesc k_in[FW_SSEQ_NUM_IN] = {
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
    {"tuning", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_SSEQ_NUM_OUT] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"gate", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 0.0f, 0},
    {"trig", FW_PORT_GATE, 0.0f, 0},
};
static const FwParamDesc k_params[FW_SSEQ_NUM_PARAMS] = {
    {"LENGTH", "steps", 1.0f, 16.0f, 16.0f, FW_CURVE_STEP, 0.0f},
    {"DIRECTION", "|forward|reverse|ping-pong|random", 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"GATE", "%", 0.05f, 1.0f, 0.5f, FW_CURVE_LINEAR, 0.0f},
    {"SLIDE", "s", 0.005f, 0.5f, 0.06f, FW_CURVE_EXP, 0.0f},
    {"PATTERN", "|A|B|C|D", 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

int fw_step_seq_current(const FwStepSeq* q, int* pattern) {
    if (pattern) *pattern = atomic_load_explicit(&((FwStepSeq*)q)->ui_pattern, memory_order_relaxed);
    return atomic_load_explicit(&((FwStepSeq*)q)->ui_step, memory_order_relaxed);
}

static void sseq_reset(FwModule* m) {
    FwStepSeq* q = (FwStepSeq*)m;
    fw_seq_transport_reset(&q->tr);
    fw_rng_seed(&q->rng, q->seed);
    q->pos = -1;
    q->pp_dir = 1;
    q->step_start = 0;
    q->step_len = 0;
    q->cur = 0;
    q->playing = 0;
    q->ratchets = q->ratchet_done = 0;
    q->gate_off = -1;
    q->gate = 0;
    q->trig_left = 0;
    q->accent_v = 0.0f;
    q->pitch_v = q->glide_from = q->glide_to = 0.0f;
    q->glide_start = q->glide_len = 0;
    q->prev_slide = 0;
    q->pending_at = -1;
    q->pending_restart = 0;
    q->early_at = -1;
    q->early_done = q->early_restart = q->early_pattern = 0;
    q->want = 0;
    atomic_store_explicit(&q->ui_step, -1, memory_order_relaxed);
    atomic_store_explicit(&q->ui_pattern, 0, memory_order_relaxed);
}

// The next step from pos (ping-pong direction pp, random generator rng).
static int next_pos_of(int pos, int* pp, FwRng* rng, int len, int dir) {
    if (pos < 0 || pos >= len) { // restart (or LENGTH shrank under it)
        *pp = 1;
        if (pos < 0) return dir == FW_DIR_REVERSE ? len - 1 : dir == FW_DIR_RANDOM ? (int)(fw_rng_next(rng) % (uint32_t)len) : 0;
        return 0;
    }
    switch (dir) {
    case FW_DIR_REVERSE: return pos == 0 ? len - 1 : pos - 1;
    case FW_DIR_PINGPONG:
        if (len == 1) return 0;
        if (pos + *pp < 0 || pos + *pp >= len) *pp = -*pp;
        return pos + *pp;
    case FW_DIR_RANDOM: return (int)(fw_rng_next(rng) % (uint32_t)len);
    default: return (pos + 1) % len;
    }
}
static int next_pos(FwStepSeq* q, int len, int dir) { return next_pos_of(q->pos, &q->pp_dir, &q->rng, len, dir); }

// The nudge of the step that would start next (restart: from the top), without moving anything.
static int peek_nudge(const FwStepSeq* q, int len, int dir, int pattern, int restart) {
    int pp = q->pp_dir;
    FwRng rng = q->rng;
    const int pos = next_pos_of(restart ? -1 : q->pos, &pp, &rng, len, dir);
    return fw_step_nudge(fw_data_get(&q->m, pattern * FW_SEQ_STEPS + pos));
}

// Whether the step due at the next clock edge starts early, and when (a steady clock only).
static void plan_early(FwStepSeq* q, int len, int dir) {
    const FwSeqTransport* t = &q->tr;
    q->early_at = -1;
    if (q->early_done || !(t->period > 0 && t->bar_step >= 0 && !t->armed && t->last_edge >= 0)) return;
    int np = t->pattern, restart = 0;
    if ((t->bar_step + 1) % FW_SEQ_BAR == 0) {
        const int w = q->want < 0 ? 0 : q->want >= FW_SEQ_PATTERNS ? FW_SEQ_PATTERNS - 1 : q->want;
        if (w != t->pattern) np = w, restart = 1;
    }
    const int u = peek_nudge(q, len, dir, np, restart);
    if (u >= 0) return;
    q->early_at = t->last_edge + t->period + fw_seq_nudge_samples(u, t->period);
    q->early_restart = restart;
    q->early_pattern = np;
}

static void start_note(FwStepSeq* q, int64_t at, float gate_frac) {
    const float sr = q->m.sample_rate;
    const int64_t sub = q->step_len / q->ratchets;
    const int64_t gap = (int64_t)(RATCHET_GAP_MS * 0.001f * sr);
    int64_t on = (int64_t)(gate_frac * (float)sub);
    if (q->ratchets > 1 && on > sub - gap) on = sub - gap;
    if (on < 1) on = 1;
    q->gate = 1;
    q->trig_left = (int)(TRIG_MS * 0.001f * sr);
    // The last note of a SLIDE step holds until the next step.
    q->gate_off = fw_step_slide(q->cur) && q->ratchet_done + 1 == q->ratchets ? -1 : at + on;
    ++q->ratchet_done;
}

static void begin_step(FwStepSeq* q, int64_t at, int len, int dir, int pattern, float slide_s, float gate_frac) {
    q->pos = next_pos(q, len, dir);
    q->cur = fw_data_get(&q->m, pattern * FW_SEQ_STEPS + q->pos);
    q->step_start = at;
    q->step_len = fw_seq_period(&q->tr, q->m.sample_rate);
    const int prob = fw_step_prob(q->cur);
    const int roll = (int)(fw_rng_next(&q->rng) % 100u); // always rolled: the sequence of rolls doesn't depend on edits
    q->playing = fw_step_gate(q->cur) && roll < prob;
    q->ratchets = fw_step_ratchet(q->cur);
    q->ratchet_done = 0;
    atomic_store_explicit(&q->ui_step, q->pos, memory_order_relaxed);
    atomic_store_explicit(&q->ui_pattern, pattern, memory_order_relaxed);
    if (!q->playing) {
        q->gate = 0; // also ends a slide held from the step before
        q->gate_off = -1;
        q->prev_slide = 0;
        q->accent_v = 0.0f;
        return;
    }
    // (12-TET at A = 440: volts[60 + p] is exactly p / 12, as before)
    const float target = q->tun->volts[60 + fw_step_pitch(q->cur)];
    q->accent_v = fw_step_accent(q->cur) ? FW_GATE_HIGH_V : 0.0f;
    if (q->prev_slide && q->gate) { // tied: glide, no new trigger for the first note
        q->glide_from = q->pitch_v;
        q->glide_to = target;
        q->glide_start = at;
        q->glide_len = (int64_t)(slide_s * q->m.sample_rate);
        if (q->glide_len < 1) q->glide_len = 1;
        q->ratchet_done = 1;
        q->gate_off = fw_step_slide(q->cur) && q->ratchets == 1
                          ? -1
                          : at + (int64_t)(gate_frac * (float)(q->step_len / q->ratchets));
    } else {
        q->pitch_v = q->glide_to = target;
        q->glide_len = 0;
        start_note(q, at, gate_frac);
    }
    q->prev_slide = fw_step_slide(q->cur);
}

static void sseq_process(FwModule* m, int n) {
    FwStepSeq* q = (FwStepSeq*)m;
    q->tun = fw_tuning_of(m, FW_SSEQ_IN_TUNING);
    const int len = (int)lroundf(fw_param_advance(&m->params[FW_SSEQ_P_LENGTH], n));
    const int dir = (int)lroundf(fw_param_advance(&m->params[FW_SSEQ_P_DIRECTION], n));
    const float gate_frac = fw_param_advance(&m->params[FW_SSEQ_P_GATE], n);
    const float slide_s = fw_param_advance(&m->params[FW_SSEQ_P_SLIDE], n);
    const int want = (int)lroundf(fw_param_advance(&m->params[FW_SSEQ_P_PATTERN], n));
    const float* clk = m->in[FW_SSEQ_IN_CLOCK];
    const float* rst = m->in[FW_SSEQ_IN_RESET];
    float* o_pitch = m->out[FW_SSEQ_OUT_PITCH];
    float* o_gate = m->out[FW_SSEQ_OUT_GATE];
    float* o_acc = m->out[FW_SSEQ_OUT_ACCENT];
    float* o_trig = m->out[FW_SSEQ_OUT_TRIG];
    const int ln = len < 1 ? 1 : len;
    q->want = want;
    plan_early(q, ln, dir); // (edits since the last block)
    for (int s = 0; s < n; ++s) {
        const int64_t at = q->tr.now + s;
        const FwSeqEvent ev = fw_seq_transport_sample(&q->tr, s, clk[s], rst[s], want);
        if (ev.step) {
            if (q->pending_at >= 0) { // a late step still waiting: it starts now, before this one
                if (q->pending_restart) q->pos = -1;
                q->pending_at = -1;
                begin_step(q, at, ln, dir, q->tr.pattern, slide_s, gate_frac);
            }
            const int early = q->early_done && q->early_restart == ev.restart;
            q->early_done = 0;
            if (!early) { // (an early start that guessed wrong, a reset it couldn't see: this edge starts its own)
                const int u = peek_nudge(q, ln, dir, q->tr.pattern, ev.restart);
                const int64_t off = u > 0 ? fw_seq_nudge_samples(u, fw_seq_period(&q->tr, m->sample_rate)) : 0;
                if (off > 0) {
                    q->pending_at = at + off;
                    q->pending_restart = ev.restart;
                } else {
                    if (ev.restart) q->pos = -1;
                    begin_step(q, at, ln, dir, q->tr.pattern, slide_s, gate_frac);
                }
            }
            plan_early(q, ln, dir);
        }
        if (q->pending_at >= 0 && at >= q->pending_at) {
            if (q->pending_restart) q->pos = -1;
            q->pending_at = -1;
            begin_step(q, at, ln, dir, q->tr.pattern, slide_s, gate_frac);
            plan_early(q, ln, dir);
        }
        if (q->early_at >= 0 && at >= q->early_at && at > q->tr.last_edge) {
            if (q->pending_at >= 0) { // this step's own late start first
                if (q->pending_restart) q->pos = -1;
                q->pending_at = -1;
                begin_step(q, at, ln, dir, q->tr.pattern, slide_s, gate_frac);
            }
            if (q->early_restart) q->pos = -1;
            begin_step(q, at, ln, dir, q->early_pattern, slide_s, gate_frac);
            q->early_at = -1;
            q->early_done = 1;
        }
        if (q->playing) {
            // Ratchets: note k starts k/r of the way through the step.
            if (q->ratchet_done < q->ratchets && at - q->step_start == q->step_len * q->ratchet_done / q->ratchets)
                start_note(q, at, gate_frac);
            if (q->gate_off >= 0 && at >= q->gate_off) {
                q->gate = 0;
                q->gate_off = -1;
            }
        }
        // A held (slide) gate ends if the clock stops.
        if (q->gate && q->gate_off < 0 && fw_seq_stopped(&q->tr, at, m->sample_rate)) q->gate = 0;
        if (q->glide_len > 0) {
            const int64_t k = at - q->glide_start;
            if (k >= q->glide_len) {
                q->pitch_v = q->glide_to;
                q->glide_len = 0;
            } else {
                q->pitch_v = q->glide_from + (q->glide_to - q->glide_from) * (float)k / (float)q->glide_len;
            }
        }
        o_pitch[s] = q->pitch_v;
        o_gate[s] = q->gate ? FW_GATE_HIGH_V : 0.0f;
        o_acc[s] = q->accent_v;
        o_trig[s] = q->trig_left > 0 ? FW_GATE_HIGH_V : 0.0f;
        if (q->trig_left > 0) --q->trig_left;
    }
    q->tr.now += n;
}

// Patch loaded while playing: keep the transport and position.
static void sseq_carry(FwModule* to, const FwModule* from) {
    FwStepSeq* d = (FwStepSeq*)to;
    const FwStepSeq* s = (const FwStepSeq*)from;
    d->tr = s->tr;
    d->pos = s->pos;
    d->pp_dir = s->pp_dir;
    d->pitch_v = d->glide_to = s->pitch_v;
}

const FwModuleClass fw_step_seq_class = {
    "STEP SEQ", FW_SSEQ_NUM_IN, FW_SSEQ_NUM_OUT, FW_SSEQ_NUM_PARAMS, k_in, k_out, k_params, sseq_reset, sseq_process,
    NULL, 0, sseq_carry, FW_SSEQ_WORDS, offsetof(FwStepSeq, data), NULL, 0, NULL, NULL, NULL,
};

void fw_step_seq_init(FwStepSeq* q, const char* label, float sample_rate, uint32_t seed) {
    for (int i = 0; i < FW_SSEQ_WORDS; ++i) atomic_init(&q->data[i], FW_STEP_DEFAULT);
    atomic_init(&q->ui_step, -1);
    atomic_init(&q->ui_pattern, 0);
    q->seed = fw_seed_mix(seed, 17);
    fw_module_init(&q->m, &fw_step_seq_class, label, sample_rate);
}
