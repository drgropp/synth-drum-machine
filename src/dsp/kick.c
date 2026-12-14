#include "dsp/kick.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/rng.h"

#define DC_HZ 4.0f
#define DRIVE_MAX_GAIN 16.0f
#define VOLTS_TO_UNIT 0.2f // +/-5 V <-> +/-1 for the drive curve

static const FwPortDesc k_in[FW_KICK_NUM_IN] = {
    {"trig", FW_PORT_GATE},
    {"accent", FW_PORT_CV},
    {"pitch", FW_PORT_PITCH},
};
static const FwPortDesc k_out[FW_KICK_NUM_OUT] = {
    {"out", FW_PORT_AUDIO},
};
static const FwParamDesc k_params[FW_KICK_NUM_PARAMS] = {
    {"PITCH", "Hz", 25.0f, 200.0f, 48.0f, FW_CURVE_EXP, 20.0f},
    {"P DEPTH", "oct", 0.0f, 5.0f, 2.2f, FW_CURVE_LINEAR, 20.0f},
    {"P CURVE", "%", 0.0f, 1.0f, 0.55f, FW_CURVE_LINEAR, 20.0f},
    {"P DECAY", "s", 0.005f, 0.5f, 0.055f, FW_CURVE_EXP, 20.0f},
    {"ATTACK", "s", 0.0f, 0.02f, 0.0003f, FW_CURVE_SQUARE, 20.0f},
    {"HOLD", "s", 0.0f, 0.5f, 0.03f, FW_CURVE_SQUARE, 20.0f},
    {"LENGTH", "s", 0.03f, 3.0f, 0.45f, FW_CURVE_EXP, 20.0f},
    {"PHASE", "deg", 0.0f, 90.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"TRS LVL", "%", 0.0f, 1.0f, 0.35f, FW_CURVE_SQUARE, 20.0f},
    {"TRS DEC", "s", 0.001f, 0.08f, 0.008f, FW_CURVE_EXP, 20.0f},
    {"TRS TONE", "Hz", 300.0f, 12000.0f, 3500.0f, FW_CURVE_EXP, 20.0f},
    {"DRIVE", "%", 0.0f, 1.0f, 0.2f, FW_CURVE_LINEAR, 20.0f},
    {"ACCENT", "%", 0.0f, 1.0f, 0.6f, FW_CURVE_LINEAR, 20.0f},
    {"LEVEL", "dB", 0.0f, 1.0f, 1.0f, FW_CURVE_SQUARE, 20.0f},
};

float fw_kick_drive_curve(float x, float drive) {
    if (drive <= 0.0f) return x;
    const float g = 1.0f + (DRIVE_MAX_GAIN - 1.0f) * drive * drive;
    // tanh(g x) / tanh(g): full scale in -> full scale out at any drive.
    const float sat = fw_tanh(g * x) / fw_tanh(g);
    return x + (sat - x) * drive;
}

static void snapshot(FwKick* k, int n) {
    FwModule* m = &k->m;
    FwKickParams* p = &k->snap;
    p->sample_rate = m->sample_rate;
    p->base_hz = fw_param_advance(&m->params[FW_KICK_P_PITCH], n) * fw_exp2f(fw_clampf(m->in[FW_KICK_IN_PITCH][0], -5.0f, 5.0f));
    p->depth_oct = fw_param_advance(&m->params[FW_KICK_P_DEPTH], n);
    p->curve = fw_param_advance(&m->params[FW_KICK_P_CURVE], n);
    p->p_decay = fw_param_advance(&m->params[FW_KICK_P_PDECAY], n);
    p->attack = fw_param_advance(&m->params[FW_KICK_P_ATTACK], n);
    p->hold = fw_param_advance(&m->params[FW_KICK_P_HOLD], n);
    p->length = fw_param_advance(&m->params[FW_KICK_P_LENGTH], n);
    p->start_phase = fw_param_advance(&m->params[FW_KICK_P_PHASE], n) / 360.0f;
    p->trs_level = fw_param_advance(&m->params[FW_KICK_P_TRS_LEVEL], n);
    p->trs_decay = fw_param_advance(&m->params[FW_KICK_P_TRS_DECAY], n);
    p->trs_tone = fw_param_advance(&m->params[FW_KICK_P_TRS_TONE], n);
}

