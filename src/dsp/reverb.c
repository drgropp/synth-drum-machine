#include "dsp/reverb.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"

#define WET_GAIN 0.6f
#define MOD_SAMPLES 6.0f // at 48 kHz
#define IN_HP_HZ 20.0f

static const FwPortDesc k_in[FW_RVB_NUM_IN] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 1 + FW_RVB_IN_L},
};
static const FwPortDesc k_out[FW_RVB_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_RVB_NUM_PARAMS] = {
    {"MODE", "|PLATE|HALL", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"SIZE", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 200.0f}, // slow: the lines stretch, no zipper
    {"DECAY", "s", 0.2f, 20.0f, 2.5f, FW_CURVE_EXP, 20.0f},
    {"DAMPING", "%", 0.0f, 1.0f, 0.4f, FW_CURVE_LINEAR, 20.0f},
    {"PRE-DELAY", "s", 0.0f, 0.25f, 0.02f, FW_CURVE_SQUARE, 20.0f},
    {"MIX", "%", 0.0f, 1.0f, 0.3f, FW_CURVE_LINEAR, 20.0f},
};

// Line lengths at 48 kHz (mutually prime-ish), per mode.
static const float k_len[2][FW_RVB_LINES] = {
    {997.0f, 1153.0f, 1327.0f, 1433.0f, 1601.0f, 1789.0f, 1951.0f, 2113.0f}, // PLATE
    {1913.0f, 2287.0f, 2633.0f, 3011.0f, 3343.0f, 3709.0f, 4091.0f, 4513.0f}, // HALL
};
static const float k_ap_len[FW_RVB_AP] = {142.0f, 107.0f, 379.0f, 277.0f};
static const float k_ap_g[2] = {0.72f, 0.62f};    // diffusion: plate denser
static const float k_ap_scale[2] = {1.0f, 1.6f};  // hall: longer diffusers, softer onset
static const float k_sl[FW_RVB_LINES] = {1, -1, 1, -1, 1, -1, 1, -1};
static const float k_sr[FW_RVB_LINES] = {1, 1, -1, -1, 1, 1, -1, -1};
static const float k_in_sign[FW_RVB_LINES] = {1, 1, -1, 1, -1, 1, -1, -1};

static void reverb_reset(FwModule* m) {
    FwReverb* r = (FwReverb*)m;
    memset(r->line, 0, sizeof r->line);
    memset(r->lp, 0, sizeof r->lp);
    memset(r->ap, 0, sizeof r->ap);
    memset(r->pre, 0, sizeof r->pre);
    r->pos = 0;
    r->mod_phase = 0.0;
    r->in_hp_x1 = r->in_hp_y1 = 0.0f;
}

static inline float read_lin(const float* buf, int mask, int pos, float back) {
    const float rp = (float)pos - back;
    const float fl = floorf(rp);
    const float f = rp - fl;
    const int i = (int)fl;
    const float a = buf[i & mask], b = buf[(i + 1) & mask];
    return a + f * (b - a);
}

