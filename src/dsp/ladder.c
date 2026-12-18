#include "dsp/ladder.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"
#include "dsp/simd.h"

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

static void voice_reset(FwLadderVoice* f, int c) {
    for (int i = 0; i < 4; ++i) f->s[i] = f->y[i] = 0.0f;
    f->oct_prev = -1.0f;
    f->noise = 0x1234567u + 0x9E3779B9u * (uint32_t)c;
    fw_osn_init(&f->os, fw_quality_os_factor(fw_quality()));
    f->drift_from = 0.0f;
}

static void ladder_reset(FwModule* m) {
    FwLadder* f = (FwLadder*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&f->v[c], c);
    f->n_ch = 1;
}

// One step of the filter at the oversampled rate. g: the stages' prewarped
// gain, k: feedback, x: input (internal units, bass compensation applied).
// Returns the 4-pole output; *y2 the 2-pole one.
static inline float step(FwLadderVoice* f, float g, const float* gm, float k, float x, float* y2) {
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

typedef struct {
    float cutoff[FW_BLOCK], res[FW_BLOCK], drive[FW_BLOCK], bass[FW_BLOCK], poles[FW_BLOCK], cv_amt[FW_BLOCK],
        keytrk[FW_BLOCK];
    float analog;
    int factor;
} Knobs;

// One voice's block, before the filter itself: per sample, the input x
// (internal units), the cutoff gains g0 (last sample's) and g1, the
// feedback k and the output gain.
typedef struct {
    float x[FW_BLOCK], g0[FW_BLOCK], g1[FW_BLOCK], k[FW_BLOCK], og[FW_BLOCK];
    float gm[4];
} Prep;

static void voice_prep(FwLadderVoice* f, const Knobs* kn, float sr, const float* in, const float* cv, const float* pitch,
                       int n, Prep* p) {
    const int factor = kn->factor;
    if (factor > 1) fw_osn_set_factor(&f->os, factor);
    const float rate = sr * (float)factor;
    const float analog = kn->analog;
    float* gm = p->gm;
    gm[0] = gm[1] = gm[2] = gm[3] = 1.0f;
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
        const float cutoff = kn->cutoff[s], res = kn->res[s], drive = kn->drive[s], bass = kn->bass[s];
        const float cv_amt = kn->cv_amt[s], keytrk = kn->keytrk[s];
        const float drift = drift_from + (drift_to - drift_from) * (float)(s + 1) / (float)n;
        float oct = fw_clampf(cv[s] * cv_amt + pitch[s] * keytrk, -12.0f, 12.0f) + oct_tol + drift;
        if (analog > 0.0f) {
            fw_analog_watch_pitch(&f->analog, pitch[s]); // a new note: a new brightness
            fw_analog_watch_env(&f->analog, cv[s]);
            oct += an_note * f->analog.note;
        }
        const float fc = fw_clampf(cutoff * fw_exp2f(oct), 5.0f, 0.45f * sr);
        const float g1 = fw_tan_pi(fc / rate);
        p->g0[s] = f->oct_prev < 0.0f ? g1 : f->oct_prev; // (the last sample's g)
        p->g1[s] = g1;
        f->oct_prev = g1;

        const float k = fw_ladder_k(res) * k_tol;
        const float gd = 1.0f + DRIVE_GAIN * drive * drive;
        const float in_gain = IN_SCALE * gd;
        p->og[s] = 1.0f / (IN_SCALE * sqrtf(gd));
        f->noise = f->noise * 1664525u + 1013904223u;
        const float whisper = NOISE_LEVEL * ((float)(int32_t)f->noise * (1.0f / 2147483648.0f));
        p->x[s] = in[s] * in_gain * (1.0f + (bass > 0.5f ? k : 0.0f)) + whisper;
        p->k[s] = k;
    }
}

static void voice_finish(FwLadderVoice* f) {
    for (int i = 0; i < 4; ++i) {
        if (!isfinite(f->s[i]) || !isfinite(f->y[i])) f->s[i] = f->y[i] = 0.0f; // never stays broken
        if (fabsf(f->s[i]) < 1e-20f) f->s[i] = 0.0f;
    }
}

