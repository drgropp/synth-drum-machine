#include "dsp/pitch_readout.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/tuning_mod.h"

static const FwPortDesc k_in[FW_PR_NUM_IN] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"tuning", FW_PORT_CV, 0.0f, 0},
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

static void pr_reset(FwModule* m) {
    FwPitchReadout* p = (FwPitchReadout*)m;
    p->v = 0.0f;
    p->primed = 0;
}

static void pr_process(FwModule* m, int n) {
    FwPitchReadout* p = (FwPitchReadout*)m;
    const float* in = m->in[FW_PR_IN_PITCH];
    for (int s = 0; s < n; ++s) {
        const float x = fw_clampf(in[s], -10.0f, 10.0f);
        if (!p->primed) p->v = x, p->primed = 1;
        p->v += (x - p->v) * p->coeff;
    }
    const FwTuning* t = fw_tuning_of(m, FW_PR_IN_TUNING);
    int key;
    const float nv = fw_tuning_nearest(t, p->v, &key);
    atomic_store_explicit(&p->ui_volts, fbits(p->v), memory_order_relaxed);
    atomic_store_explicit(&p->ui_a, fbits(t->a_hz), memory_order_relaxed);
    atomic_store_explicit(&p->ui_cents, fbits((p->v - nv) * 1200.0f), memory_order_relaxed);
    atomic_store_explicit(&p->ui_degree, key >= 0 ? t->degree[key] : -1, memory_order_relaxed);
    atomic_store_explicit(&p->ui_n, t->scale.n, memory_order_relaxed);
    atomic_store_explicit(&p->ui_patched, fw_input_connected(m, FW_PR_IN_PITCH), memory_order_relaxed);
}

const FwModuleClass fw_pitch_readout_class = {
    "PITCH READOUT", FW_PR_NUM_IN, FW_PR_NUM_OUT, FW_PR_NUM_PARAMS, k_in, NULL, NULL, pr_reset, pr_process, NULL, 0,
    NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_pitch_readout_init(FwPitchReadout* p, const char* label, float sample_rate) {
    p->coeff = fw_onepole_coeff(FW_PR_SMOOTH_MS, sample_rate);
    atomic_init(&p->ui_volts, 0u);
    atomic_init(&p->ui_a, fbits(440.0f));
    atomic_init(&p->ui_cents, 0u);
    atomic_init(&p->ui_degree, 0);
    atomic_init(&p->ui_n, 12);
    atomic_init(&p->ui_patched, 0);
    fw_module_init(&p->m, &fw_pitch_readout_class, label, sample_rate);
}

FwPitchReading fw_pitch_readout_get(const FwPitchReadout* p) {
    FwPitchReadout* q = (FwPitchReadout*)p;
    FwPitchReading r;
    r.volts = bitsf(atomic_load_explicit(&q->ui_volts, memory_order_relaxed));
    r.a_hz = bitsf(atomic_load_explicit(&q->ui_a, memory_order_relaxed));
    r.deg_cents = bitsf(atomic_load_explicit(&q->ui_cents, memory_order_relaxed));
    r.degree = atomic_load_explicit(&q->ui_degree, memory_order_relaxed);
    r.n_degrees = atomic_load_explicit(&q->ui_n, memory_order_relaxed);
    r.patched = atomic_load_explicit(&q->ui_patched, memory_order_relaxed);
    return r;
}

float fw_pitch_hz(float volts) { return (float)(261.6255653 * exp2((double)volts)); }

void fw_pitch_name(float volts, float a_hz, char* name, int len, float* cents) {
    static const char* const k_names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (!(a_hz > 0.0f)) a_hz = 440.0f;
    // Semitones above A4 at this concert pitch.
    const double semis = 12.0 * log2((double)fw_pitch_hz(volts) / (double)a_hz);
    const double r = floor(semis + 0.5);
    if (cents) *cents = (float)((semis - r) * 100.0);
    const int midi = 69 + (int)r;
    const int pc = ((midi % 12) + 12) % 12;
    const int octave = (midi - pc) / 12 - 1;
    if (!name || len <= 0) return;
    // (no snprintf in the dsp code: built by hand)
    char buf[16];
    int k = 0;
    for (const char* c = k_names[pc]; *c; ++c) buf[k++] = *c;
    int o = octave;
    if (o < 0) buf[k++] = '-', o = -o;
    if (o >= 10) buf[k++] = (char)('0' + (o / 10) % 10);
    buf[k++] = (char)('0' + o % 10);
    buf[k] = '\0';
    int i = 0;
    for (; i < len - 1 && buf[i]; ++i) name[i] = buf[i];
    name[i] = '\0';
}
