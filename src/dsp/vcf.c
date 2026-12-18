#include "dsp/vcf.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"

#define K_MAX 2.0f   // res 0: Q = 0.5
#define K_MIN 0.02f  // res 1: Q = 50, rings for a long time but never blows up

#define DRIVE_GAIN 15.0f  // DRIVE 1: the input x16 into the saturator ...
#define SAT_V 0.12f       // ... whose knee sits at 1 / SAT_V = 8.3 V (at DRIVE 0+)
#define RES_COMP 0.15f    // damping widens with the band-pass level (per volt)
#define FADE_MS 10.0f
#define BLEND_DRIVE 0.1f  // from DRIVE 0 to this, the saturation blends in

// ANALOG at full (dsp/analog.h). Fixed parts, linear in the knob:
#define AN_CUT_CT 360.0f  // cutoff offset (+/-3.6 semitones: every filter its own)
#define AN_RES 0.2f       // damping offset (+/-20%)
// ... and by fw_analog_curve:
#define AN_WANDER_CT 150.0f // cutoff wander, peak
#define AN_NOTE_CT 400.0f   // per-note brightness, +/-

static const FwPortDesc k_in[FW_VCF_NUM_IN] = {
    {"in", FW_PORT_AUDIO, 0.0f, 0},
    {"cv", FW_PORT_CV, 0.0f, 0},
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"mod", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_VCF_NUM_OUT] = {
    {"lp", FW_PORT_AUDIO, 0.0f, 0},
    {"bp", FW_PORT_AUDIO, 0.0f, 0},
    {"hp", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_VCF_NUM_PARAMS] = {
    {"CUTOFF", "Hz", 20.0f, 20000.0f, 1000.0f, FW_CURVE_EXP, 15.0f},
    {"RES", "%", 0.0f, 1.0f, 0.2f, FW_CURVE_LINEAR, 15.0f},
    {"CV AMT", "oct/V", -1.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"KEYTRK", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"MOD AMT", "oct/V", -1.0f, 1.0f, 0.3f, FW_CURVE_LINEAR, 15.0f},
    {"DRIVE", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    FW_ANALOG_PARAM,
};

float fw_vcf_damping(float res) {
    res = fw_clampf(res, 0.0f, 1.0f);
    // Perceptually even: most of the knob travel is in the musical low-Q range.
    return K_MIN + (K_MAX - K_MIN) * (1.0f - res) * (1.0f - res);
}

static void voice_reset(FwVcfVoice* f) {
    f->ic1eq = f->ic2eq = 0.0f;
    f->d1 = f->d2 = 0.0f;
    f->fade = 0.0f;
    f->driving = 0;
    f->an_drift_from = 0.0f;
}

static void vcf_reset(FwModule* m) {
    FwVcf* f = (FwVcf*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&f->v[c]);
    f->n_ch = 1;
}

static inline float sat(float v) { return v * fw_rsqrt1p(v * v); }

// The driven filter for one base-rate sample: x in volts, g at the base
// rate's cutoff (prewarped at the oversampled rate here), out lp / bp / hp.
static void driven(FwVcfVoice* f, int force_1x, float x, float fc, float k, float drive, float sr, float* o) {
    const int factor = force_1x ? 1 : f->os_in.factor;
    const float rate = sr * (float)factor;
    const float g = fw_tan_pi(fw_minf(fc / rate, 0.49f));
    const float gd = 1.0f + DRIVE_GAIN * drive * drive;
    const float blend = fw_minf(drive * (1.0f / BLEND_DRIVE), 1.0f);
    const float pre = SAT_V * gd, post = 1.0f / (SAT_V * sqrtf(gd)); // half the drive made up: louder, grittier
    float up[FW_OS_MAX_FACTOR], lp[FW_OS_MAX_FACTOR], bp[FW_OS_MAX_FACTOR], hp[FW_OS_MAX_FACTOR];
    if (factor > 1) fw_osn_up(&f->os_in, x, up);
    else up[0] = x;
    float ic1 = f->d1, ic2 = f->d2;
    const float in_trim = sqrtf(k * 0.5f);
    for (int j = 0; j < factor; ++j) {
        const float u = up[j] + blend * (sat(up[j] * pre) * post - up[j]);
        const float kk = k / fw_rsqrt1p((ic1 * RES_COMP) * (ic1 * RES_COMP)); // resonance compression
        const float a1 = 1.0f / (1.0f + g * (g + kk));
        const float a2 = g * a1, a3 = g * a2;
        const float v0 = u * in_trim;
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        lp[j] = v2;
        bp[j] = v1;
        hp[j] = v0 - kk * v1 - v2;
    }
    if (!isfinite(ic1) || !isfinite(ic2)) ic1 = ic2 = 0.0f;
    f->d1 = ic1;
    f->d2 = ic2;
    if (factor == 1) {
        o[0] = lp[0], o[1] = bp[0], o[2] = hp[0];
        return;
    }
    o[0] = fw_osn_down(&f->os_lp, lp);
    o[1] = fw_osn_down(&f->os_bp, bp);
    o[2] = fw_osn_down(&f->os_hp, hp);
}

static void start_driving(FwVcfVoice* f) {
    const int factor = fw_quality_os_factor(fw_quality());
    fw_osn_init(&f->os_in, factor);
    fw_osn_init(&f->os_lp, factor);
    fw_osn_init(&f->os_bp, factor);
    fw_osn_init(&f->os_hp, factor);
    f->d1 = f->d2 = 0.0f;
    f->driving = 1;
}

typedef struct {
    float cutoff[FW_BLOCK], res[FW_BLOCK], cv_amt[FW_BLOCK], keytrk[FW_BLOCK], mod_amt[FW_BLOCK], drive[FW_BLOCK];
    float an, an_curve, an_note;
    int on;
} Knobs;

static void voice_run(FwVcf* vf, FwVcfVoice* f, const Knobs* kn, const float* in, const float* cv, const float* pitch,
                      const float* mod, float* lp, float* bp, float* hp, int n);

static void vcf_process(FwModule* m, int n) {
    FwVcf* vf = (FwVcf*)m;
    Knobs kn;
    // ANALOG (skipped at 0).
    kn.an = m->params[FW_VCF_P_ANALOG].value;
    fw_param_advance(&m->params[FW_VCF_P_ANALOG], n);
    kn.an_curve = fw_analog_curve(kn.an);
    kn.an_note = kn.an_curve * AN_NOTE_CT;
    // DRIVE: the driven filter runs while DRIVE > 0 or the crossfade is on.
    // It follows the knob's target: back to the clean filter 10 ms after
    // DRIVE is set to 0 (the smoothed value may take longer to land).
    FwParam* pdrive = &m->params[FW_VCF_P_DRIVE];
    kn.on = fw_param_target_value(pdrive) > 0.0f;
    for (int s = 0; s < n; ++s) {
        kn.cutoff[s] = fw_param_next(&m->params[FW_VCF_P_CUTOFF]);
        kn.res[s] = fw_param_next(&m->params[FW_VCF_P_RES]);
        kn.cv_amt[s] = fw_param_next(&m->params[FW_VCF_P_CV_AMT]);
        kn.keytrk[s] = fw_param_next(&m->params[FW_VCF_P_KEYTRACK]);
        kn.mod_amt[s] = fw_param_next(&m->params[FW_VCF_P_MOD_AMT]);
        kn.drive[s] = fw_param_next(pdrive);
    }
    const int nch = fw_poly_channels(m);
    for (int c = vf->n_ch; c < nch; ++c) voice_reset(&vf->v[c]);
    vf->n_ch = nch;
    for (int c = 0; c < nch; ++c) {
        if (nch > 1 && ((m->skip >> c) & 1u)) { // voice skipping (dsp/module.h): left as it is, 0 V out
            for (int j = 0; j < FW_VCF_NUM_OUT; ++j) memset(fw_out_c(m, j, c), 0, sizeof(float) * (size_t)n);
            continue;
        }
        voice_run(vf, &vf->v[c], &kn, fw_in_c(m, FW_VCF_IN_AUDIO, c), fw_in_c(m, FW_VCF_IN_CV, c), fw_in_c(m, FW_VCF_IN_PITCH, c),
                  fw_in_c(m, FW_VCF_IN_MOD, c), fw_out_c(m, FW_VCF_OUT_LP, c), fw_out_c(m, FW_VCF_OUT_BP, c),
                  fw_out_c(m, FW_VCF_OUT_HP, c), n);
    }
    for (int j = 0; j < FW_VCF_NUM_OUT; ++j) fw_set_out_channels(m, j, nch);
}

static void voice_run(FwVcf* vf, FwVcfVoice* f, const Knobs* kn, const float* in, const float* cv, const float* pitch,
                      const float* mod, float* lp, float* bp, float* hp, int n) {
    const float sr = vf->m.sample_rate;
    const float max_fc = 0.45f * sr;
    float ic1 = f->ic1eq, ic2 = f->ic2eq;
    const float an = kn->an, an_curve = kn->an_curve, an_note = kn->an_note;
    const int on = kn->on;
    const float ad0 = f->an_drift_from; // wander, cents
    const float ad1 = an > 0.0f ? fw_analog_wander(&f->analog, an, (float)n / sr) * an_curve * AN_WANDER_CT : 0.0f;
    f->an_drift_from = ad1;
    if (on && !f->driving) start_driving(f);
    if (f->driving) {
        const int factor = fw_quality_os_factor(fw_quality());
        fw_osn_set_factor(&f->os_in, factor);
        fw_osn_set_factor(&f->os_lp, factor);
        fw_osn_set_factor(&f->os_bp, factor);
        fw_osn_set_factor(&f->os_hp, factor);
    }
    const float fade_step = 1.0f / (FADE_MS * 0.001f * sr);

    for (int s = 0; s < n; ++s) {
        const float cutoff = kn->cutoff[s];
        const float res = kn->res[s];
        const float cv_amt = kn->cv_amt[s];
        const float keytrk = kn->keytrk[s];
        const float mod_amt = kn->mod_amt[s];

        float oct = cv[s] * cv_amt + pitch[s] * keytrk + mod[s] * mod_amt;
        oct = fw_clampf(oct, -12.0f, 12.0f);
        float k_an = 1.0f;
        if (an > 0.0f) {
            const float ad = ad0 + (ad1 - ad0) * (float)(s + 1) / (float)n;
            fw_analog_watch_pitch(&f->analog, pitch[s]); // a new note: a new brightness
            fw_analog_watch_env(&f->analog, cv[s]);
            oct += (an * AN_CUT_CT * f->analog.tol[0] + ad + an_note * f->analog.note) * (1.0f / 1200.0f);
            k_an = 1.0f + an * AN_RES * f->analog.tol[1];
        }
        const float fc = fw_clampf(cutoff * fw_exp2f(oct), 5.0f, max_fc);

        const float g = fw_tan_pi(fc / sr);
        float k = fw_vcf_damping(res);
        if (an > 0.0f) k *= k_an;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        // Resonance gain compensation: the LP peak grows like 1/k, so trim the
        // input by sqrt(k/2) (0 dB at res 0). Keeps loudness musical.
        const float v0 = in[s] * sqrtf(k * 0.5f);

        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;

        lp[s] = v2;
        bp[s] = v1;
        hp[s] = v0 - k * v1 - v2;

        if (f->driving) {
            const float drive = kn->drive[s];
            float o[3];
            driven(f, vf->force_1x, in[s], fc, k, drive, sr, o);
            f->fade = on ? fw_minf(f->fade + fade_step, 1.0f) : fw_maxf(f->fade - fade_step, 0.0f);
            const float w = f->fade;
            lp[s] += w * (o[0] - lp[s]);
            bp[s] += w * (o[1] - bp[s]);
            hp[s] += w * (o[2] - hp[s]);
            if (w == 0.0f && !on) f->driving = 0;
        }
    }
    // Flush tiny states to zero (no denormals when the input goes silent).
    if (fabsf(ic1) < 1e-20f) ic1 = 0.0f;
    if (fabsf(ic2) < 1e-20f) ic2 = 0.0f;
    f->ic1eq = ic1;
    f->ic2eq = ic2;
}

const FwModuleClass fw_vcf_class = {
    "VCF", FW_VCF_NUM_IN, FW_VCF_NUM_OUT, FW_VCF_NUM_PARAMS, k_in, k_out, k_params, vcf_reset, vcf_process, NULL, FW_MODF_POLY | FW_MODF_VOICE, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_vcf_init(FwVcf* f, const char* label, float sample_rate) {
    fw_vcf_seed(f, 0);
    f->force_1x = 0;
    fw_module_init(&f->m, &fw_vcf_class, label, sample_rate);
    for (int j = 0; j < FW_VCF_NUM_OUT; ++j) fw_module_poly_out(&f->m, j, f->poly[j]);
}

void fw_vcf_seed(FwVcf* f, uint32_t seed) { fw_analog_seed_voices(&f->v[0].analog, sizeof f->v[0], FW_MAX_CHANNELS, seed); }
