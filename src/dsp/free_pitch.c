#include "dsp/free_pitch.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/tuning_mod.h"

static const FwPortDesc k_in[FW_FP_NUM_IN] = {
    {"cv", FW_PORT_PITCH, 0.0f, 0}, {"mod", FW_PORT_CV, 0.0f, 0},     {"x", FW_PORT_CV, 0.0f, 0},
    {"y", FW_PORT_CV, 0.0f, 0},     {"tuning", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_FP_NUM_OUT] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
};
static const FwParamDesc k_params[FW_FP_NUM_PARAMS] = {
    {"PITCH", "st", -48.0f, 48.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"FINE", "ct", -100.0f, 100.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"MOD AMT", "st", -24.0f, 24.0f, 12.0f, FW_CURVE_LINEAR, 20.0f},
    {"X AMT", "st", -24.0f, 24.0f, 12.0f, FW_CURVE_LINEAR, 20.0f},
    {"Y AMT", "st", -24.0f, 24.0f, 12.0f, FW_CURVE_LINEAR, 20.0f},
    {"GLIDE", "s", 0.0f, 5.0f, 0.0f, FW_CURVE_SQUARE, 20.0f},
    {"CURVE", "%", 0.0f, 1.0f, 1.0f, FW_CURVE_LINEAR, 20.0f},
    {"SNAP", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
};

static void fp_reset(FwModule* m) {
    FwFreePitch* f = (FwFreePitch*)m;
    f->y = 0.0f;
    f->started = 0;
}

static void fp_process(FwModule* m, int n) {
    FwFreePitch* f = (FwFreePitch*)m;
    const FwTuning* tun = fw_tuning_of(m, FW_FP_IN_TUNING);
    const float sr = m->sample_rate;
    const float* cv = m->in[FW_FP_IN_CV];
    const float* mod = m->in[FW_FP_IN_MOD];
    const float* x = m->in[FW_FP_IN_X];
    const float* y = m->in[FW_FP_IN_Y];
    float* out = m->out[FW_FP_OUT_PITCH];
    for (int s = 0; s < n; ++s) {
        const float st = fw_param_next(&m->params[FW_FP_P_PITCH]);
        const float fine = fw_param_next(&m->params[FW_FP_P_FINE]);
        const float am = fw_param_next(&m->params[FW_FP_P_MOD]);
        const float ax = fw_param_next(&m->params[FW_FP_P_X]);
        const float ay = fw_param_next(&m->params[FW_FP_P_Y]);
        const float glide = fw_param_next(&m->params[FW_FP_P_GLIDE]);
        const float curve = fw_param_next(&m->params[FW_FP_P_CURVE]);
        const float snap = fw_param_next(&m->params[FW_FP_P_SNAP]);
        float v = st * (1.0f / 12.0f) + fine * (1.0f / 1200.0f) + cv[s] + mod[s] * am * (1.0f / 120.0f) +
                  x[s] * ax * (1.0f / 60.0f) + y[s] * ay * (1.0f / 60.0f);
        v = fw_clampf(v, -10.0f, 10.0f);
        if (snap > 0.0f) v += snap * (fw_tuning_nearest(tun, v, NULL) - v);
        if (!f->started || glide < 0.0005f) {
            f->y = v;
            f->started = 1;
        } else {
            const float e = v - f->y;
            const float lin = 1.0f / (glide * sr); // one octave per GLIDE seconds
            const float exp_c = 1.0f - expf(-3.0f / (glide * sr)); // ~95% in GLIDE seconds
            const float step_lin = fw_clampf(e, -lin, lin);
            f->y += (1.0f - curve) * step_lin + curve * e * exp_c;
        }
        out[s] = f->y;
    }
}

const FwModuleClass fw_free_pitch_class = {
    "FREE PITCH", FW_FP_NUM_IN, FW_FP_NUM_OUT, FW_FP_NUM_PARAMS, k_in, k_out, k_params, fp_reset, fp_process, NULL, 0,
    NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_free_pitch_init(FwFreePitch* f, const char* label, float sample_rate) {
    fw_module_init(&f->m, &fw_free_pitch_class, label, sample_rate);
}