// The filter, one voice (plain C).
static void voice_core(FwLadderVoice* f, const Knobs* kn, const Prep* p, float* out, int n) {
    const int factor = kn->factor;
    for (int s = 0; s < n; ++s) {
        const float g0 = p->g0[s], g1 = p->g1[s], k = p->k[s], out_gain = p->og[s], x = p->x[s];
        float up[FW_OS_MAX_FACTOR], y4[FW_OS_MAX_FACTOR], y2[FW_OS_MAX_FACTOR];
        if (factor > 1) fw_osn_up(&f->os, x, up);
        else up[0] = x;
        for (int j = 0; j < factor; ++j) {
            // The cutoff moves smoothly across the oversampled steps (audio-rate FM stays clean).
            const float g = g0 + (g1 - g0) * (float)(j + 1) / (float)factor;
            y4[j] = step(f, g, p->gm, k, up[j], &y2[j]);
        }
        float* y = kn->poles[s] > 0.5f ? y4 : y2;
        for (int j = 0; j < factor; ++j) y[j] = rail(y[j] * out_gain);
        out[s] = factor > 1 ? fw_osn_down(&f->os, y) : y[0];
    }
    voice_finish(f);
}

// ---------------------------------------------------------------- four voices at once (7a)
//
// The same filter on four voices, one per SIMD lane (dsp/simd.h), operation
// for operation as step() / rail() above: each lane is bit for bit its
// voice's plain C result (test_poly_ladder_simd).

static inline FwV4 v_slope_at(FwV4 v) { return fw_v4_rsqrt1p(fw_v4_mul(v, v)); }

static inline FwV4 v_rail(FwV4 v) {
    const FwV4 a = fw_v4_abs(v);
    const FwV4 lin = fw_v4_set1(RAIL_LIN), span = fw_v4_set1(RAIL_SPAN);
    const FwV4 e = fw_v4_mul(fw_v4_sub(a, lin), fw_v4_set1(1.0f / RAIL_SPAN));
    const FwV4 r = fw_v4_add(lin, fw_v4_div(fw_v4_mul(span, e), fw_v4_sqrt(fw_v4_add(fw_v4_set1(1.0f), fw_v4_mul(e, e)))));
    const FwV4 signed_r = fw_v4_select(fw_v4_lt(v, fw_v4_set1(0.0f)), fw_v4_sub(fw_v4_set1(0.0f), r), r);
    return fw_v4_select(fw_v4_le(a, lin), v, signed_r);
}

typedef struct {
    FwV4 s[4], y[4];
} Lanes;

static inline FwV4 v_step(Lanes* L, FwV4 g, const FwV4* gm, FwV4 k, FwV4 x, FwV4* y2) {
    const FwV4 one = fw_v4_set1(1.0f), two = fw_v4_set1(2.0f);
    const FwV4 fb_slope = v_slope_at(fw_v4_mul(L->y[3], fw_v4_set1(1.0f / FB_KNEE)));
    const FwV4 b0 = v_slope_at(L->y[0]), b1 = v_slope_at(L->y[1]), b2 = v_slope_at(L->y[2]), b3 = v_slope_at(L->y[3]);
    const FwV4 a0 = v_slope_at(fw_v4_sub(x, fw_v4_mul(fw_v4_mul(k, fb_slope), L->y[3])));
    const FwV4 g0 = fw_v4_mul(g, gm[0]), g1 = fw_v4_mul(g, gm[1]), g2 = fw_v4_mul(g, gm[2]), g3 = fw_v4_mul(g, gm[3]);
    const FwV4 d0 = fw_v4_div(one, fw_v4_add(one, fw_v4_mul(g0, b0)));
    const FwV4 d1 = fw_v4_div(one, fw_v4_add(one, fw_v4_mul(g1, b1)));
    const FwV4 d2 = fw_v4_div(one, fw_v4_add(one, fw_v4_mul(g2, b2)));
    const FwV4 d3 = fw_v4_div(one, fw_v4_add(one, fw_v4_mul(g3, b3)));
    const FwV4 al0 = fw_v4_mul(fw_v4_mul(g0, a0), d0), al1 = fw_v4_mul(fw_v4_mul(g1, b0), d1);
    const FwV4 al2 = fw_v4_mul(fw_v4_mul(g2, b1), d2), al3 = fw_v4_mul(fw_v4_mul(g3, b2), d3);
    const FwV4 be0 = fw_v4_mul(L->s[0], d0), be1 = fw_v4_mul(L->s[1], d1);
    const FwV4 be2 = fw_v4_mul(L->s[2], d2), be3 = fw_v4_mul(L->s[3], d3);
    const FwV4 A = fw_v4_mul(fw_v4_mul(fw_v4_mul(al0, al1), al2), al3);
    const FwV4 B = fw_v4_add(
        fw_v4_mul(fw_v4_add(fw_v4_mul(fw_v4_add(fw_v4_mul(be0, al1), be1), al2), be2), al3), be3);
    const FwV4 kc = fw_v4_mul(k, fb_slope);
    const FwV4 y3 = fw_v4_div(fw_v4_add(fw_v4_mul(A, x), B), fw_v4_add(one, fw_v4_mul(A, kc)));
    const FwV4 u0 = fw_v4_sub(x, fw_v4_mul(kc, y3));
    const FwV4 y0 = fw_v4_add(fw_v4_mul(al0, u0), be0);
    const FwV4 yy1 = fw_v4_add(fw_v4_mul(al1, y0), be1);
    const FwV4 yy2 = fw_v4_add(fw_v4_mul(al2, yy1), be2);
    const FwV4 y3b = fw_v4_add(fw_v4_mul(al3, yy2), be3);
    L->s[0] = fw_v4_sub(fw_v4_mul(two, y0), L->s[0]);
    L->s[1] = fw_v4_sub(fw_v4_mul(two, yy1), L->s[1]);
    L->s[2] = fw_v4_sub(fw_v4_mul(two, yy2), L->s[2]);
    L->s[3] = fw_v4_sub(fw_v4_mul(two, y3b), L->s[3]);
    L->y[0] = y0, L->y[1] = yy1, L->y[2] = yy2, L->y[3] = y3b;
    *y2 = yy1;
    return y3b;
}

