#include "dsp/ladder.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"

#define K_MAX 4.4f       // feedback at RES 1: past 4 (the edge), so the oscillation starts quickly
#define RAIL_LIN 8.0f    // the output stage: linear to +/-8 V, then a soft knee ...
#define RAIL_SPAN 4.0f   // ... to +/-12 V at most
#define IN_SCALE 0.01f   // volts -> internal units at DRIVE 0 (5 V -> 0.05: clean)
#define DRIVE_GAIN 39.0f // DRIVE 1: input x40 (+32 dB), half of that made up at the output
#define FB_KNEE 0.05f    // the feedback limiter's level (internal units): sets the oscillation's size
#define NOISE_LEVEL 1e-5f // 0.5 mV at the input: inaudible, starts the oscillation

static const FwPortDesc k_in[FW_LAD_NUM_IN] = {
    {"in", FW_PORT_AUDIO, 0.0f, 0},
    {"cv", FW_PORT_CV, 0.0f, 0},
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
};
static const FwPortDesc k_out[FW_LAD_NUM_OUT] = {
    {"out", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_LAD_NUM_PARAMS] = {
    {"CUTOFF", "Hz", 20.0f, 20000.0f, 1200.0f, FW_CURVE_EXP, 15.0f},
    {"RES", "%", 0.0f, 1.0f, 0.3f, FW_CURVE_LINEAR, 15.0f},
    {"DRIVE", "%", 0.0f, 1.0f, 0.2f, FW_CURVE_LINEAR, 15.0f},
    {"BASS", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"POLES", "|2-POLE|4-POLE", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"CV AMT", "oct/V", -1.0f, 1.0f, 1.0f, FW_CURVE_LINEAR, 15.0f},
    {"KEYTRK", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    FW_ANALOG_PARAM,
};

float fw_ladder_k(float res) { return K_MAX * fw_clampf(res, 0.0f, 1.0f); }

// The output stage's rails (volts): linear up to RAIL_LIN.
static inline float rail(float v) {
    const float a = fabsf(v);
    if (a <= RAIL_LIN) return v;
    const float e = (a - RAIL_LIN) * (1.0f / RAIL_SPAN);
    const float r = RAIL_LIN + RAIL_SPAN * e / sqrtf(1.0f + e * e);
    return v < 0.0f ? -r : r;
}

// The stage curve's slope through the origin at v: sat(v) / v.
static inline float slope_at(float v) { return fw_rsqrt1p(v * v); }

static void ladder_reset(FwModule* m) {
    FwLadder* f = (FwLadder*)m;
    for (int i = 0; i < 4; ++i) f->s[i] = f->y[i] = 0.0f;
    f->oct_prev = -1.0f;
    f->noise = 0x1234567u;
    fw_osn_init(&f->os, fw_quality_os_factor(fw_quality()));
    f->drift_from = 0.0f;
}

// One step of the filter at the oversampled rate. g: the stages' prewarped
// gain, k: feedback, x: input (internal units, bass compensation applied).
// Returns the 4-pole output; *y2 the 2-pole one.
static inline float step(FwLadder* f, float g, const float* gm, float k, float x, float* y2) {
    float* s = f->s;
    // Linearise each stage's curve around where it is now.
    float* yl = f->y;
    const float fb_slope = slope_at(yl[3] * (1.0f / FB_KNEE)); // the limiter, around the last output
    const float b0 = slope_at(yl[0]), b1 = slope_at(yl[1]), b2 = slope_at(yl[2]), b3 = slope_at(yl[3]);
    const float a0 = slope_at(x - k * fb_slope * yl[3]); // the first stage's input, estimated
    // Stage i: y = (s + g a u) / (1 + g b) = alpha u + beta.
    const float g0 = g * gm[0], g1 = g * gm[1], g2 = g * gm[2], g3 = g * gm[3];
    const float d0 = 1.0f / (1.0f + g0 * b0), d1 = 1.0f / (1.0f + g1 * b1);
    const float d2 = 1.0f / (1.0f + g2 * b2), d3 = 1.0f / (1.0f + g3 * b3);
    const float al0 = g0 * a0 * d0, al1 = g1 * b0 * d1, al2 = g2 * b1 * d2, al3 = g3 * b2 * d3;
    const float be0 = s[0] * d0, be1 = s[1] * d1, be2 = s[2] * d2, be3 = s[3] * d3;
    const float A = al0 * al1 * al2 * al3;
    const float B = ((be0 * al1 + be1) * al2 + be2) * al3 + be3;
    // The loop, solved: y3 = A (x - k c y3) + B.
    const float kc = k * fb_slope;
    const float y3 = (A * x + B) / (1.0f + A * kc);
    const float u0 = x - kc * y3;
    const float y0 = al0 * u0 + be0;
    const float y1 = al1 * y0 + be1;
    const float yy2 = al2 * y1 + be2;
    const float y3b = al3 * yy2 + be3;
    s[0] = 2.0f * y0 - s[0];
    s[1] = 2.0f * y1 - s[1];
    s[2] = 2.0f * yy2 - s[2];
    s[3] = 2.0f * y3b - s[3];
    yl[0] = y0, yl[1] = y1, yl[2] = yy2, yl[3] = y3b;
    *y2 = y1;
    return y3b;
}

static void ladder_process(FwModule* m, int n) {
    FwLadder* f = (FwLadder*)m;
    const float sr = m->sample_rate;
    const float* in = m->in[FW_LAD_IN_AUDIO];
    const float* cv = m->in[FW_LAD_IN_CV];
    const float* pitch = m->in[FW_LAD_IN_PITCH];
    float* out = m->out[FW_LAD_OUT];
    const int factor = f->force_factor ? f->force_factor : fw_quality_os_factor(fw_quality());
    if (factor > 1) fw_osn_set_factor(&f->os, factor);
    const float rate = sr * (float)factor;

    // ANALOG: fixed offsets from the seed, a slow drift; skipped at 0.
    const float analog = m->params[FW_LAD_P_ANALOG].value;
    fw_param_advance(&m->params[FW_LAD_P_ANALOG], n);
    float gm[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    // At full: cutoff +/-3.6 semitones, resonance +/-12%, stage mismatch
    // +/-6% (linear in the knob); wander 150 cents and per-note brightness
    // +/-400 cents (by fw_analog_curve).
    float oct_tol = 0.0f, k_tol = 1.0f, drift_to = 0.0f, an_note = 0.0f;
    const float drift_from = f->drift_from;
    if (analog > 0.0f) {
        const float c = fw_analog_curve(analog);
        oct_tol = analog * f->analog.tol[0] * (360.0f / 1200.0f);
        k_tol = 1.0f + analog * 0.12f * f->analog.tol[1];
        for (int i = 0; i < 4; ++i) gm[i] = 1.0f + analog * 0.06f * f->analog.tol[2 + i];
        drift_to = fw_analog_wander(&f->analog, analog, (float)n / sr) * c * (150.0f / 1200.0f);
        an_note = c * (400.0f / 1200.0f);
    }
    f->drift_from = drift_to;

    for (int s = 0; s < n; ++s) {
        const float cutoff = fw_param_next(&m->params[FW_LAD_P_CUTOFF]);
        const float res = fw_param_next(&m->params[FW_LAD_P_RES]);
        const float drive = fw_param_next(&m->params[FW_LAD_P_DRIVE]);
        const float bass = fw_param_next(&m->params[FW_LAD_P_BASS]);
        const float poles = fw_param_next(&m->params[FW_LAD_P_POLES]);
        const float cv_amt = fw_param_next(&m->params[FW_LAD_P_CV_AMT]);
        const float keytrk = fw_param_next(&m->params[FW_LAD_P_KEYTRACK]);
        const float drift = drift_from + (drift_to - drift_from) * (float)(s + 1) / (float)n;
        float oct = fw_clampf(cv[s] * cv_amt + pitch[s] * keytrk, -12.0f, 12.0f) + oct_tol + drift;
        if (analog > 0.0f) {
            fw_analog_watch_pitch(&f->analog, pitch[s]); // a new note: a new brightness
            fw_analog_watch_env(&f->analog, cv[s]);
            oct += an_note * f->analog.note;
        }
        const float fc = fw_clampf(cutoff * fw_exp2f(oct), 5.0f, 0.45f * sr);
        const float g1 = fw_tan_pi(fc / rate);
        const float g0 = f->oct_prev < 0.0f ? g1 : f->oct_prev; // (the last sample's g)
        f->oct_prev = g1;

        const float k = fw_ladder_k(res) * k_tol;
        const float gd = 1.0f + DRIVE_GAIN * drive * drive;
        const float in_gain = IN_SCALE * gd;
        const float out_gain = 1.0f / (IN_SCALE * sqrtf(gd));
        f->noise = f->noise * 1664525u + 1013904223u;
        const float whisper = NOISE_LEVEL * ((float)(int32_t)f->noise * (1.0f / 2147483648.0f));
        const float x = in[s] * in_gain * (1.0f + (bass > 0.5f ? k : 0.0f)) + whisper;

        float up[FW_OS_MAX_FACTOR], y4[FW_OS_MAX_FACTOR], y2[FW_OS_MAX_FACTOR];
        if (factor > 1) fw_osn_up(&f->os, x, up);
        else up[0] = x;
        for (int j = 0; j < factor; ++j) {
            // The cutoff moves smoothly across the oversampled steps (audio-rate FM stays clean).
            const float g = g0 + (g1 - g0) * (float)(j + 1) / (float)factor;
            y4[j] = step(f, g, gm, k, up[j], &y2[j]);
        }
        float* y = poles > 0.5f ? y4 : y2;
        for (int j = 0; j < factor; ++j) y[j] = rail(y[j] * out_gain);
        out[s] = factor > 1 ? fw_osn_down(&f->os, y) : y[0];
    }
    for (int i = 0; i < 4; ++i) {
        if (!isfinite(f->s[i]) || !isfinite(f->y[i])) f->s[i] = f->y[i] = 0.0f; // never stays broken
        if (fabsf(f->s[i]) < 1e-20f) f->s[i] = 0.0f;
    }
}

const FwModuleClass fw_ladder_class = {
    "LADDER", FW_LAD_NUM_IN, FW_LAD_NUM_OUT, FW_LAD_NUM_PARAMS, k_in, k_out, k_params, ladder_reset, ladder_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_ladder_init(FwLadder* f, const char* label, float sample_rate, uint32_t seed) {
    f->force_factor = 0;
    fw_analog_seed(&f->analog, seed);
    fw_module_init(&f->m, &fw_ladder_class, label, sample_rate);
}
