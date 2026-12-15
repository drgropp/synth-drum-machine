#include "dsp/quantizer.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "dsp/dsp_math.h"

#define TRIG_MS 2.0f

static const FwPortDesc k_in[FW_QUANT_NUM_IN] = {
    {"in", FW_PORT_PITCH, 0.0f, 0},
    {"trig", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_QUANT_NUM_OUT] = {
    {"out", FW_PORT_PITCH, 0.0f, 0},
    {"changed", FW_PORT_GATE, 0.0f, 0},
};
static const FwParamDesc k_params[FW_QUANT_NUM_PARAMS] = {
    {"ROOT", "|C|C#|D|D#|E|F|F#|G|G#|A|A#|B", 0.0f, 11.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"TRANSPOSE", "steps", -12.0f, 12.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

static void take_scale(FwQuantizer* q) {
    const unsigned seq = atomic_load_explicit(&q->m.data_seq, memory_order_acquire);
    if (seq == q->seen_seq) return;
    uint32_t w[FW_SCALE_WORDS];
    FwScale s;
    if (fw_data_read(&q->m, 0, w, FW_SCALE_WORDS) && fw_scale_from_words(w, &s) == 0) {
        q->scale = s;
        q->have_note = 0; // re-pick the note in the new scale
    }
    if (!(seq & 1u)) q->seen_seq = seq; // a write under way: look again next block
}

static void quant_reset(FwModule* m) {
    FwQuantizer* q = (FwQuantizer*)m;
    q->have_note = 0;
    q->note = 0;
    q->note_cents = 0.0f;
    q->out_v = 0.0f;
    q->trig_high = 0;
    q->changed_left = 0;
    q->seen_seq = ~0u;
}

static void quant_process(FwModule* m, int n) {
    FwQuantizer* q = (FwQuantizer*)m;
    take_scale(q);
    const float root = 100.0f * fw_param_advance(&m->params[FW_QUANT_P_ROOT], n);
    const int transpose = (int)lroundf(fw_param_advance(&m->params[FW_QUANT_P_TRANSPOSE], n));
    const int gated = fw_input_connected(m, FW_QUANT_IN_TRIG);
    const float* in = m->in[FW_QUANT_IN];
    const float* trig = m->in[FW_QUANT_IN_TRIG];
    float* out = m->out[FW_QUANT_OUT];
    float* changed = m->out[FW_QUANT_OUT_CHANGED];
    const int trig_len = (int)(TRIG_MS * 0.001f * m->sample_rate);
    for (int s = 0; s < n; ++s) {
        int sample = 1;
        if (gated) {
            const int t = fw_gate_read(q->trig_high, trig[s]);
            sample = t && !q->trig_high;
            q->trig_high = t;
        }
        if (sample) {
            const float cents = fw_clampf(in[s], -10.0f, 10.0f) * 1200.0f;
            int64_t idx;
            const float cand = fw_scale_quantize(&q->scale, root, cents, &idx);
            const int keep = q->have_note && idx != q->note &&
                             fabsf(cents - q->note_cents) <= fabsf(cents - cand) + FW_QUANT_HYST_CENTS;
            if (!keep && (!q->have_note || idx != q->note)) {
                q->note = idx;
                q->note_cents = cand;
                q->have_note = 1;
                q->changed_left = trig_len;
            }
            q->out_v = fw_scale_pitch(&q->scale, root, q->note + transpose) / 1200.0f;
        }
        out[s] = q->out_v;
        changed[s] = q->changed_left > 0 ? FW_GATE_HIGH_V : 0.0f;
        if (q->changed_left > 0) --q->changed_left;
    }
}

const FwModuleClass fw_quantizer_class = {
    "QUANTIZER", FW_QUANT_NUM_IN, FW_QUANT_NUM_OUT, FW_QUANT_NUM_PARAMS, k_in, k_out, k_params, quant_reset,
    quant_process, NULL, 0, NULL, FW_SCALE_WORDS, offsetof(FwQuantizer, data), NULL, 0, NULL,
};

void fw_quantizer_set_scale(FwQuantizer* q, const FwScale* s) {
    uint32_t w[FW_SCALE_WORDS];
    fw_scale_to_words(s, w);
    fw_data_write(&q->m, 0, w, FW_SCALE_WORDS);
}

int fw_quantizer_get_scale(const FwQuantizer* q, FwScale* s) {
    uint32_t w[FW_SCALE_WORDS];
    for (int i = 0; i < FW_SCALE_WORDS; ++i) w[i] = fw_data_get(&q->m, i);
    return fw_scale_from_words(w, s);
}

void fw_quantizer_init(FwQuantizer* q, const char* label, float sample_rate) {
    for (int i = 0; i < FW_SCALE_WORDS; ++i) atomic_init(&q->data[i], 0u);
    q->scale = *fw_scale_builtin(1); // major
    fw_module_init(&q->m, &fw_quantizer_class, label, sample_rate);
    fw_quantizer_set_scale(q, fw_scale_builtin(1));
}