// Four voices' filters (lanes whose voice is NULL run on a scratch voice
// and are thrown away). The voices must be prepared (voice_prep).
static void quad_core(FwLadderVoice* const vv[4], const Knobs* kn, const Prep* const pp[4], float* const out[4], int n) {
    const int factor = kn->factor;
    Lanes L;
    float tmp[4];
    for (int i = 0; i < 4; ++i) {
        for (int l = 0; l < 4; ++l) tmp[l] = vv[l]->s[i];
        L.s[i] = fw_v4_load(tmp);
        for (int l = 0; l < 4; ++l) tmp[l] = vv[l]->y[i];
        L.y[i] = fw_v4_load(tmp);
    }
    FwV4 gm[4];
    for (int i = 0; i < 4; ++i) {
        for (int l = 0; l < 4; ++l) tmp[l] = pp[l]->gm[i];
        gm[i] = fw_v4_load(tmp);
    }
    FwOversampler4 os;
    FwOversampler* osv[4] = {&vv[0]->os, &vv[1]->os, &vv[2]->os, &vv[3]->os};
    if (factor > 1) fw_osn4_gather(&os, osv);
    const FwV4 fac = fw_v4_set1((float)factor);
    for (int s = 0; s < n; ++s) {
        float xg[4], g0a[4], g1a[4], ka[4], oga[4];
        for (int l = 0; l < 4; ++l)
            xg[l] = pp[l]->x[s], g0a[l] = pp[l]->g0[s], g1a[l] = pp[l]->g1[s], ka[l] = pp[l]->k[s], oga[l] = pp[l]->og[s];
        const FwV4 g0 = fw_v4_load(g0a), g1 = fw_v4_load(g1a), k = fw_v4_load(ka), og = fw_v4_load(oga);
        float up[FW_OS_MAX_FACTOR * 4];
        if (factor > 1) fw_osn4_up(&os, xg, up);
        else memcpy(up, xg, sizeof xg);
        FwV4 y4[FW_OS_MAX_FACTOR], y2[FW_OS_MAX_FACTOR];
        for (int j = 0; j < factor; ++j) {
            const FwV4 g = fw_v4_add(g0, fw_v4_div(fw_v4_mul(fw_v4_sub(g1, g0), fw_v4_set1((float)(j + 1))), fac));
            y4[j] = v_step(&L, g, gm, k, fw_v4_load(up + 4 * j), &y2[j]);
        }
        const FwV4* y = kn->poles[s] > 0.5f ? y4 : y2;
        float yo[FW_OS_MAX_FACTOR * 4];
        for (int j = 0; j < factor; ++j) fw_v4_store(yo + 4 * j, v_rail(fw_v4_mul(y[j], og)));
        float o4[4];
        if (factor > 1) fw_osn4_down(&os, yo, o4);
        else memcpy(o4, yo, sizeof o4);
        for (int l = 0; l < 4; ++l) out[l][s] = o4[l];
    }
    if (factor > 1) fw_osn4_scatter(&os, osv);
    for (int i = 0; i < 4; ++i) {
        fw_v4_store(tmp, L.s[i]);
        for (int l = 0; l < 4; ++l) vv[l]->s[i] = tmp[l];
        fw_v4_store(tmp, L.y[i]);
        for (int l = 0; l < 4; ++l) vv[l]->y[i] = tmp[l];
    }
    for (int l = 0; l < 4; ++l) voice_finish(vv[l]);
}

