#include "dsp/kick.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/rng.h"
#include "dsp/shaper.h"

#define DC_HZ 4.0f
#define DRIVE_MAX_GAIN 16.0f
#define VOLTS_TO_UNIT 0.2f // +/-5 V <-> +/-1 for the drive curve
// RUMBLE's tail.
#define RB_IN_HZ 220.0f
#define RB_DAMP_HZ 350.0f
#define RB_GAIN 1.4f
#define RB_DUCK 0.25f    // the tail's level right at a new hit ...
#define RB_DUCK_MS 150.0f // ... back up with this time constant
#define RB_DUCK_GLIDE_MS 4.0f // (how fast it dips: no step)
static const float k_rb_len[FW_KICK_RB_LINES] = {1201.0f, 1499.0f, 1733.0f, 1979.0f};
static const float k_rb_sign[FW_KICK_RB_LINES] = {1.0f, -1.0f, 1.0f, -1.0f};
// WIDTH.
#define W_HP_HZ 150.0f
#define W_DELAY_S 0.009f
#define W_FADE_S 0.05f
#define W_SIDE 0.6f

static const FwPortDesc k_in[FW_KICK_NUM_IN] = {
    {"trig", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 10.0f, 0}, // unpatched: full level
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
};
static const FwPortDesc k_out[FW_KICK_NUM_OUT] = {
    {"out", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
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
    {"MODEL", "|CLASSIC|ANALOG BOOM|PUNCH CLICK|FM|RUMBLE", 0.0f, 4.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"COLOUR", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 20.0f},
    {"WIDTH", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
};

float fw_kick_drive_curve(float x, float drive) {
    if (drive <= 0.0f) return x;
    const float g = 1.0f + (DRIVE_MAX_GAIN - 1.0f) * drive * drive;
    // tanh(g x) / tanh(g): full scale in -> full scale out at any drive.
    const float sat = fw_tanh(g * x) / fw_tanh(g);
    return x + (sat - x) * drive;
}

float fw_kick_colour_curve(float x, float colour) {
    const float c = 2.0f * colour - 1.0f;
    if (c == 0.0f) return x;
    if (c < 0.0f) { // warm: the tube curve (even harmonics), gently
        const float w = -c;
        return x + w * (fw_shape_tube(1.3f * x) * (1.0f / 1.3f) - x);
    }
    const float g = 1.0f + 2.0f * c; // hard: clipped harder and harder (full scale stays full scale)
    return x + c * (fw_shape_hard(g * x) - x);
}

const FwKickModel* fw_kick_model(const FwKick* k) {
    return fw_kick_model_at((int)lroundf(fw_param_target_value(&k->m.params[FW_KICK_P_MODEL])));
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
    k->model = fw_kick_model_at((int)lroundf(fw_param_advance(&m->params[FW_KICK_P_MODEL], n)));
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
    if (s->model != k->model) { // the slot changes model: a fresh state for it
        s->model = k->model;
        s->model->voice_init(s->mem.bytes, s->seed);
    }
    s->active = 1;
    s->fade = 1.0f;
    s->fade_pos = 0.0f;
    s->fade_step = 0.0f;
    s->model->voice_trigger(s->mem.bytes, &k->snap, fw_clampf(velocity, 0.0f, 1.0f));
    if (s->model->tail > 0.0f) k->rb_duck_target = RB_DUCK;
    k->tail_env = 0.0f;
    k->idle_samples = 0;
    atomic_fetch_add_explicit(&k->hits, 1u, memory_order_relaxed);
}

// Render all voices for [from, to) and sum into dst (and the ones whose
// model has a tail into send).
static void render_voices(FwKick* k, float* dst, float* send, int from, int to) {
    const int n = to - from;
    if (n <= 0) return;
    float tmp[FW_BLOCK];
    for (int i = 0; i < FW_KICK_VOICES; ++i) {
        FwKickSlot* s = &k->slots[i];
        if (!s->active) continue;
        const int alive = s->model->voice_render(s->mem.bytes, &k->snap, tmp, n);
        const int tail = s->model->tail > 0.0f;
        for (int j = 0; j < n; ++j) {
            dst[from + j] += tmp[j] * s->fade;
            if (tail) send[from + j] += tmp[j] * s->fade;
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
    memset(k->rb_buf, 0, sizeof k->rb_buf);
    memset(k->rb_lp, 0, sizeof k->rb_lp);
    k->rb_in1 = k->rb_in2 = 0.0f;
    k->rb_duck = k->rb_duck_target = 1.0f;
    k->rb_level = 0.0f;
    k->rb_pos = 0;
    k->col_lp = k->col_lp2 = k->col_hp_lp = k->col_pre_lp = 0.0f;
    memset(k->side_buf, 0, sizeof k->side_buf);
    k->side_pos = 0;
    k->w_ic1 = k->w_ic2 = k->w_ic3 = k->w_ic4 = 0.0f;
    k->tail_env = 1.0f;
    k->w_on = 0;
}

static int any_tail_voice(const FwKick* k) {
    for (int i = 0; i < FW_KICK_VOICES; ++i)
        if (k->slots[i].active && k->slots[i].model->tail > 0.0f) return 1;
    return 0;
}

// RUMBLE's tail over a block: send in, the tail added to sum.
static void rumble_tail(FwKick* k, const float* send, float* sum, int n) {
    const float sr = k->m.sample_rate, rs = sr / 48000.0f;
    const float rt = 0.8f + 1.5f * k->snap.length;
    const float a_in = 1.0f - fw_expf(-FW_TWO_PI * RB_IN_HZ / sr);
    const float a_d = 1.0f - fw_expf(-FW_TWO_PI * RB_DAMP_HZ / sr);
    const float duck_c = 1.0f - fw_expf(-1.0f / (RB_DUCK_MS * 0.001f * sr));
    const float glide_c = 1.0f - fw_expf(-1.0f / (RB_DUCK_GLIDE_MS * 0.001f * sr));
    float g[FW_KICK_RB_LINES];
    int len[FW_KICK_RB_LINES];
    for (int i = 0; i < FW_KICK_RB_LINES; ++i) {
        len[i] = (int)fw_minf(k_rb_len[i] * rs, (float)FW_KICK_RB_LEN - 1.0f);
        g[i] = powf(10.0f, -3.0f * (float)len[i] / (rt * sr));
    }
    float peak = 0.0f;
    for (int s = 0; s < n; ++s) {
        k->rb_in1 += a_in * (send[s] - k->rb_in1);
        k->rb_in2 += a_in * (k->rb_in1 - k->rb_in2);
        float v[FW_KICK_RB_LINES], tot = 0.0f;
        for (int i = 0; i < FW_KICK_RB_LINES; ++i) {
            const float y = k->rb_buf[i][(k->rb_pos - len[i]) & (FW_KICK_RB_LEN - 1)];
            k->rb_lp[i] += a_d * (y - k->rb_lp[i]);
            if (fabsf(k->rb_lp[i]) < 1e-20f) k->rb_lp[i] = 0.0f;
            v[i] = k->rb_lp[i];
            tot += v[i];
        }
        const float hh = 0.5f * tot; // Householder, 4 lines
        for (int i = 0; i < FW_KICK_RB_LINES; ++i)
            k->rb_buf[i][k->rb_pos & (FW_KICK_RB_LEN - 1)] = g[i] * (v[i] - hh) + 0.5f * k_rb_sign[i] * k->rb_in2;
        k->rb_pos = (k->rb_pos + 1) & (FW_KICK_RB_LEN - 1);
        const float t = 0.5f * tot * RB_GAIN * k->rb_duck;
        k->rb_duck += (k->rb_duck_target - k->rb_duck) * glide_c;
        k->rb_duck_target += (1.0f - k->rb_duck_target) * duck_c;
        sum[s] += t;
        peak = fw_maxf(peak, fabsf(t));
    }
    k->rb_level = peak;
}

static void kick_process(FwModule* m, int n) {
    FwKick* k = (FwKick*)m;
    const float* trig = m->in[FW_KICK_IN_TRIG];
    const float* accent = m->in[FW_KICK_IN_ACCENT];
    float* out = m->out[FW_KICK_OUT];
    float* out_r = m->out[FW_KICK_OUT_R];
    float sum[FW_BLOCK], send[FW_BLOCK];
    memset(sum, 0, sizeof(float) * (size_t)n);
    memset(send, 0, sizeof(float) * (size_t)n);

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
            render_voices(k, sum, send, seg, s);
            seg = s;
            const float v = (1.0f - acc_amt) + acc_amt * fw_clampf(accent[s] * 0.1f, 0.0f, 1.0f);
            start_hit(k, v);
        }
        k->trig_high = high;
    }
    render_voices(k, sum, send, seg, n);
    // RUMBLE's tail, while a tail model plays or the tail still rings.
    const int tail_on = any_tail_voice(k) || k->rb_level > 1e-7f;
    if (tail_on) rumble_tail(k, send, sum, n);
    else k->rb_level = 0.0f;

    // Idle long enough for the drive filters and DC blocker to be empty:
    // output silence without doing the work.
    if (!any_active(k) && !tail_on) {
        if (k->idle_samples > 4 * FW_OS_TAPS + (int)m->sample_rate) {
            memset(out, 0, sizeof(float) * (size_t)n);
            memset(out_r, 0, sizeof(float) * (size_t)n);
            for (int s = 0; s < n; ++s) {
                fw_param_next(&m->params[FW_KICK_P_DRIVE]);
                fw_param_next(&m->params[FW_KICK_P_LEVEL]);
                fw_param_next(&m->params[FW_KICK_P_COLOUR]);
                fw_param_next(&m->params[FW_KICK_P_WIDTH]);
            }
            k->w_on = 0;
            return;
        }
        k->idle_samples += n;
    } else if (!any_active(k)) {
        k->idle_samples = 0;
    }
    const float sr = m->sample_rate;
    const float col_hp_c = 1.0f - fw_expf(-FW_TWO_PI * 2000.0f / sr);
    // WIDTH's high-pass (state variable, Butterworth).
    const float wg = fw_tan_pi(W_HP_HZ / sr);
    const float wk = 1.41421356f; // (two Butterworth 2-poles: steep, a gentle knee)
    const float wa1 = 1.0f / (1.0f + wg * (wg + wk)), wa2 = wg * wa1, wa3 = wg * wa2;
    const int w_delay = (int)(W_DELAY_S * sr);
    const float w_inc = 1.0f / (W_FADE_S * sr);

    for (int s = 0; s < n; ++s) {
        const float drive = fw_param_next(&m->params[FW_KICK_P_DRIVE]);
        const float level = fw_param_next(&m->params[FW_KICK_P_LEVEL]);
        const float colour = fw_param_next(&m->params[FW_KICK_P_COLOUR]);
        const float width = fw_param_next(&m->params[FW_KICK_P_WIDTH]);
        const float c = 2.0f * colour - 1.0f;
        // Hard COLOUR lifts the top going into the clipper (it clips bright,
        // digital); 0 at neutral and warm.
        k->col_pre_lp += col_hp_c * (sum[s] - k->col_pre_lp);
        const float x = (sum[s] + 3.0f * fw_maxf(c, 0.0f) * (sum[s] - k->col_pre_lp)) * VOLTS_TO_UNIT;
        float y;
        if (k->oversample) {
            float up[2];
            fw_os_up(&k->os, x, up);
            up[0] = fw_kick_colour_curve(fw_kick_drive_curve(up[0], drive), colour);
            up[1] = fw_kick_colour_curve(fw_kick_drive_curve(up[1], drive), colour);
            y = fw_os_down(&k->os, up);
        } else {
            y = fw_kick_colour_curve(fw_kick_drive_curve(x, drive), colour);
        }
        // COLOUR's filters: warm rolls the top off, hard lifts it (both
        // states always run, so moving through neutral is smooth).
        const float warm_hz = 18000.0f * fw_exp2f(-3.0f * fw_maxf(-c, 0.0f)); // 2-pole, 18 -> 2.25 kHz
        const float wc = 1.0f - fw_expf(-FW_TWO_PI * fw_minf(warm_hz, 0.45f * sr) / sr);
        k->col_lp += wc * (y - k->col_lp);
        k->col_lp2 += wc * (k->col_lp - k->col_lp2);
        k->col_hp_lp += col_hp_c * (y - k->col_hp_lp);
        if (c < 0.0f) y += fw_minf(1.0f, -8.0f * c) * (k->col_lp2 - y);
        else if (c > 0.0f) y += 0.5f * c * (y - k->col_hp_lp);
        // DC blocker.
        float h = y - k->dc_x1 + k->dc_r * k->dc_y1;
        if (fabsf(h) < 1e-20f) h = 0.0f;
        k->dc_x1 = y;
        k->dc_y1 = h;
        float l = h * (1.0f / VOLTS_TO_UNIT) * level, r = l;
        // WIDTH (skipped while 0: r = l exactly).
        if (width > 0.0f || k->w_on) {
            k->w_on = 1;
            const float v3 = l - k->w_ic2;
            const float v1 = wa1 * k->w_ic1 + wa2 * v3;
            const float v2 = k->w_ic2 + wa2 * k->w_ic1 + wa3 * v3;
            k->w_ic1 = 2.0f * v1 - k->w_ic1;
            k->w_ic2 = 2.0f * v2 - k->w_ic2;
            const float hp1 = l - wk * v1 - v2;
            const float u3 = hp1 - k->w_ic4;
            const float u1 = wa1 * k->w_ic3 + wa2 * u3;
            const float u2 = k->w_ic4 + wa2 * k->w_ic3 + wa3 * u3;
            k->w_ic3 = 2.0f * u1 - k->w_ic3;
            k->w_ic4 = 2.0f * u2 - k->w_ic4;
            const float hp = hp1 - wk * u1 - u2;
            k->side_buf[k->side_pos] = hp;
            const float sd = k->side_buf[(k->side_pos - w_delay) & (FW_KICK_SIDE_LEN - 1)];
            k->side_pos = (k->side_pos + 1) & (FW_KICK_SIDE_LEN - 1);
            k->tail_env = fw_minf(1.0f, k->tail_env + w_inc);
            const float side = sd * width * W_SIDE * k->tail_env * k->tail_env;
            l += side;
            r -= side;
            if (width == 0.0f) { // landed at 0: mono again from here
                k->w_on = 0;
                k->w_ic1 = k->w_ic2 = k->w_ic3 = k->w_ic4 = 0.0f;
                memset(k->side_buf, 0, sizeof k->side_buf);
            }
        }
        out[s] = l;
        out_r[s] = r;
    }
}

const FwModuleClass fw_kick_class = {
    "KICK", FW_KICK_NUM_IN, FW_KICK_NUM_OUT, FW_KICK_NUM_PARAMS, k_in, k_out, k_params, kick_reset, kick_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_kick_init(FwKick* k, const char* label, float sample_rate, const FwKickModel* model, uint32_t seed) {
    k->model = model;
    k->oversample = 1;
    k->dc_r = expf(-FW_TWO_PI * DC_HZ / sample_rate);
    fw_ring_init(&k->manual, k->manual_storage, FW_KICK_MANUAL_CAP, sizeof(float));
    atomic_init(&k->hits, 0u);
    for (int i = 0; i < FW_KICK_VOICES; ++i) {
        k->slots[i].model = model;
        k->slots[i].seed = fw_seed_mix(seed, (uint32_t)i);
        model->voice_init(k->slots[i].mem.bytes, k->slots[i].seed);
    }
    fw_module_init(&k->m, &fw_kick_class, label, sample_rate);
    fw_param_set_value(&k->m.params[FW_KICK_P_MODEL], (float)fw_kick_model_index(model));
    snapshot(k, 0);
    k->acc_amt = fw_param_target_value(&k->m.params[FW_KICK_P_ACCENT]);
}

void fw_kick_trigger(FwKick* k, float velocity) { fw_ring_write(&k->manual, &velocity, 1); }

void fw_kick_hit(FwKick* k, float velocity) {
    start_hit(k, (1.0f - k->acc_amt) + k->acc_amt * fw_clampf(velocity, 0.0f, 1.0f));
}

unsigned fw_kick_hits(const FwKick* k) { return atomic_load_explicit(&((FwKick*)k)->hits, memory_order_relaxed); }