static void start_hit(FwKick* k, float velocity) {
    const float fade_step = 1.0f / (FW_KICK_FADE_MS * 0.001f * k->m.sample_rate);
    // Every hit still ringing fades out; none is cut.
    for (int i = 0; i < FW_KICK_VOICES; ++i)
        if (k->slots[i].active && k->slots[i].fade_step == 0.0f) k->slots[i].fade_step = fade_step;
    // A free slot, else the quietest fading one.
    int pick = -1;
    for (int i = 0; i < FW_KICK_VOICES && pick < 0; ++i)
        if (!k->slots[i].active) pick = i;
    if (pick < 0) {
        pick = 0;
        for (int i = 1; i < FW_KICK_VOICES; ++i)
            if (k->slots[i].fade < k->slots[pick].fade) pick = i;
    }
    FwKickSlot* s = &k->slots[pick];
    s->active = 1;
    s->fade = 1.0f;
    s->fade_pos = 0.0f;
    s->fade_step = 0.0f;
    k->model->voice_trigger(s->mem.bytes, &k->snap, fw_clampf(velocity, 0.0f, 1.0f));
    k->idle_samples = 0;
    atomic_fetch_add_explicit(&k->hits, 1u, memory_order_relaxed);
}

// Render all voices for [from, to) and sum into dst.
static void render_voices(FwKick* k, float* dst, int from, int to) {
    const int n = to - from;
    if (n <= 0) return;
    float tmp[FW_BLOCK];
    for (int i = 0; i < FW_KICK_VOICES; ++i) {
        FwKickSlot* s = &k->slots[i];
        if (!s->active) continue;
        const int alive = k->model->voice_render(s->mem.bytes, &k->snap, tmp, n);
        for (int j = 0; j < n; ++j) {
            dst[from + j] += tmp[j] * s->fade;
            if (s->fade_step > 0.0f) {
                s->fade_pos = fw_minf(s->fade_pos + s->fade_step, 1.0f);
                s->fade = 0.5f + 0.5f * fw_sin2pi(0.25f + 0.5f * s->fade_pos); // cos(pi * pos)
            }
        }
        if (!alive || (s->fade_step > 0.0f && s->fade_pos >= 1.0f)) {
            s->active = 0;
            s->fade = 0.0f;
            s->fade_pos = 0.0f;
            s->fade_step = 0.0f;
        }
    }
}

static int any_active(const FwKick* k) {
    for (int i = 0; i < FW_KICK_VOICES; ++i)
        if (k->slots[i].active) return 1;
    return 0;
}

static void kick_reset(FwModule* m) {
    FwKick* k = (FwKick*)m;
    for (int i = 0; i < FW_KICK_VOICES; ++i) {
        k->slots[i].active = 0;
        k->slots[i].fade = 0.0f;
        k->slots[i].fade_pos = 0.0f;
        k->slots[i].fade_step = 0.0f;
    }
    k->trig_high = 0;
    k->idle_samples = 1 << 20;
    k->dc_x1 = k->dc_y1 = 0.0f;
    fw_os_init(&k->os);
}

