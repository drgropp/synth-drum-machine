#include "dsp/lfo.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"

static const FwPortDesc k_in[FW_LFO_NUM_IN] = {
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
    {"rate", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_LFO_NUM_OUT] = {
    {"out", FW_PORT_CV, 0.0f, 0},
};
static const FwParamDesc k_params[FW_LFO_NUM_PARAMS] = {
    {"RATE", "Hz", 0.01f, 50.0f, 1.0f, FW_CURVE_EXP, 20.0f},
    {"SHAPE", "|sine|triangle|saw|square|random|stepped", 0.0f, 5.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"SYNC", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"DIV", "|1/16|1/8|1/4|1/2|1 bar|2 bars|4 bars", 0.0f, 6.0f, 2.0f, FW_CURVE_STEP, 0.0f},
    {"PHASE", "deg", 0.0f, 360.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"BIPOLAR", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"CHANNELS", "", 1.0f, 16.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"POLY PHASE", "|same|spread|random", 0.0f, 2.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

static const double k_div_beats[FW_LFO_NUM_DIVS] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0};

double fw_lfo_div_beats(int i) { return k_div_beats[i < 0 ? 0 : i >= FW_LFO_NUM_DIVS ? FW_LFO_NUM_DIVS - 1 : i]; }

float fw_lfo_shape(int shape, double p) {
    p -= floor(p);
    switch (shape) {
    case FW_LFO_SINE: return fw_sin2pi((float)p);
    case FW_LFO_TRI: return (float)(p < 0.25 ? 4.0 * p : p < 0.75 ? 2.0 - 4.0 * p : 4.0 * p - 4.0); // starts at 0, rising
    case FW_LFO_SAW: return (float)(2.0 * p - 1.0);
    case FW_LFO_SQUARE: return p < 0.5 ? 1.0f : -1.0f;
    default: return 0.0f;
    }
}

static unsigned float_bits(float f) {
    unsigned u;
    memcpy(&u, &f, sizeof u);
    return u;
}

float fw_lfo_level(const FwLfo* l) {
    const unsigned u = atomic_load_explicit(&((FwLfo*)l)->level_bits, memory_order_relaxed);
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static void voice_reset(FwLfoVoice* l) {
    l->phase = 0.0;
    l->clock_high = l->reset_high = 0;
    l->last_edge = -1;
    l->beat_len = 0.0;
    l->beats = 0;
    l->rnd_prev = l->rnd_cur = 0.0f;
}

static void lfo_reset(FwModule* m) {
    FwLfo* l = (FwLfo*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&l->v[c]);
    l->now = 0;
    l->n_ch = 1;
}

static void new_random(FwLfoVoice* l) {
    l->rnd_prev = l->rnd_cur;
    l->rnd_cur = fw_rng_bipolar(&l->rng);
}

static void lfo_process(FwModule* m, int n) {
    FwLfo* lf = (FwLfo*)m;
    const float rate = fw_param_advance(&m->params[FW_LFO_P_RATE], n);
    const int shape = (int)lroundf(fw_param_advance(&m->params[FW_LFO_P_SHAPE], n));
    const int sync = fw_param_advance(&m->params[FW_LFO_P_SYNC], n) > 0.5f && fw_input_connected(m, FW_LFO_IN_CLOCK);
    const int div = (int)lroundf(fw_param_advance(&m->params[FW_LFO_P_DIV], n));
    const int bipolar = fw_param_advance(&m->params[FW_LFO_P_BIPOLAR], n) > 0.5f;
    const double cycle_beats = fw_lfo_div_beats(div);
    int want = (int)lroundf(fw_param_advance(&m->params[FW_LFO_P_CHANNELS], n));
    want = want < 1 ? 1 : want > FW_MAX_CHANNELS ? FW_MAX_CHANNELS : want;
    const int pmode = (int)lroundf(fw_param_advance(&m->params[FW_LFO_P_POLY_PHASE], n));
    const int nin = fw_poly_channels(m);
    const int nch = nin > want ? nin : want;
    for (int c = lf->n_ch; c < nch; ++c) { // a channel coming on: in step with channel 1
        const FwRng keep = lf->v[c].rng;
        const float rp = lf->v[c].rand_phase;
        lf->v[c] = lf->v[0];
        lf->v[c].rng = keep, lf->v[c].rand_phase = rp;
    }
    lf->n_ch = nch;
    float ph_buf[FW_BLOCK];
    for (int s = 0; s < n; ++s) ph_buf[s] = fw_param_next(&m->params[FW_LFO_P_PHASE]) * (1.0f / 360.0f);
    float v = 0.0f;
    for (int ch = 0; ch < nch; ++ch) {
        FwLfoVoice* l = &lf->v[ch];
        const float* clk = fw_in_c(m, FW_LFO_IN_CLOCK, ch);
        const float* rst = fw_in_c(m, FW_LFO_IN_RESET, ch);
        const float* cv = fw_in_c(m, FW_LFO_IN_RATE, ch);
        float* out = fw_out_c(m, FW_LFO_OUT, ch);
        const float voice_off = ch == 0 || pmode == FW_LFO_PP_SAME ? 0.0f
                                : pmode == FW_LFO_PP_SPREAD       ? (float)ch / (float)nch
                                                                  : l->rand_phase;
        for (int s = 0; s < n; ++s) {
            const int64_t t = lf->now + s;
            const float ph_off = voice_off == 0.0f ? ph_buf[s] : ph_buf[s] + voice_off;
            const int r = fw_gate_read(l->reset_high, rst[s]);
            if (r && !l->reset_high) {
                l->phase = 0.0;
                l->beats = 0;
                new_random(l);
            }
            l->reset_high = r;
            const int c = fw_gate_read(l->clock_high, clk[s]);
            if (c && !l->clock_high) {
                if (l->last_edge >= 0) l->beat_len = (double)(t - l->last_edge);
                l->last_edge = t;
                if (sync) { // lock the phase to the beat count (the pulse with a reset is beat 0)
                    const double target = (double)l->beats++ / cycle_beats;
                    const double ph = target - floor(target);
                    if (ph < l->phase - 0.5) new_random(l); // the lock wraps a cycle
                    l->phase = ph;
                }
            }
            l->clock_high = c;

            double inc;
            if (sync && l->beat_len > 0.0)
                inc = 1.0 / (l->beat_len * cycle_beats);
            else
                inc = (double)(rate * fw_exp2f(fw_clampf(cv[s], -8.0f, 8.0f))) / (double)m->sample_rate;
            const double p = l->phase + ph_off;
            float y;
            if (shape == FW_LFO_RND_STEP) {
                y = l->rnd_cur;
            } else if (shape == FW_LFO_RND_SMOOTH) {
                const float k = 0.5f - 0.5f * fw_sin2pi((float)(0.25 + 0.5 * (p - floor(p)))); // 0 -> 1, cosine
                y = l->rnd_prev + (l->rnd_cur - l->rnd_prev) * k;
            } else {
                y = fw_lfo_shape(shape, p);
            }
            const float o = bipolar ? y * FW_AUDIO_V : (y + 1.0f) * FW_AUDIO_V;
            out[s] = o;
            if (ch == 0) v = o;
            l->phase += inc;
            if (l->phase >= 1.0) {
                l->phase -= floor(l->phase);
                new_random(l);
            }
        }
    }
    lf->now += n;
    fw_set_out_channels(m, FW_LFO_OUT, nch);
    atomic_store_explicit(&lf->level_bits, float_bits(v), memory_order_relaxed);
}

const FwModuleClass fw_lfo_class = {
    "LFO", FW_LFO_NUM_IN, FW_LFO_NUM_OUT, FW_LFO_NUM_PARAMS, k_in, k_out, k_params, lfo_reset, lfo_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_lfo_init(FwLfo* l, const char* label, float sample_rate, uint32_t seed) {
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) {
        fw_rng_seed(&l->v[c].rng, fw_seed_mix(seed, c == 0 ? 11u : 11u + 0x1000u * (uint32_t)c));
        FwRng pr;
        fw_rng_seed(&pr, fw_seed_mix(seed, 0x7A5Eu + (uint32_t)c));
        l->v[c].rand_phase = 0.5f + 0.5f * fw_rng_bipolar(&pr);
    }
    atomic_init(&l->level_bits, 0u);
    fw_module_init(&l->m, &fw_lfo_class, label, sample_rate);
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) l->v[c].rnd_cur = fw_rng_bipolar(&l->v[c].rng);
    fw_module_poly_out(&l->m, FW_LFO_OUT, l->poly[FW_LFO_OUT]);
}
