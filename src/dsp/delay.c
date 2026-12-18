#include "dsp/delay.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"

#define GLIDE_MS 120.0f      // how fast the "tape" follows a new time
#define WOW_HZ 0.55          // wow: slow
#define FLUTTER_HZ 6.3       // flutter: fast
#define WOW_DEPTH_S 0.0025f  // at full WOW
#define FLUTTER_DEPTH_S 0.00025f
#define HP_HZ 40.0f
#define MIN_DELAY 8.0        // samples kept clear of the write head (interpolation, wow)

static const FwPortDesc k_in[FW_DLY_NUM_IN] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 1 + FW_DLY_IN_L},
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"time", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_DLY_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_DLY_NUM_PARAMS] = {
    {"TIME", "s", 0.02f, FW_DLY_MAX_S, 0.375f, FW_CURVE_EXP, 0.0f}, // (the tape glide smooths it)
    {"SYNC", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"DIV", "|1/16|1/8T|1/8|1/8D|1/4|1/4D|1/2|1 bar", 0.0f, 7.0f, 3.0f, FW_CURVE_STEP, 0.0f},
    {"FEEDBACK", "%", 0.0f, 1.1f, 0.45f, FW_CURVE_LINEAR, 20.0f},
    {"TONE", "%", 0.0f, 1.0f, 0.55f, FW_CURVE_LINEAR, 20.0f},
    {"WOW", "%", 0.0f, 1.0f, 0.15f, FW_CURVE_LINEAR, 20.0f},
    {"PING", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"MIX", "%", 0.0f, 1.0f, 0.35f, FW_CURVE_LINEAR, 20.0f},
};

static const double k_div_beats[FW_DLY_NUM_DIVS] = {0.25, 1.0 / 3.0, 0.5, 0.75, 1.0, 1.5, 2.0, 4.0};
double fw_delay_div_beats(int i) { return k_div_beats[i < 0 ? 0 : i >= FW_DLY_NUM_DIVS ? FW_DLY_NUM_DIVS - 1 : i]; }

static double max_delay(const FwDelay* d) { return FW_DLY_LEN - 4.0 * MIN_DELAY - (WOW_DEPTH_S + FLUTTER_DEPTH_S) * d->m.sample_rate - 64.0; }

double fw_delay_target_s(const FwDelay* d) {
    const FwModule* m = &d->m;
    const double sr = m->sample_rate;
    double t;
    if (m->params[FW_DLY_P_SYNC].value > 0.5f && d->beat_len > 0.0) {
        t = fw_delay_div_beats((int)lroundf(m->params[FW_DLY_P_DIV].value)) * d->beat_len / sr;
        while (t * sr > max_delay(d)) t *= 0.5; // longer than the tape: halve
    } else {
        t = m->params[FW_DLY_P_TIME].value;
    }
    return t;
}

static void delay_reset(FwModule* m) {
    FwDelay* d = (FwDelay*)m;
    for (int c = 0; c < 2; ++c) {
        memset(d->line[c].buf, 0, sizeof d->line[c].buf);
        d->line[c].lp = d->line[c].hp_x1 = d->line[c].hp_y1 = 0.0f;
        fw_osn_init(&d->line[c].os, fw_quality_os_factor(fw_quality()));
    }
    d->pos = 0;
    d->delay_now = -1.0;
    d->clock_high = 0;
    d->since_clock = -1.0;
    d->beat_len = 0.0;
    d->wow_phase = d->flutter_phase = 0.0;
}

// 4-point Hermite read, `back` samples behind the write head.
static float read_at(const float* buf, int pos, double back) {
    const double rp = (double)pos - back;
    const double fl = floor(rp);
    const float f = (float)(rp - fl);
    const int i = (int)fl;
    const float xm1 = buf[(i - 1) & (FW_DLY_LEN - 1)], x0 = buf[i & (FW_DLY_LEN - 1)];
    const float x1 = buf[(i + 1) & (FW_DLY_LEN - 1)], x2 = buf[(i + 2) & (FW_DLY_LEN - 1)];
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * f + c2) * f + c1) * f + x0;
}

static inline float tape_sat(float x) {
    const float v = x * (1.0f / FW_DLY_CEILING_V);
    return FW_DLY_CEILING_V * v * fw_rsqrt1p(v * v);
}