static void kick_process(FwModule* m, int n) {
    FwKick* k = (FwKick*)m;
    const float* trig = m->in[FW_KICK_IN_TRIG];
    const float* accent = m->in[FW_KICK_IN_ACCENT];
    const int accent_patched = fw_input_connected(m, FW_KICK_IN_ACCENT);
    float* out = m->out[FW_KICK_OUT];
    float sum[FW_BLOCK];
    memset(sum, 0, sizeof(float) * (size_t)n);

    snapshot(k, n);
    const float acc_amt = fw_param_advance(&m->params[FW_KICK_P_ACCENT], n);
    k->acc_amt = acc_amt;

    // Manual hits (UI) start at the top of the block.
    float vel;
    while (fw_ring_read(&k->manual, &vel, 1) == 1) start_hit(k, vel);

    // Split the block at trigger edges so each hit starts on its exact sample.
    int seg = 0;
    for (int s = 0; s < n; ++s) {
        const int high = fw_gate_read(k->trig_high, trig[s]);
        if (high && !k->trig_high) {
            render_voices(k, sum, seg, s);
            seg = s;
            float v = 1.0f;
            if (accent_patched) v = (1.0f - acc_amt) + acc_amt * fw_clampf(accent[s] * 0.1f, 0.0f, 1.0f);
            start_hit(k, v);
        }
        k->trig_high = high;
    }
    render_voices(k, sum, seg, n);

    // Idle long enough for the drive filters and DC blocker to be empty:
    // output silence without doing the work.
    if (!any_active(k)) {
        if (k->idle_samples > 4 * FW_OS_TAPS + (int)m->sample_rate) {
            memset(out, 0, sizeof(float) * (size_t)n);
            for (int s = 0; s < n; ++s) {
                fw_param_next(&m->params[FW_KICK_P_DRIVE]);
                fw_param_next(&m->params[FW_KICK_P_LEVEL]);
            }
            return;
        }
        k->idle_samples += n;
    }

    for (int s = 0; s < n; ++s) {
        const float drive = fw_param_next(&m->params[FW_KICK_P_DRIVE]);
        const float level = fw_param_next(&m->params[FW_KICK_P_LEVEL]);
        const float x = sum[s] * VOLTS_TO_UNIT;
        float y;
        if (k->oversample) {
            float up[2];
            fw_os_up(&k->os, x, up);
            up[0] = fw_kick_drive_curve(up[0], drive);
            up[1] = fw_kick_drive_curve(up[1], drive);
            y = fw_os_down(&k->os, up);
        } else {
            y = fw_kick_drive_curve(x, drive);
        }
        // DC blocker.
        float h = y - k->dc_x1 + k->dc_r * k->dc_y1;
        if (fabsf(h) < 1e-20f) h = 0.0f;
        k->dc_x1 = y;
        k->dc_y1 = h;
        out[s] = h * (1.0f / VOLTS_TO_UNIT) * level;
    }
}

const FwModuleClass fw_kick_class = {
    "KICK", FW_KICK_NUM_IN, FW_KICK_NUM_OUT, FW_KICK_NUM_PARAMS, k_in, k_out, k_params, kick_reset, kick_process,
};

void fw_kick_init(FwKick* k, const char* label, float sample_rate, const FwKickModel* model, uint32_t seed) {
    k->model = model;
    k->oversample = 1;
    k->dc_r = expf(-FW_TWO_PI * DC_HZ / sample_rate);
    fw_ring_init(&k->manual, k->manual_storage, FW_KICK_MANUAL_CAP, sizeof(float));
    atomic_init(&k->hits, 0u);
    for (int i = 0; i < FW_KICK_VOICES; ++i) model->voice_init(k->slots[i].mem.bytes, fw_seed_mix(seed, (uint32_t)i));
    fw_module_init(&k->m, &fw_kick_class, label, sample_rate);
    snapshot(k, 0);
    k->acc_amt = fw_param_target_value(&k->m.params[FW_KICK_P_ACCENT]);
}

void fw_kick_trigger(FwKick* k, float velocity) { fw_ring_write(&k->manual, &velocity, 1); }

void fw_kick_hit(FwKick* k, float velocity) {
    start_hit(k, (1.0f - k->acc_amt) + k->acc_amt * fw_clampf(velocity, 0.0f, 1.0f));
}

unsigned fw_kick_hits(const FwKick* k) { return atomic_load_explicit(&((FwKick*)k)->hits, memory_order_relaxed); }
