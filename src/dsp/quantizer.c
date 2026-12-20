#include "dsp/quantizer.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/tuning_mod.h"

#define TRIG_MS 2.0f

static const FwPortDesc k_in[FW_QUANT_NUM_IN] = {
    {"in", FW_PORT_PITCH, 0.0f, 0},
    {"trig", FW_PORT_GATE, 0.0f, 0},
    {"tuning", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_QUANT_NUM_OUT] = {
    {"out", FW_PORT_PITCH, 0.0f, 0},
    {"changed", FW_PORT_GATE, 0.0f, 0},
};
static const FwParamDesc k_params[FW_QUANT_NUM_PARAMS] = {
    {"ROOT", "|C|C#|D|D#|E|F|F#|G|G#|A|A#|B", 0.0f, 11.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"TRANSPOSE", "steps", -12.0f, 12.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"NOTES", "|SCALE|TUNING", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

static void take_scale(FwQuantizer* q) {
    const unsigned seq = atomic_load_explicit(&q->m.data_seq, memory_order_acquire);
    if (seq == q->seen_seq) return;
    uint32_t w[FW_SCALE_WORDS];
    FwScale s;
    if (fw_data_read(&q->m, 0, w, FW_SCALE_WORDS) && fw_scale_from_words(w, &s) == 0) {
        q->scale = s;
        for (int c = 0; c < FW_MAX_CHANNELS; ++c) q->v[c].have_note = 0; // re-pick the notes in the new scale
    }
    if (!(seq & 1u)) q->seen_seq = seq; // a write under way: look again next block
}

// A key's place among the tuning's notes by pitch.
static int64_t sorted_index(const FwTuning* t, int key) {
    for (int i = 0; i < t->n_sorted; ++i)
        if (t->sorted_key[i] == key) return i;
    return 0;
}

static void voice_reset(struct FwQuantVoice* q) {
    q->have_note = 0;
    q->note = 0;
    q->note_cents = 0.0f;
    q->out_v = 0.0f;
    q->trig_high = 0;
    q->changed_left = 0;
}

static void quant_reset(FwModule* m) {
    FwQuantizer* q = (FwQuantizer*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&q->v[c]);
    q->n_ch = 1;
    q->seen_seq = ~0u;
    q->by_tuning = 0;
    q->tuning_version = 0u;
}

static void quant_process(FwModule* m, int n) {
    FwQuantizer* qz = (FwQuantizer*)m;
    take_scale(qz);
    const FwTuning* tun = fw_tuning_of(m, FW_QUANT_IN_TUNING);
    float root = 100.0f * fw_param_advance(&m->params[FW_QUANT_P_ROOT], n);
    if (!tun->standard) root += 1200.0f * log2f(tun->a_hz / 440.0f); // ROOT at the tuning's concert A
    const int transpose = (int)lroundf(fw_param_advance(&m->params[FW_QUANT_P_TRANSPOSE], n));
    const int by_tuning = fw_param_advance(&m->params[FW_QUANT_P_NOTES], n) > 0.5f && tun->n_sorted > 0;
    if (by_tuning != qz->by_tuning || (by_tuning && tun->version != qz->tuning_version)) {
        for (int c = 0; c < FW_MAX_CHANNELS; ++c) qz->v[c].have_note = 0; // re-pick the notes
        qz->by_tuning = by_tuning;
        qz->tuning_version = tun->version;
    }
    const int gated = fw_input_connected(m, FW_QUANT_IN_TRIG);
    const int trig_len = (int)(TRIG_MS * 0.001f * m->sample_rate);
    const int nch = fw_poly_channels(m);
    for (int c = qz->n_ch; c < nch; ++c) voice_reset(&qz->v[c]);
    qz->n_ch = nch;
    for (int c = 0; c < nch; ++c) {
        struct FwQuantVoice* q = &qz->v[c];
        const float* in = fw_in_c(m, FW_QUANT_IN, c);
        const float* trig = fw_in_c(m, FW_QUANT_IN_TRIG, c);
        float* out = fw_out_c(m, FW_QUANT_OUT, c);
        float* changed = fw_out_c(m, FW_QUANT_OUT_CHANGED, c);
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
                float cand;
                if (by_tuning) {
                    int key;
                    cand = fw_tuning_nearest(tun, cents * (1.0f / 1200.0f), &key) * 1200.0f;
                    idx = sorted_index(tun, key);
                } else {
                    cand = fw_scale_quantize(&qz->scale, root, cents, &idx);
                }
                const int keep = q->have_note && idx != q->note &&
                                 fabsf(cents - q->note_cents) <= fabsf(cents - cand) + FW_QUANT_HYST_CENTS;
                if (!keep && (!q->have_note || idx != q->note)) {
                    q->note = idx;
                    q->note_cents = cand;
                    q->have_note = 1;
                    q->changed_left = trig_len;
                }
                if (by_tuning) {
                    int64_t j = q->note + transpose;
                    j = j < 0 ? 0 : j >= tun->n_sorted ? tun->n_sorted - 1 : j;
                    q->out_v = tun->sorted_v[j];
                } else {
                    q->out_v = fw_scale_pitch(&qz->scale, root, q->note + transpose) / 1200.0f;
                }
            }
            out[s] = q->out_v;
            changed[s] = q->changed_left > 0 ? FW_GATE_HIGH_V : 0.0f;
            if (q->changed_left > 0) --q->changed_left;
        }
    }
    fw_set_out_channels(m, FW_QUANT_OUT, nch);
    fw_set_out_channels(m, FW_QUANT_OUT_CHANGED, nch);
}

const FwModuleClass fw_quantizer_class = {
    "QUANTIZER", FW_QUANT_NUM_IN, FW_QUANT_NUM_OUT, FW_QUANT_NUM_PARAMS, k_in, k_out, k_params, quant_reset,
    quant_process, NULL, FW_MODF_POLY, NULL, FW_SCALE_WORDS, offsetof(FwQuantizer, data), NULL, 0, NULL, NULL, NULL,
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
    for (int j = 0; j < FW_QUANT_NUM_OUT; ++j) fw_module_poly_out(&q->m, j, q->poly[j]);
    fw_quantizer_set_scale(q, fw_scale_builtin(1));
}
