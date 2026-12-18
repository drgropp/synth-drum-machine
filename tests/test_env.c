// ADSR, VCA, mixer, noise.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/adsr.h"
#include "dsp/mixer.h"
#include "dsp/noise.h"
#include "dsp/vca.h"
#include "test.h"
#include "test_util.h"

#define SR 48000

static void set_snap(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

static int first_at_or_above(const float* y, int n, float v) {
    for (int i = 0; i < n; ++i)
        if (y[i] >= v) return i;
    return -1;
}

static int first_at_or_below(const float* y, int n, float v) {
    for (int i = 0; i < n; ++i)
        if (y[i] <= v) return i;
    return -1;
}

static float max_step(const float* y, int n) {
    float m = 0.0f;
    for (int i = 1; i < n; ++i) m = fmaxf(m, fabsf(y[i] - y[i - 1]));
    return m;
}

void test_adsr_stages(void) {
    FwAdsr a;
    fw_adsr_init(&a, NULL, (float)SR);
    set_snap(&a.m, FW_ADSR_P_ATTACK, 0.010f);
    set_snap(&a.m, FW_ADSR_P_DECAY, 0.100f);
    set_snap(&a.m, FW_ADSR_P_SUSTAIN, 0.5f);
    set_snap(&a.m, FW_ADSR_P_RELEASE, 0.200f);
    TestSrc gate;
    a.m.in[FW_ADSR_IN_GATE] = gate.buf;

    const int n_on = SR / 2, n_off = SR / 2;
    float* y = (float*)malloc(sizeof(float) * (n_on + n_off));
    tsrc_fill(&gate, 10.0f);
    tu_render(&a.m, FW_ADSR_OUT_ENV, y, n_on, NULL, NULL);
    tsrc_fill(&gate, 0.0f);
    tu_render(&a.m, FW_ADSR_OUT_ENV, y + n_on, n_off, NULL, NULL);

    // Attack reaches the top (10 V) in the set time.
    int t_top = first_at_or_above(y, n_on, 10.0f);
    CHECK_NEAR(t_top, 0.010 * SR, 0.010 * SR * 0.1);
    // Decay settles at sustain (5 V) in about the decay time.
    int t_sus = first_at_or_below(y + t_top, n_on - t_top, 5.0f);
    CHECK_NEAR(t_sus, 0.100 * SR, 0.100 * SR * 0.15);
    CHECK_NEAR(y[n_on - 1], 5.0, 1e-4);
    // Release reaches (near) zero in the release time and then sits at 0.
    int t_rel = first_at_or_below(y + n_on, n_off, 0.0f);
    CHECK_NEAR(t_rel, 0.200 * SR, 0.200 * SR * 0.15);
    CHECK(y[n_on + n_off - 1] == 0.0f);
    CHECK(a.v[0].stage == FW_ENV_IDLE);
    // Range 0..10 V, and no clicks: the biggest step is the fast attack's.
    float lo = 0, hi = 0;
    for (int i = 0; i < n_on + n_off; ++i) {
        lo = fminf(lo, y[i]);
        hi = fmaxf(hi, y[i]);
    }
    CHECK(lo >= 0.0f && hi <= 10.0f);
    CHECK(max_step(y, n_on + n_off) < 0.05f);
    free(y);
}

void test_adsr_retrigger(void) {
    FwAdsr a;
    fw_adsr_init(&a, NULL, (float)SR);
    set_snap(&a.m, FW_ADSR_P_ATTACK, 0.005f);
    set_snap(&a.m, FW_ADSR_P_DECAY, 0.05f);
    set_snap(&a.m, FW_ADSR_P_SUSTAIN, 0.3f);
    set_snap(&a.m, FW_ADSR_P_RELEASE, 0.5f);
    TestSrc gate, trig;
    tsrc_fill(&trig, 0.0f);
    a.m.in[FW_ADSR_IN_GATE] = gate.buf;
    a.m.in[FW_ADSR_IN_TRIG] = trig.buf;
    const int n = SR / 4;
    float* y = (float*)malloc(sizeof(float) * n * 3);

    tsrc_fill(&gate, 10.0f);
    tu_render(&a.m, 0, y, n, NULL, NULL);
    tsrc_fill(&gate, 0.0f);
    tu_render(&a.m, 0, y + n, n / 10, NULL, NULL); // partway into release
    float level_before = y[n + n / 10 - 1];
    CHECK(level_before > 0.5f && level_before < 3.0f);
    // New gate mid-release: attack restarts from the current level, no jump.
    tsrc_fill(&gate, 10.0f);
    tu_render(&a.m, 0, y + n + n / 10, n, NULL, NULL);
    CHECK(fabsf(y[n + n / 10] - level_before) < 0.2f);
    CHECK(first_at_or_above(y + n + n / 10, n, 10.0f) >= 0);

    // Trigger while the gate is held: back to the top from sustain.
    float* z = y + 2 * n;
    CHECK_NEAR(y[n + n / 10 + n - 1], 3.0, 0.01);
    trig.buf[0] = 10.0f;
    tu_render(&a.m, 0, z, FW_BLOCK, NULL, NULL);
    tsrc_fill(&trig, 0.0f);
    tu_render(&a.m, 0, z + FW_BLOCK, n - FW_BLOCK, NULL, NULL);
    CHECK(first_at_or_above(z, n, 10.0f) > 0);
    CHECK(max_step(z, n) < 0.2f);
    free(y);
}

void test_adsr_smoothed_sustain(void) {
    FwAdsr a;
    fw_adsr_init(&a, NULL, (float)SR);
    set_snap(&a.m, FW_ADSR_P_ATTACK, 0.001f);
    set_snap(&a.m, FW_ADSR_P_DECAY, 0.01f);
    set_snap(&a.m, FW_ADSR_P_SUSTAIN, 1.0f);
    TestSrc gate;
    tsrc_fill(&gate, 10.0f);
    a.m.in[FW_ADSR_IN_GATE] = gate.buf;
    const int n = SR / 4;
    float* y = (float*)malloc(sizeof(float) * n);
    tu_render(&a.m, 0, y, n, NULL, NULL);
    // Yank the sustain knob from 100% to 0%: the level glides, no click.
    fw_param_set_value(&a.m.params[FW_ADSR_P_SUSTAIN], 0.0f);
    tu_render(&a.m, 0, y, n, NULL, NULL);
    CHECK(max_step(y, n) < 0.05f);
    CHECK(y[n - 1] < 0.01f);
    free(y);
}

void test_vca(void) {
    CHECK_NEAR(fw_vca_curve(0.0f, 0.0f), 0.0, 1e-6);
    CHECK_NEAR(fw_vca_curve(1.0f, 0.0f), 1.0, 1e-6);
    CHECK_NEAR(fw_vca_curve(0.0f, 1.0f), 0.0, 1e-6);
    CHECK_NEAR(fw_vca_curve(1.0f, 1.0f), 1.0, 1e-6);
    CHECK_NEAR(fw_vca_curve(0.5f, 0.0f), 0.5, 1e-6);
    CHECK(fw_vca_curve(0.5f, 1.0f) < 0.1f); // exponential: -26 dB at half CV
    float prev = -1.0f;
    int mono = 1;
    for (int i = 0; i <= 100; ++i) {
        float g = fw_vca_curve(i / 100.0f, 0.5f);
        if (g < prev) mono = 0;
        prev = g;
    }
    CHECK(mono);
    CHECK_NEAR(fw_vca_curve(2.0f, 0.5f), 1.0, 1e-6); // CV is clamped

    FwVca v;
    fw_vca_init(&v, NULL, (float)SR);
    set_snap(&v.m, FW_VCA_P_ANALOG, 0.0f); // the clean VCA (ANALOG: test_analog.c)
    TestSrc in, cv;
    tsrc_fill(&in, 3.0f);
    v.m.in[FW_VCA_IN_AUDIO] = in.buf;
    v.m.in[FW_VCA_IN_CV] = cv.buf;
    tsrc_fill(&cv, 10.0f);
    fw_module_process(&v.m, FW_BLOCK);
    CHECK_NEAR(v.m.out[0][FW_BLOCK - 1], 3.0, 1e-4);
    tsrc_fill(&cv, 0.0f);
    fw_module_process(&v.m, FW_BLOCK);
    CHECK_NEAR(v.m.out[0][FW_BLOCK - 1], 0.0, 1e-6);
    // GAIN knob opens it with no CV.
    set_snap(&v.m, FW_VCA_P_GAIN, 1.0f);
    fw_module_process(&v.m, FW_BLOCK);
    CHECK_NEAR(v.m.out[0][FW_BLOCK - 1], 3.0, 1e-4);
}

void test_mixer(void) {
    FwMixer x;
    fw_mixer_init(&x, NULL, (float)SR);
    set_snap(&x.m, FW_MIX_P_ANALOG, 0.0f);
    TestSrc s[4];
    for (int i = 0; i < 4; ++i) {
        tsrc_fill(&s[i], (float)(i + 1)); // 1, 2, 3, 4 V
        x.m.in[i] = s[i].buf;
        set_snap(&x.m, FW_MIX_P_L1 + i, 1.0f);
    }
    fw_module_process(&x.m, FW_BLOCK);
    CHECK_NEAR(x.m.out[0][0], 10.0, 1e-4);
    set_snap(&x.m, FW_MIX_P_L2, 0.0f);
    set_snap(&x.m, FW_MIX_P_L4, 0.5f);
    set_snap(&x.m, FW_MIX_P_MASTER, 2.0f);
    fw_module_process(&x.m, FW_BLOCK);
    CHECK_NEAR(x.m.out[0][0], (1 + 3 + 2) * 2.0, 1e-3);
}

void test_noise(void) {
    FwNoise a, b, c;
    fw_noise_init(&a, NULL, (float)SR, 1);
    fw_noise_init(&b, NULL, (float)SR, 1);
    fw_noise_init(&c, NULL, (float)SR, 2);
    const int n = SR * 2;
    float* w = (float*)malloc(sizeof(float) * n);
    float* w2 = (float*)malloc(sizeof(float) * n);
    tu_render(&a.m, FW_NOISE_OUT_WHITE, w, n, NULL, NULL);
    tu_render(&b.m, FW_NOISE_OUT_WHITE, w2, n, NULL, NULL);
    CHECK(memcmp(w, w2, sizeof(float) * n) == 0); // deterministic per seed
    tu_render(&c.m, FW_NOISE_OUT_WHITE, w2, n, NULL, NULL);
    CHECK(memcmp(w, w2, sizeof(float) * n) != 0);
    CHECK_NEAR(tu_mean(w, n), 0.0, 0.05);
    CHECK_NEAR(tu_rms(w, n), 5.0 / sqrt(3.0), 0.05); // uniform +/-5 V
    CHECK(tu_peak(w, n) <= 5.0f);

    // Pink: about 3 dB less power per octave. Compare 200 Hz vs 6.4 kHz
    // (5 octaves -> ~15 dB), averaged over several windows.
    fw_noise_init(&a, NULL, (float)SR, 3);
    tu_render(&a.m, FW_NOISE_OUT_PINK, w, n, NULL, NULL);
    CHECK(tu_all_finite(w, n));
    CHECK(tu_peak(w, n) < 10.0f);
    double lo = 0, hi = 0;
    for (int k = 0; k < 10; ++k) {
        for (double f = 180; f <= 220; f += 10) lo += pow(tu_dft_mag(w + k * 8192, 8192, f, SR), 2);
        for (double f = 6300; f <= 6500; f += 50) hi += pow(tu_dft_mag(w + k * 8192, 8192, f, SR), 2);
    }
    double slope_db = 10.0 * log10(lo / hi);
    CHECK(slope_db > 11.0 && slope_db < 19.0);
    free(w);
    free(w2);
}
