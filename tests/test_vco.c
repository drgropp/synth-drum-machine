#include <math.h>
#include <stdlib.h>

#include "dsp/dsp_math.h"
#include "dsp/vco.h"
#include "test.h"
#include "test_util.h"

#define SR 48000

static void make_vco(FwVco* v, TestSrc* pitch, float volts) {
    fw_vco_init(v, NULL, (float)SR, 42);
    fw_param_set_value(&v->m.params[FW_VCO_P_DRIFT], 0.0f);
    fw_param_snap(&v->m.params[FW_VCO_P_DRIFT]);
    tsrc_fill(pitch, volts);
    v->m.in[FW_VCO_IN_PITCH] = pitch->buf;
}

static double measured_hz(FwVco* v, int out) {
    float* y = (float*)malloc(sizeof(float) * SR * 2);
    tu_render(&v->m, out, y, SR * 2, NULL, NULL);
    // Crossings over 2 s, skip the first one (phase start).
    int c = tu_rising_crossings(y, SR * 2);
    free(y);
    return c / 2.0;
}

void test_vco_pitch(void) {
    FwVco v;
    TestSrc p;
    make_vco(&v, &p, 0.0f);
    CHECK_NEAR(measured_hz(&v, FW_VCO_OUT_SINE), 261.63, 1.0);

    make_vco(&v, &p, 1.0f);
    CHECK_NEAR(measured_hz(&v, FW_VCO_OUT_SINE), 523.25, 1.0);

    make_vco(&v, &p, -2.0f);
    CHECK_NEAR(measured_hz(&v, FW_VCO_OUT_SINE), 65.41, 1.0);

    // A4 = 0.75 V
    make_vco(&v, &p, 0.75f);
    CHECK_NEAR(measured_hz(&v, FW_VCO_OUT_SINE), 440.0, 1.0);

    // Coarse +12 st == +1 V
    make_vco(&v, &p, 0.0f);
    fw_param_set_value(&v.m.params[FW_VCO_P_COARSE], 12.0f);
    fw_param_snap(&v.m.params[FW_VCO_P_COARSE]);
    CHECK_NEAR(measured_hz(&v, FW_VCO_OUT_SINE), 523.25, 1.0);

    // Fine +100 ct == one semitone up from A4
    make_vco(&v, &p, 0.75f);
    fw_param_set_value(&v.m.params[FW_VCO_P_FINE], 100.0f);
    fw_param_snap(&v.m.params[FW_VCO_P_FINE]);
    CHECK_NEAR(measured_hz(&v, FW_VCO_OUT_SINE), 466.16, 1.0);
}

void test_vco_levels_and_shapes(void) {
    FwVco v;
    TestSrc p;
    const int n = SR / 2;
    float* y = (float*)malloc(sizeof(float) * n);
    const int outs[4] = {FW_VCO_OUT_SAW, FW_VCO_OUT_PULSE, FW_VCO_OUT_TRI, FW_VCO_OUT_SINE};
    for (int i = 0; i < 4; ++i) {
        make_vco(&v, &p, -1.0f); // 130.8 Hz
        tu_render(&v.m, outs[i], y, n, NULL, NULL);
        CHECK(tu_all_finite(y, n));
        CHECK(tu_peak(y, n) > 4.7f);
        CHECK(tu_peak(y, n) < 5.6f);         // +/-5 V, small BLEP overshoot allowed
        CHECK_NEAR(tu_mean(y, n), 0.0, 0.1); // symmetric shapes have no DC
    }
    // Triangle RMS = 5/sqrt(3), sine RMS = 5/sqrt(2)
    make_vco(&v, &p, -1.0f);
    tu_render(&v.m, FW_VCO_OUT_TRI, y, n, NULL, NULL);
    CHECK_NEAR(tu_rms(y, n), 5.0 / sqrt(3.0), 0.05);
    make_vco(&v, &p, -1.0f);
    tu_render(&v.m, FW_VCO_OUT_SINE, y, n, NULL, NULL);
    CHECK_NEAR(tu_rms(y, n), 5.0 / sqrt(2.0), 0.02);

    // Pulse width: 25% duty -> mean = 5 * (2 * 0.25 - 1) = -2.5 V
    make_vco(&v, &p, -1.0f);
    fw_param_set_value(&v.m.params[FW_VCO_P_PW], 0.25f);
    fw_param_snap(&v.m.params[FW_VCO_P_PW]);
    tu_render(&v.m, FW_VCO_OUT_PULSE, y, n, NULL, NULL);
    CHECK_NEAR(tu_mean(y, n), -2.5, 0.1);

    // PWM input moves the width: +5 V at full depth -> 0.5 + 0.45 = 95%
    make_vco(&v, &p, -1.0f);
    TestSrc pwm;
    tsrc_fill(&pwm, 5.0f);
    v.m.in[FW_VCO_IN_PWM] = pwm.buf;
    fw_param_set_value(&v.m.params[FW_VCO_P_PWM], 1.0f);
    fw_param_snap(&v.m.params[FW_VCO_P_PWM]);
    tu_render(&v.m, FW_VCO_OUT_PULSE, y, n, NULL, NULL);
    CHECK_NEAR(tu_mean(y, n), 5.0 * (2 * 0.95 - 1), 0.15);
    free(y);
}

