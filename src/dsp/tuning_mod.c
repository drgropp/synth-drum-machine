#include "dsp/tuning_mod.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

static const FwPortDesc k_out[FW_TUN_NUM_OUT] = {
    {"tuning", FW_PORT_CV, 0.0f, 0},
};
static const FwParamDesc k_params[FW_TUN_NUM_PARAMS] = {
    {"A", "Hz", FW_TUNING_A_MIN, FW_TUNING_A_MAX, 440.0f, FW_CURVE_LINEAR, 0.0f},
    {"ROOT", "|C|C#|D|D#|E|F|F#|G|G#|A|A#|B", 0.0f, 11.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"JI", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

// The knob as the tuning reads it: A to 0.1 Hz (a knob drag never lands
// exactly on 440 otherwise).
static float a_of(const FwModule* m) {
    return roundf(fw_param_target_value(&m->params[FW_TUN_P_A]) * 10.0f) / 10.0f;
}

static void spec_from(const FwTuningMod* t, const FwScale* s, int has_kbm, const FwKbm* k, FwTuningSpec* out) {
    fw_tuning_spec_default(out);
    out->scale = *s;
    out->has_kbm = has_kbm;
    if (has_kbm) out->kbm = *k;
    out->a_hz = a_of(&t->m);
    out->root = (int)lroundf(fw_param_target_value(&t->m.params[FW_TUN_P_ROOT]));
    out->adaptive = fw_param_target_value(&t->m.params[FW_TUN_P_JI]) > 0.5f;
}

static void rebuild(FwTuningMod* t) {
    FwTuningSpec s;
    spec_from(t, &t->scale, t->has_kbm, &t->kbm, &s);
    fw_tuning_build(&s, &t->table);
    t->seen_a = s.a_hz, t->seen_root = s.root, t->seen_ji = s.adaptive;
}

static void tun_reset(FwModule* m) { (void)m; }

static void tun_process(FwModule* m, int n) {
    FwTuningMod* t = (FwTuningMod*)m;
    for (int p = 0; p < FW_TUN_NUM_PARAMS; ++p) fw_param_advance(&m->params[p], n);
    int changed = 0;
    const unsigned seq = atomic_load_explicit(&m->data_seq, memory_order_acquire);
    if (seq != t->seen_seq) {
        uint32_t w[FW_TUNING_WORDS];
        FwScale s;
        FwKbm k;
        int hk;
        if (fw_data_read(m, 0, w, FW_TUNING_WORDS) && fw_tuning_from_words(w, &s, &hk, &k) == 0) {
            t->scale = s, t->kbm = k, t->has_kbm = hk;
            changed = 1;
        }
        if (!(seq & 1u)) t->seen_seq = seq;
    }
    if (a_of(m) != t->seen_a || (int)lroundf(fw_param_target_value(&m->params[FW_TUN_P_ROOT])) != t->seen_root ||
        (fw_param_target_value(&m->params[FW_TUN_P_JI]) > 0.5f) != t->seen_ji)
        changed = 1;
    if (changed) rebuild(t);
    memset(m->out[FW_TUN_OUT], 0, sizeof(float) * (size_t)n);
}

const FwModuleClass fw_tuning_class = {
    "TUNING", FW_TUN_NUM_IN, FW_TUN_NUM_OUT, FW_TUN_NUM_PARAMS, NULL, k_out, k_params, tun_reset, tun_process, NULL, 0,
    NULL, FW_TUNING_WORDS, offsetof(FwTuningMod, data), NULL, 0, NULL, NULL, NULL,
};

void fw_tuning_mod_set(FwTuningMod* t, const FwScale* s, const FwKbm* kbm) {
    uint32_t w[FW_TUNING_WORDS];
    fw_tuning_to_words(s, kbm, w);
    fw_data_write(&t->m, 0, w, FW_TUNING_WORDS);
}

void fw_tuning_mod_spec(const FwTuningMod* t, FwTuningSpec* out) {
    uint32_t w[FW_TUNING_WORDS];
    for (int i = 0; i < FW_TUNING_WORDS; ++i) w[i] = fw_data_get(&t->m, i);
    FwScale s;
    FwKbm k;
    int hk;
    if (fw_tuning_from_words(w, &s, &hk, &k) != 0) {
        FwTuningSpec d;
        fw_tuning_spec_default(&d);
        s = d.scale, hk = 0;
    }
    spec_from(t, &s, hk, &k, out);
}

void fw_tuning_mod_init(FwTuningMod* t, const char* label, float sample_rate) {
    for (int i = 0; i < FW_TUNING_WORDS; ++i) atomic_init(&t->data[i], 0u);
    fw_module_init(&t->m, &fw_tuning_class, label, sample_rate);
    FwTuningSpec d;
    fw_tuning_spec_default(&d);
    fw_tuning_mod_set(t, &d.scale, NULL);
    t->scale = d.scale;
    fw_kbm_default(&t->kbm);
    t->has_kbm = 0;
    t->seen_seq = atomic_load_explicit(&t->m.data_seq, memory_order_relaxed);
    rebuild(t);
}

const FwTuning* fw_tuning_of(const FwModule* m, int input) {
    const FwModule* s = m->in_src[input];
    if (fw_input_connected(m, input) && s && s->cls == &fw_tuning_class) return &((const FwTuningMod*)s)->table;
    return fw_tuning_global();
}
