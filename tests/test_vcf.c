#include <math.h>
#include <stdlib.h>

#include "dsp/rng.h"
#include "dsp/vcf.h"
#include "test.h"
#include "test_util.h"

#define SR 48000

static void make_vcf(FwVcf* f, float cutoff, float res) {
    fw_vcf_init(f, NULL, (float)SR);
    fw_param_set_value(&f->m.params[FW_VCF_P_CUTOFF], cutoff);
    fw_param_set_value(&f->m.params[FW_VCF_P_RES], res);
    fw_param_snap(&f->m.params[FW_VCF_P_CUTOFF]);
    fw_param_snap(&f->m.params[FW_VCF_P_RES]);
}

static double gain_at(float cutoff, float res, double hz) {
    FwVcf f;
    make_vcf(&f, cutoff, res);
    return tu_sine_gain(&f.m, FW_VCF_IN_AUDIO, FW_VCF_OUT_LP, hz, 5.0f);
}

void test_vcf_response(void) {
    // Res 0 is a Q = 0.5 two-pole: unity passband, -6 dB at cutoff,
    // about -24.6 dB two octaves up, -12 dB/oct beyond.
    CHECK_NEAR(gain_at(2000.0f, 0.0f, 100.0), 1.0, 0.01);
    CHECK_NEAR(gain_at(2000.0f, 0.0f, 2000.0), 0.5, 0.02);
    CHECK_NEAR(20.0 * log10(gain_at(1000.0f, 0.0f, 4000.0)), -24.6, 1.0);
    double g8 = gain_at(1000.0f, 0.0f, 8000.0), g16 = gain_at(1000.0f, 0.0f, 16000.0);
    CHECK(20.0 * log10(g8 / g16) > 10.0);
}

void test_vcf_resonance(void) {
    // Resonance makes a peak at cutoff that rises with the knob.
    double g_lo = gain_at(1000.0f, 0.3f, 1000.0);
    double g_hi = gain_at(1000.0f, 0.9f, 1000.0);
    double pass_hi = gain_at(1000.0f, 0.9f, 100.0);
    CHECK(g_hi > g_lo * 2.0);
    CHECK(g_hi > pass_hi * 3.0); // a real peak above the passband
    CHECK(fw_vcf_damping(0.0f) > fw_vcf_damping(0.5f));
    CHECK(fw_vcf_damping(1.0f) > 0.0f); // never fully lossless
}

void test_vcf_cutoff_cv(void) {
    // +1 V on the CV input at CV AMT 1 doubles the cutoff (1 V/oct).
    FwVcf f;
    make_vcf(&f, 1000.0f, 0.0f);
    TestSrc cv;
    tsrc_fill(&cv, 1.0f);
    f.m.in[FW_VCF_IN_CV] = cv.buf;
    fw_param_set_value(&f.m.params[FW_VCF_P_CV_AMT], 1.0f);
    fw_param_snap(&f.m.params[FW_VCF_P_CV_AMT]);
    double g = tu_sine_gain(&f.m, FW_VCF_IN_AUDIO, FW_VCF_OUT_LP, 2000.0, 5.0f);
    CHECK_NEAR(g, 0.5, 0.02); // -6 dB at the new cutoff

    // Keytracking: pitch +1 V at KEYTRK 100% also doubles it.
    make_vcf(&f, 1000.0f, 0.0f);
    TestSrc pitch;
    tsrc_fill(&pitch, 1.0f);
    f.m.in[FW_VCF_IN_PITCH] = pitch.buf;
    fw_param_set_value(&f.m.params[FW_VCF_P_KEYTRACK], 1.0f);
    fw_param_snap(&f.m.params[FW_VCF_P_KEYTRACK]);
    g = tu_sine_gain(&f.m, FW_VCF_IN_AUDIO, FW_VCF_OUT_LP, 2000.0, 5.0f);
    CHECK_NEAR(g, 0.5, 0.02);
}

typedef struct {
    TestSrc in, cv;
    FwRng rng;
    int t;
} Torture;

static void torture_block(void* user, int off) {
    (void)off;
    Torture* t = (Torture*)user;
    for (int i = 0; i < FW_BLOCK; ++i, ++t->t) {
        t->in.buf[i] = 5.0f * fw_rng_bipolar(&t->rng);
        // Audio-rate square wave sweeping the cutoff across 20 octaves.
        t->cv.buf[i] = ((t->t / 7) & 1) ? 10.0f : -10.0f;
    }
}

void test_vcf_stability(void) {
    // Max resonance, cutoff slammed between extremes at audio rate, noise in:
    // must stay finite and bounded.
    FwVcf f;
    make_vcf(&f, 1000.0f, 1.0f);
    Torture t = {{{0}}, {{0}}, {0}, 0};
    fw_rng_seed(&t.rng, 99);
    f.m.in[FW_VCF_IN_AUDIO] = t.in.buf;
    f.m.in[FW_VCF_IN_CV] = t.cv.buf;
    fw_param_set_value(&f.m.params[FW_VCF_P_CV_AMT], 1.0f);
    fw_param_snap(&f.m.params[FW_VCF_P_CV_AMT]);
    const int n = SR * 2;
    float* y = (float*)malloc(sizeof(float) * n);
    for (int o = 0; o < FW_VCF_NUM_OUT; ++o) {
        tu_render(&f.m, o, y, n, torture_block, &t);
        CHECK(tu_all_finite(y, n));
        CHECK(tu_peak(y, n) < 200.0f);
    }
    // And when the input stops, it rings down to silence.
    tsrc_fill(&t.in, 0.0f);
    tsrc_fill(&t.cv, 0.0f);
    fw_param_set_value(&f.m.params[FW_VCF_P_RES], 0.5f);
    tu_render(&f.m, FW_VCF_OUT_LP, y, n, NULL, NULL);
    CHECK(tu_peak(y + n - 4800, 4800) < 1e-4f);
    free(y);
}