static void reverb_process(FwModule* m, int n) {
    FwReverb* r = (FwReverb*)m;
    const float sr = m->sample_rate;
    const float rs = sr / 48000.0f;
    const int mode = fw_param_advance(&m->params[FW_RVB_P_MODE], n) > 0.5f;
    const float size = fw_param_advance(&m->params[FW_RVB_P_SIZE], n);
    const float decay = fw_param_advance(&m->params[FW_RVB_P_DECAY], n);
    const float damping = fw_param_advance(&m->params[FW_RVB_P_DAMPING], n);
    // Per block: line lengths and their decay gains, damping, diffusers.
    const float scale = (0.5f + size) * rs;
    float len[FW_RVB_LINES], g[FW_RVB_LINES];
    for (int i = 0; i < FW_RVB_LINES; ++i) {
        len[i] = fw_minf(k_len[mode][i] * scale, (float)FW_RVB_LINE_LEN - 2.0f * MOD_SAMPLES * rs - 4.0f);
        g[i] = powf(10.0f, -3.0f * len[i] / (decay * sr)); // -60 dB in DECAY seconds
    }
    const float damp_hz = 20000.0f * fw_exp2f(-4.0f * damping) * (mode ? 0.8f : 1.0f);
    const float dc = 1.0f - fw_expf(-FW_TWO_PI * fw_minf(damp_hz, 0.45f * sr) / sr);
    float ap_len[FW_RVB_AP];
    for (int k = 0; k < FW_RVB_AP; ++k) ap_len[k] = k_ap_len[k] * k_ap_scale[mode] * rs;
    const float apg = k_ap_g[mode];
    const float hp_r = fw_expf(-FW_TWO_PI * IN_HP_HZ / sr);
    const float in_gain = 1.0f / sqrtf((float)FW_RVB_LINES);
    const float mod_depth = MOD_SAMPLES * rs, mod_inc = 0.71f / sr;

    const float* in_l = m->in[FW_RVB_IN_L];
    const float* in_r = m->in[FW_RVB_IN_R];
    float* out_l = m->out[FW_RVB_OUT_L];
    float* out_r = m->out[FW_RVB_OUT_R];
    for (int s = 0; s < n; ++s) {
        const float pre_s = fw_param_next(&m->params[FW_RVB_P_PREDELAY]) * sr;
        const float mix = fw_param_next(&m->params[FW_RVB_P_MIX]);
        // In: the mono sum, high-passed (no DC into the tank), pre-delayed.
        const float x = 0.5f * (in_l[s] + in_r[s]);
        float h = x - r->in_hp_x1 + hp_r * r->in_hp_y1;
        if (fabsf(h) < 1e-20f) h = 0.0f;
        r->in_hp_x1 = x;
        r->in_hp_y1 = h;
        r->pre[r->pos & (FW_RVB_PRE_LEN - 1)] = h;
        float d = read_lin(r->pre, FW_RVB_PRE_LEN - 1, r->pos, fw_minf(pre_s, (float)FW_RVB_PRE_LEN - 2.0f));
        // Diffusers.
        for (int k = 0; k < FW_RVB_AP; ++k) {
            const float bo = read_lin(r->ap[k], FW_RVB_AP_LEN - 1, r->pos, ap_len[k]);
            const float y = bo - apg * d;
            r->ap[k][r->pos & (FW_RVB_AP_LEN - 1)] = d + apg * y;
            d = y;
        }
        // The tank: read, damp, mix (Householder), write back with the input.
        r->mod_phase += mod_inc;
        if (r->mod_phase >= 1.0) r->mod_phase -= 1.0;
        const float m0 = mod_depth * (1.0f + fw_sin2pi((float)r->mod_phase));
        const float m3 = mod_depth * (1.0f + fw_sin2pi((float)r->mod_phase * 1.27f + 0.25f));
        float v[FW_RVB_LINES], sum = 0.0f, wl = 0.0f, wr = 0.0f;
        for (int i = 0; i < FW_RVB_LINES; ++i) {
            const float back = len[i] + (i == 0 ? m0 : i == 3 ? m3 : 0.0f);
            const float y = read_lin(r->line[i], FW_RVB_LINE_LEN - 1, r->pos, back);
            r->lp[i] += dc * (y - r->lp[i]);
            if (fabsf(r->lp[i]) < 1e-20f) r->lp[i] = 0.0f;
            v[i] = r->lp[i];
            sum += v[i];
            wl += k_sl[i] * v[i];
            wr += k_sr[i] * v[i];
        }
        const float hh = sum * (2.0f / FW_RVB_LINES);
        for (int i = 0; i < FW_RVB_LINES; ++i)
            r->line[i][r->pos & (FW_RVB_LINE_LEN - 1)] = g[i] * (v[i] - hh) + k_in_sign[i] * in_gain * d;
        ++r->pos;
        if (r->pos >= (1 << 30)) r->pos -= (1 << 30); // (a multiple of every buffer length)
        wl *= WET_GAIN * in_gain;
        wr *= WET_GAIN * in_gain;
        out_l[s] = in_l[s] + mix * (wl - in_l[s]);
        out_r[s] = in_r[s] + mix * (wr - in_r[s]);
    }
}

const FwModuleClass fw_reverb_class = {
    "REVERB", FW_RVB_NUM_IN, FW_RVB_NUM_OUT, FW_RVB_NUM_PARAMS, k_in, k_out, k_params, reverb_reset, reverb_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_reverb_init(FwReverb* r, const char* label, float sample_rate) {
    fw_module_init(&r->m, &fw_reverb_class, label, sample_rate);
}
