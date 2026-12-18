#include "dsp/vca.h"

#include <math.h>

#include "dsp/dsp_math.h"

#define EXP_K 6.0f // exponential curve: ~52 dB of range across the CV

static const FwPortDesc k_in[FW_VCA_NUM_IN] = {
    {"in", FW_PORT_AUDIO, 0.0f, 0},
    {"cv", FW_PORT_CV, 0.0f, 0},
    {"vel", FW_PORT_CV, 10.0f, 0}, // unpatched: full velocity
};
static const FwPortDesc k_out[FW_VCA_NUM_OUT] = {
    {"out", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_VCA_NUM_PARAMS] = {
    {"GAIN", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"RESP", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 15.0f},
    {"VEL AMT", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 15.0f},
    FW_ANALOG_PARAM,
};

#define AN_GAIN 0.122f // +/-1 dB at full ANALOG (and the headroom: fw_analog_headroom)

float fw_vca_velocity(float v, float amount) {
    v = fw_clampf(v, 0.0f, 1.0f);
    return 1.0f - amount + amount * v * v;
}

static void voice_reset(FwVcaVoice* v) {
    v->vel_now = 1.0f;
    fw_sat_init(&v->sat);
}

static void vca_reset(FwModule* m) {
    FwVca* v = (FwVca*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&v->v[c]);
    v->n_ch = 1;
}

float fw_vca_curve(float x, float response) {
    x = fw_clampf(x, 0.0f, 1.0f);
    static const float k_norm = 1.0f / 402.428793f; // 1 / (e^6 - 1)
    const float ex = (fw_expf(EXP_K * x) - 1.0f) * k_norm;
    return x + (ex - x) * response;
}

// The GAIN knob sits at exactly 0 for this whole sub-block.
static int gain_closed(const FwModule* m) {
    const FwParam* p = &m->params[FW_VCA_P_GAIN];
    return p->value == 0.0f && p->pos == fw_param_get_norm(p);
}

// Voice skipping (dsp/module.h): with GAIN at 0 and the cv at exactly 0 V,
// the gain curve is exactly 0 (fw_vca_curve(0, r) == 0) and the output is
// 0 whatever the audio input.
static uint16_t vca_deaf(const FwModule* m, int i, int n, const FwPeek* pk) {
    (void)n;
    if (i != FW_VCA_IN_AUDIO || !gain_closed(m)) return 0;
    return pk->in_quiet(pk, FW_VCA_IN_CV);
}

static void vca_process(FwModule* m, int n) {
    FwVca* vc = (FwVca*)m;
    float gain[FW_BLOCK], resp[FW_BLOCK], amt[FW_BLOCK];
    for (int s = 0; s < n; ++s) {
        gain[s] = fw_param_next(&m->params[FW_VCA_P_GAIN]);
        resp[s] = fw_param_next(&m->params[FW_VCA_P_RESPONSE]);
        amt[s] = fw_param_next(&m->params[FW_VCA_P_VEL_AMT]);
    }
    const float an = m->params[FW_VCA_P_ANALOG].value;
    fw_param_advance(&m->params[FW_VCA_P_ANALOG], n);
    const float headroom = fw_analog_headroom(FW_VCA_HEADROOM_V, an);
    const int nch = fw_poly_channels(m);
    for (int c = vc->n_ch; c < nch; ++c) voice_reset(&vc->v[c]);
    vc->n_ch = nch;
    // Poly: a closed channel (GAIN and cv exactly 0) is 0 V out, as the
    // full arithmetic gives, without it; once its saturator has nothing
    // left in it, that is skipped too (voice skipping, dsp/module.h).
    const int closed_ok = nch > 1 && gain_closed(m);
    uint16_t closed = 0;
    for (int c = 0; c < nch; ++c) {
        FwVcaVoice* v = &vc->v[c];
        const float* in = fw_in_c(m, FW_VCA_IN_AUDIO, c);
        const float* cv = fw_in_c(m, FW_VCA_IN_CV, c);
        const float* vel = fw_in_c(m, FW_VCA_IN_VEL, c);
        float* out = fw_out_c(m, FW_VCA_OUT_AUDIO, c);
        if (closed_ok && fw_block_is_zero(cv, n)) {
            for (int s = 0; s < n; ++s) {
                const float target = vel[s] * 0.1f;
                v->vel_now += (target - v->vel_now) * vc->vel_coeff;
                out[s] = 0.0f;
            }
            closed |= (uint16_t)(1u << c);
            continue;
        }
        for (int s = 0; s < n; ++s) {
            const float target = vel[s] * 0.1f;
            v->vel_now += (target - v->vel_now) * vc->vel_coeff;
            out[s] = in[s] * fw_vca_curve(gain[s] + cv[s] * 0.1f, resp[s]) * fw_vca_velocity(v->vel_now, amt[s]);
        }
        // ANALOG (skipped at 0).
        if (an > 0.0f) {
            const float g = 1.0f + an * AN_GAIN * v->analog.tol[0];
            for (int s = 0; s < n; ++s) out[s] *= g;
        }
    }
    if (nch == 1) {
        fw_sat_block(&vc->v[0].sat, m->out[FW_VCA_OUT_AUDIO], n, an, headroom, m->sample_rate);
    } else {
        FwSat* sats[FW_MAX_CHANNELS];
        float* outs[FW_MAX_CHANNELS];
        int k = 0;
        for (int c = 0; c < nch; ++c) {
            if (((closed >> c) & 1u) && fw_sat_idle(&vc->v[c].sat, an)) continue; // 0 in, 0 out, nothing moves
            sats[k] = &vc->v[c].sat, outs[k++] = fw_out_c(m, FW_VCA_OUT_AUDIO, c);
        }
        if (k) fw_sat_block_poly(sats, outs, k, n, an, headroom, m->sample_rate);
    }
    fw_set_out_channels(m, FW_VCA_OUT_AUDIO, nch);
}

const FwModuleClass fw_vca_class = {
    "VCA", FW_VCA_NUM_IN, FW_VCA_NUM_OUT, FW_VCA_NUM_PARAMS, k_in, k_out, k_params, vca_reset, vca_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL, NULL, vca_deaf,
};

void fw_vca_init(FwVca* v, const char* label, float sample_rate) {
    v->vel_coeff = fw_onepole_coeff(0.5f, sample_rate);
    fw_vca_seed(v, 0);
    fw_module_init(&v->m, &fw_vca_class, label, sample_rate);
    fw_module_poly_out(&v->m, FW_VCA_OUT_AUDIO, v->poly[FW_VCA_OUT_AUDIO]);
}

void fw_vca_seed(FwVca* v, uint32_t seed) {
    v->seed = seed;
    fw_analog_seed_voices(&v->v[0].analog, sizeof v->v[0], FW_MAX_CHANNELS, seed);
}