static void delay_process(FwModule* m, int n) {
    FwDelay* d = (FwDelay*)m;
    const float sr = m->sample_rate;
    const int factor = fw_quality_os_factor(fw_quality());
    if (factor != d->factor) {
        d->factor = factor;
        d->latency = fw_osn_latency(factor);
        for (int c = 0; c < 2; ++c) fw_osn_set_factor(&d->line[c].os, factor);
    }
    // Tempo: count samples between clock pulses.
    const float* clk = m->in[FW_DLY_IN_CLOCK];
    const int clocked = fw_input_connected(m, FW_DLY_IN_CLOCK);
    for (int s = 0; s < n && clocked; ++s) {
        const int hi = fw_gate_read(d->clock_high, clk[s]);
        if (hi && !d->clock_high) {
            if (d->since_clock > 0.0) d->beat_len = d->since_clock;
            d->since_clock = 0.0;
        }
        d->clock_high = hi;
        if (d->since_clock >= 0.0) d->since_clock += 1.0;
    }
    if (!clocked) d->beat_len = 0.0;
    for (int k = FW_DLY_P_TIME; k <= FW_DLY_P_DIV; ++k) fw_param_advance(&m->params[k], n);
    fw_param_advance(&m->params[FW_DLY_P_PING], n);
    const int ping = m->params[FW_DLY_P_PING].value > 0.5f;
    const double target0 = fw_delay_target_s(d) * sr;
    if (d->delay_now < 0.0) d->delay_now = target0; // first block: no glide from 0

    const float* in_l = m->in[FW_DLY_IN_L];
    const float* in_r = m->in[FW_DLY_IN_R];
    const float* in_t = m->in[FW_DLY_IN_TIME];
    float* out_l = m->out[FW_DLY_OUT_L];
    float* out_r = m->out[FW_DLY_OUT_R];
    const float hp_r = fw_expf(-FW_TWO_PI * HP_HZ / sr);
    const double maxd = max_delay(d);
    const double wow_inc = WOW_HZ / sr, flut_inc = FLUTTER_HZ / sr;
    for (int s = 0; s < n; ++s) {
        const float fb = fw_param_next(&m->params[FW_DLY_P_FEEDBACK]);
        const float tone = fw_param_next(&m->params[FW_DLY_P_TONE]);
        const float wow = fw_param_next(&m->params[FW_DLY_P_WOW]);
        const float mix = fw_param_next(&m->params[FW_DLY_P_MIX]);
        // The tape follows the asked-for time.
        double target = target0 * (double)fw_exp2f(fw_clampf(in_t[s], -5.0f, 5.0f));
        target = target < MIN_DELAY + d->latency ? MIN_DELAY + d->latency : target > maxd ? maxd : target;
        d->delay_now += (target - d->delay_now) * d->glide_c;
        // Wow and flutter: a slow wobble with a random wander, a fast one.
        double mod = 0.0;
        if (wow > 0.0f) {
            d->wow_phase += wow_inc;
            if (d->wow_phase >= 1.0) d->wow_phase -= 1.0;
            d->flutter_phase += flut_inc;
            if (d->flutter_phase >= 1.0) d->flutter_phase -= 1.0;
            fw_drift_advance(&d->wow_drift, 1.0f / sr, 0.8f);
            const float w = 0.6f * fw_sin2pi((float)d->wow_phase) + 0.4f * fw_drift_value(&d->wow_drift);
            mod = wow * sr * (WOW_DEPTH_S * (0.5f + 0.5f * w) + FLUTTER_DEPTH_S * fw_sin2pi((float)d->flutter_phase));
        }
        // Read both lines (the oversampler's delay comes off the read time).
        const double back = d->delay_now + mod - d->latency;
        const float tone_c = 1.0f - fw_expf(-FW_TWO_PI * 700.0f * fw_exp2f(4.8f * tone) / sr);
        float wet[2], loop[2];
        for (int c = 0; c < 2; ++c) {
            FwDelayLine* L = &d->line[c];
            // (the right line runs a hair later under wow: stereo movement)
            wet[c] = read_at(L->buf, d->pos, back + (c ? 0.15 * mod : 0.0));
            L->lp += tone_c * (wet[c] - L->lp);
            float h = L->lp - L->hp_x1 + hp_r * L->hp_y1;
            if (fabsf(h) < 1e-20f) h = 0.0f;
            L->hp_x1 = L->lp;
            L->hp_y1 = h;
            loop[c] = h * fb;
        }
        float to_tape[2];
        if (ping) {
            to_tape[0] = 0.5f * (in_l[s] + in_r[s]) + loop[1];
            to_tape[1] = loop[0];
        } else {
            to_tape[0] = in_l[s] + loop[0];
            to_tape[1] = in_r[s] + loop[1];
        }
        for (int c = 0; c < 2; ++c) {
            FwDelayLine* L = &d->line[c];
            float up[FW_OS_MAX_FACTOR];
            fw_osn_up(&L->os, to_tape[c], up);
            for (int j = 0; j < factor; ++j) up[j] = tape_sat(up[j]);
            float y = fw_osn_down(&L->os, up);
            if (fabsf(y) < 1e-20f) y = 0.0f;
            L->buf[d->pos] = y;
        }
        d->pos = (d->pos + 1) & (FW_DLY_LEN - 1);
        out_l[s] = in_l[s] + mix * (wet[0] - in_l[s]);
        out_r[s] = in_r[s] + mix * (wet[1] - in_r[s]);
    }
}

const FwModuleClass fw_delay_class = {
    "DELAY", FW_DLY_NUM_IN, FW_DLY_NUM_OUT, FW_DLY_NUM_PARAMS, k_in, k_out, k_params, delay_reset, delay_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_delay_init(FwDelay* d, const char* label, float sample_rate, uint32_t seed) {
    d->glide_c = 1.0f - expf(-1.0f / (GLIDE_MS * 0.001f * sample_rate));
    d->factor = 0;
    d->latency = fw_osn_latency(2);
    (void)fw_osn_latency(4);
    fw_drift_seed(&d->wow_drift, seed);
    fw_module_init(&d->m, &fw_delay_class, label, sample_rate);
}