// Alias power: sum of squared DFT magnitudes at the folded frequencies of
// harmonics above Nyquist (skipping any that land near a true harmonic).
static double alias_power(const float* y, int n, double f0, int kmax) {
    double p = 0.0;
    for (int k = 1; k <= kmax; ++k) {
        double f = k * f0;
        if (f < SR / 2.0) continue;
        double fa = fmod(f, (double)SR);
        if (fa > SR / 2.0) fa = SR - fa;
        double nearest = round(fa / f0) * f0;
        if (fabs(fa - nearest) < 60.0 || fa < 60.0) continue;
        double m = tu_dft_mag(y, n, fa, SR);
        p += m * m;
    }
    return p;
}

void test_vco_antialiasing(void) {
    const int n = 8192;
    const double f0 = 2349.32; // D7: harmonics fold back quickly
    float* blep = (float*)malloc(sizeof(float) * n);
    float* naive = (float*)malloc(sizeof(float) * n);

    FwVco v;
    TestSrc p;
    const int outs[3] = {FW_VCO_OUT_SAW, FW_VCO_OUT_PULSE, FW_VCO_OUT_TRI};
    for (int w = 0; w < 3; ++w) {
        make_vco(&v, &p, (float)log2(f0 / FW_C4_HZ));
        v.phase = 0.0;
        tu_render(&v.m, outs[w], blep, n, NULL, NULL);
        double ph = 0.0, dt = f0 / SR;
        for (int i = 0; i < n; ++i) {
            float t = (float)ph;
            if (w == 0) naive[i] = 5.0f * (2.0f * t - 1.0f);
            else if (w == 1) naive[i] = t < 0.5f ? 5.0f : -5.0f;
            else naive[i] = 5.0f * (t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t);
            ph += dt;
            if (ph >= 1.0) ph -= 1.0;
        }
        double a_blep = alias_power(blep, n, f0, 60);
        double a_naive = alias_power(naive, n, f0, 60);
        double improvement_db = 10.0 * log10(a_naive / a_blep);
        printf("    %s alias reduction vs naive: %.1f dB\n", w == 0 ? "saw" : (w == 1 ? "pulse" : "tri"),
               improvement_db);
        CHECK(improvement_db > (w == 2 ? 10.0 : 8.0));
        // The fundamental is intact.
        double fund_b = tu_dft_mag(blep, n, f0, SR), fund_n = tu_dft_mag(naive, n, f0, SR);
        CHECK_NEAR(fund_b / fund_n, 1.0, 0.05);
    }
    free(blep);
    free(naive);
}

void test_vco_extremes(void) {
    FwVco v;
    TestSrc p, fm;
    const int n = SR / 4;
    float* y = (float*)malloc(sizeof(float) * n);
    const float pitches[3] = {-10.0f, 6.5f, 12.0f};
    for (int i = 0; i < 3; ++i) {
        make_vco(&v, &p, pitches[i]);
        tsrc_fill(&fm, 10.0f);
        v.m.in[FW_VCO_IN_FM] = fm.buf;
        fw_param_set_value(&v.m.params[FW_VCO_P_FM], 1.0f);
        for (int o = 0; o < FW_VCO_NUM_OUT; ++o) {
            tu_render(&v.m, o, y, n, NULL, NULL);
            CHECK(tu_all_finite(y, n));
            CHECK(tu_peak(y, n) < 8.0f);
        }
    }
    free(y);
}

void test_vco_drift(void) {
    // With drift on, pitch wanders by at most the set cents.
    FwVco v;
    TestSrc p;
    fw_vco_init(&v, NULL, (float)SR, 7);
    tsrc_fill(&p, 0.0f);
    v.m.in[FW_VCO_IN_PITCH] = p.buf;
    fw_param_set_value(&v.m.params[FW_VCO_P_DRIFT], 10.0f);
    fw_param_snap(&v.m.params[FW_VCO_P_DRIFT]);
    const int n = SR * 4;
    float* y = (float*)malloc(sizeof(float) * n);
    tu_render(&v.m, FW_VCO_OUT_SINE, y, n, NULL, NULL);
    double hz = tu_rising_crossings(y, n) / 4.0;
    double cents = 1200.0 * log2(hz / 261.6256);
    CHECK(fabs(cents) <= 10.5);
    free(y);
}
