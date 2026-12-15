#include "dsp/vco.h"

#include <math.h>

#include "dsp/dsp_math.h"
#include "dsp/polyblep.h"

#define DRIFT_SPEED_HZ 0.35f
#define MAX_DT 0.45f // keep the BLEP kernels from overlapping too much

static const FwPortDesc k_in[FW_VCO_NUM_IN] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"fm", FW_PORT_CV, 0.0f, 0},
    {"pwm", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_VCO_NUM_OUT] = {
    {"saw", FW_PORT_AUDIO, 0.0f, 0},
    {"pulse", FW_PORT_AUDIO, 0.0f, 0},
    {"tri", FW_PORT_AUDIO, 0.0f, 0},
    {"sine", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_VCO_NUM_PARAMS] = {
    {"COARSE", "st", -24.0f, 24.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"FINE", "ct", -100.0f, 100.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"PW", "%", 0.05f, 0.95f, 0.5f, FW_CURVE_LINEAR, 15.0f},
    {"PWM", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"FM", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_SQUARE, 15.0f},
    {"DRIFT", "ct", 0.0f, 20.0f, 3.0f, FW_CURVE_SQUARE, 50.0f},
};

static void vco_reset(FwModule* m) {
    FwVco* v = (FwVco*)m;
    v->phase = fw_rng_unit(&v->rng); // free-running analog oscillators start anywhere
    v->drift_now = 0.0f;
}

static void vco_process(FwModule* m, int n) {
    FwVco* v = (FwVco*)m;
    const float sr = m->sample_rate;
    const float* in_pitch = m->in[FW_VCO_IN_PITCH];
    const float* in_fm = m->in[FW_VCO_IN_FM];
    const float* in_pwm = m->in[FW_VCO_IN_PWM];
    float* o_saw = m->out[FW_VCO_OUT_SAW];
    float* o_pulse = m->out[FW_VCO_OUT_PULSE];
    float* o_tri = m->out[FW_VCO_OUT_TRI];
    float* o_sine = m->out[FW_VCO_OUT_SINE];

    // Drift is slow: evaluate at block ends and interpolate across the block.
    const float drift_start = v->drift_now;
    fw_drift_advance(&v->drift, (float)n / sr, DRIFT_SPEED_HZ);
    const float drift_end = fw_drift_value(&v->drift);
    v->drift_now = drift_end;

    for (int s = 0; s < n; ++s) {
        const float coarse = fw_param_next(&m->params[FW_VCO_P_COARSE]);
        const float fine = fw_param_next(&m->params[FW_VCO_P_FINE]);
        const float pw_knob = fw_param_next(&m->params[FW_VCO_P_PW]);
        const float pwm_amt = fw_param_next(&m->params[FW_VCO_P_PWM]);
        const float fm_amt = fw_param_next(&m->params[FW_VCO_P_FM]);
        const float drift_ct = fw_param_next(&m->params[FW_VCO_P_DRIFT]);

        const float w = (float)(s + 1) / (float)n;
        const float drift = drift_start + (drift_end - drift_start) * w;

        const float volts = in_pitch[s] + coarse * (1.0f / 12.0f) + (fine + drift * drift_ct) * (1.0f / 1200.0f) +
                            in_fm[s] * fm_amt;
        float dt = fw_volts_to_hz(volts) / sr;
        dt = fw_clampf(dt, 0.0f, MAX_DT);

        // PW: knob +/- PWM (5 V of CV sweeps 0.45 at full depth), clamped so
        // both edges stay at least two samples apart.
        float pw = pw_knob + in_pwm[s] * (0.09f * pwm_amt);
        const float pw_guard = fw_minf(2.0f * dt, 0.25f);
        pw = fw_clampf(pw, fw_maxf(0.02f, pw_guard), fw_minf(0.98f, 1.0f - pw_guard));

        const float t = (float)v->phase;

        float saw = 2.0f * t - 1.0f;
        saw -= fw_polyblep(t, dt);

        float pulse = t < pw ? 1.0f : -1.0f;
        pulse += fw_polyblep(t, dt);
        float t2 = t - pw;
        if (t2 < 0.0f) t2 += 1.0f;
        pulse -= fw_polyblep(t2, dt);

        float tri = t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t;
        float t3 = t + 0.5f;
        if (t3 >= 1.0f) t3 -= 1.0f;
        tri += 8.0f * dt * (fw_polyblamp(t, dt) - fw_polyblamp(t3, dt));

        const float sine = fw_sin2pi(t);

        o_saw[s] = saw * FW_AUDIO_V;
        o_pulse[s] = pulse * FW_AUDIO_V;
        o_tri[s] = tri * FW_AUDIO_V;
        o_sine[s] = sine * FW_AUDIO_V;

        v->phase += dt;
        if (v->phase >= 1.0) v->phase -= 1.0;
    }
}

const FwModuleClass fw_vco_class = {
    "VCO", FW_VCO_NUM_IN, FW_VCO_NUM_OUT, FW_VCO_NUM_PARAMS, k_in, k_out, k_params, vco_reset, vco_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_vco_init(FwVco* v, const char* label, float sample_rate, unsigned seed) {
    fw_rng_seed(&v->rng, fw_seed_mix(seed, 1));
    fw_drift_seed(&v->drift, fw_seed_mix(seed, 2));
    fw_module_init(&v->m, &fw_vco_class, label, sample_rate);
}