static void ladder_process(FwModule* m, int n) {
    FwLadder* lf = (FwLadder*)m;
    Knobs kn;
    kn.factor = lf->force_factor ? lf->force_factor : fw_quality_os_factor(fw_quality());
    // ANALOG: fixed offsets from the seed, a slow drift; skipped at 0.
    kn.analog = m->params[FW_LAD_P_ANALOG].value;
    fw_param_advance(&m->params[FW_LAD_P_ANALOG], n);
    for (int s = 0; s < n; ++s) {
        kn.cutoff[s] = fw_param_next(&m->params[FW_LAD_P_CUTOFF]);
        kn.res[s] = fw_param_next(&m->params[FW_LAD_P_RES]);
        kn.drive[s] = fw_param_next(&m->params[FW_LAD_P_DRIVE]);
        kn.bass[s] = fw_param_next(&m->params[FW_LAD_P_BASS]);
        kn.poles[s] = fw_param_next(&m->params[FW_LAD_P_POLES]);
        kn.cv_amt[s] = fw_param_next(&m->params[FW_LAD_P_CV_AMT]);
        kn.keytrk[s] = fw_param_next(&m->params[FW_LAD_P_KEYTRACK]);
    }
    const int nch = fw_poly_channels(m);
    for (int c = lf->n_ch; c < nch; ++c) voice_reset(&lf->v[c], c);
    lf->n_ch = nch;
    // Voice skipping (dsp/module.h): channels nothing will hear are left
    // as they are, 0 V out.
    int run[FW_MAX_CHANNELS], nrun = 0;
    for (int c = 0; c < nch; ++c) {
        if (nch > 1 && ((m->skip >> c) & 1u)) {
            memset(fw_out_c(m, FW_LAD_OUT, c), 0, sizeof(float) * (size_t)n);
            continue;
        }
        run[nrun++] = c;
    }
    if (nch == 1 || lf->force_scalar) { // mono (exactly the pre-7a filter), or tests' plain C
        for (int r = 0; r < nrun; ++r) {
            const int c = run[r];
            Prep p;
            voice_prep(&lf->v[c], &kn, m->sample_rate, fw_in_c(m, FW_LAD_IN_AUDIO, c), fw_in_c(m, FW_LAD_IN_CV, c),
                       fw_in_c(m, FW_LAD_IN_PITCH, c), n, &p);
            voice_core(&lf->v[c], &kn, &p, fw_out_c(m, FW_LAD_OUT, c), n);
        }
    } else {
        // Poly: four voices a time; a short last group runs spare lanes on
        // scratch (whose output is dropped).
        static _Thread_local FwLadderVoice scratch_v;
        static _Thread_local float scratch_out[FW_BLOCK];
        Prep p[4];
        for (int r0 = 0; r0 < nrun; r0 += 4) {
            FwLadderVoice* vv[4];
            const Prep* pp[4];
            float* out[4];
            for (int l = 0; l < 4; ++l) {
                if (r0 + l < nrun) {
                    const int c = run[r0 + l];
                    vv[l] = &lf->v[c];
                    voice_prep(vv[l], &kn, m->sample_rate, fw_in_c(m, FW_LAD_IN_AUDIO, c), fw_in_c(m, FW_LAD_IN_CV, c),
                               fw_in_c(m, FW_LAD_IN_PITCH, c), n, &p[l]);
                    out[l] = fw_out_c(m, FW_LAD_OUT, c);
                } else {
                    vv[l] = &scratch_v;
                    if (scratch_v.os.factor != 2 && scratch_v.os.factor != 4) fw_osn_init(&scratch_v.os, kn.factor);
                    if (kn.factor > 1) fw_osn_set_factor(&scratch_v.os, kn.factor);
                    p[l] = p[0];
                    out[l] = scratch_out;
                }
                pp[l] = &p[l];
            }
            quad_core(vv, &kn, pp, out, n);
        }
    }
    fw_set_out_channels(m, FW_LAD_OUT, nch);
}

const FwModuleClass fw_ladder_class = {
    "LADDER", FW_LAD_NUM_IN, FW_LAD_NUM_OUT, FW_LAD_NUM_PARAMS, k_in, k_out, k_params, ladder_reset, ladder_process,
    NULL, FW_MODF_POLY | FW_MODF_VOICE, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_ladder_init(FwLadder* f, const char* label, float sample_rate, uint32_t seed) {
    f->force_factor = 0;
    f->force_scalar = 0;
    fw_analog_seed_voices(&f->v[0].analog, sizeof f->v[0], FW_MAX_CHANNELS, seed);
    fw_module_init(&f->m, &fw_ladder_class, label, sample_rate);
    fw_module_poly_out(&f->m, FW_LAD_OUT, f->poly[FW_LAD_OUT]);
}
