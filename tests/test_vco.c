#include <math.h>
#include <stdlib.h>

#include "dsp/dsp_math.h"
#include "dsp/vco.h"
#include "test.h"
#include "test_util.h"

#define SR 48000
#define M_PI 3.14159265358979323846

static void make_vco(FwVco* v, TestSrc* pitch, float volts) {
    fw_vco_init(v, NULL, (float)SR, 42);
    fw_param_set_value(&v->m.params[FW_VCO_P_DRIFT], 0.0f);
    fw_param_snap(&v->m.params[FW_VCO_P_DRIFT]);
    fw_param_set_value(&v->m.params[FW_VCO_P_ANALOG], 0.0f);
    fw_param_snap(&v->m.params[FW_VCO_P_ANALOG]);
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
        CHECK(tu_peak(y, n) < 6.1f);         // +/-5 V; HIGH's band-limited edges ring by ~9% (Gibbs)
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
// harmonics above Nyquist (skipping any that land near a true harmonic),
// counting those that land below fmax.
static double alias_power_below(const float* y, int n, double f0, int kmax, double fmax) {
    double p = 0.0;
    for (int k = 1; k <= kmax; ++k) {
        double f = k * f0;
        if (f < SR / 2.0) continue;
        double fa = fmod(f, (double)SR);
        if (fa > SR / 2.0) fa = SR - fa;
        double nearest = round(fa / f0) * f0;
        if (fabs(fa - nearest) < 60.0 || fa < 60.0 || fa > fmax) continue;
        double m = tu_dft_mag(y, n, fa, SR);
        p += m * m;
    }
    return p;
}

static double alias_power(const float* y, int n, double f0, int kmax) { return alias_power_below(y, n, f0, kmax, 1e9); }

void test_vco_antialiasing(void) {
    const int n = 8192;
    const double f0 = 2349.32; // D7: harmonics fold back quickly
    float* blep = (float*)malloc(sizeof(float) * n);
    float* naive = (float*)malloc(sizeof(float) * n);

    float* ev1 = (float*)malloc(sizeof(float) * n);
    FwVco v;
    TestSrc p;
    const int outs[3] = {FW_VCO_OUT_SAW, FW_VCO_OUT_PULSE, FW_VCO_OUT_TRI};
    double before_db[3], after_db[3], before15[3], after15[3], bright_before[2], bright_after[2];
    for (int w = 0; w < 3; ++w) {
        // Before 6a (and ECO with no sync / lin FM): the pre-6a code.
        make_vco(&v, &p, (float)log2(f0 / FW_C4_HZ));
        v.v[0].phase = 0.0;
        v.force_ev = 0;
        tu_render(&v.m, outs[w], blep, n, NULL, NULL);
        // ECO's event path (used once sync or lin FM is patched): the same
        // 2-sample kernel, so the same output to float rounding.
        make_vco(&v, &p, (float)log2(f0 / FW_C4_HZ));
        v.v[0].phase = 0.0;
        v.force_ev = 1;
        tu_render(&v.m, outs[w], ev1, n, NULL, NULL);
        float diff = 0.0f;
        for (int i = 1; i < n; ++i) diff = fmaxf(diff, fabsf(ev1[i] - blep[i])); // (sample 0: start-up)
        CHECK(diff < 1e-3f);
        // HIGH: the 6-sample kernel (2 samples late).
        make_vco(&v, &p, (float)log2(f0 / FW_C4_HZ));
        v.v[0].phase = 0.0;
        v.force_ev = 2;
        tu_render(&v.m, outs[w], ev1, n, NULL, NULL);
        double ph = 0.0, dt = f0 / SR;
        for (int i = 0; i < n; ++i) {
            float t = (float)ph;
            if (w == 0) naive[i] = 5.0f * (2.0f * t - 1.0f);
            else if (w == 1) naive[i] = t < 0.5f ? 5.0f : -5.0f;
            else naive[i] = 5.0f * (t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t);
            ph += dt;
            if (ph >= 1.0) ph -= 1.0;
        }
        const double a_naive = alias_power(naive, n, f0, 60);
        const double a_naive15 = alias_power_below(naive, n, f0, 60, 15000.0);
        before_db[w] = 10.0 * log10(a_naive / alias_power(blep, n, f0, 60));
        after_db[w] = 10.0 * log10(a_naive / alias_power(ev1, n, f0, 60));
        before15[w] = 10.0 * log10(a_naive15 / alias_power_below(blep, n, f0, 60, 15000.0));
        after15[w] = 10.0 * log10(a_naive15 / alias_power_below(ev1, n, f0, 60, 15000.0));
        CHECK(before_db[w] > (w == 2 ? 10.0 : 8.0));
        CHECK(after_db[w] > before_db[w] + 2.0); // all aliases (most of them land at 18-24 kHz)
        CHECK(after15[w] > before15[w] + 20.0);  // those that land below 15 kHz
        // The fundamental is intact; the top is brighter than before (the
        // 6th harmonic, 14.1 kHz).
        const double fund_n = tu_dft_mag(naive, n, f0, SR);
        CHECK_NEAR(tu_dft_mag(blep, n, f0, SR) / fund_n, 1.0, 0.05);
        CHECK_NEAR(tu_dft_mag(ev1, n, f0, SR) / fund_n, 1.0, 0.02);
        if (w < 2) {
            const double hk = w == 0 ? 6.0 : 5.0; // the pulse (50%) has odd harmonics only
            const double h6n = tu_dft_mag(naive, n, hk * f0, SR);
            bright_before[w] = 20.0 * log10(tu_dft_mag(blep, n, hk * f0, SR) / h6n);
            bright_after[w] = 20.0 * log10(tu_dft_mag(ev1, n, hk * f0, SR) / h6n);
            CHECK(bright_after[w] > bright_before[w] + 1.0);
            CHECK(bright_after[w] > -1.5);
        }
    }
    printf("    VCO alias reduction vs naive at 2349 Hz (D7), before 6a (= ECO) -> HIGH:\n"
           "      all aliases:     saw %.1f -> %.1f dB, pulse %.1f -> %.1f dB, tri %.1f -> %.1f dB\n"
           "      below 15 kHz:    saw %.1f -> %.1f dB, pulse %.1f -> %.1f dB, tri %.1f -> %.1f dB\n"
           "      top harmonics: saw (14.1 kHz) %.1f -> %.1f dB, pulse (11.7 kHz) %.1f -> %.1f dB (vs ideal)\n",
           before_db[0], after_db[0], before_db[1], after_db[1], before_db[2], after_db[2], before15[0], after15[0],
           before15[1], after15[1], before15[2], after15[2], bright_before[0], bright_after[0], bright_before[1],
           bright_after[1]);
    free(ev1);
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

// ---------------------------------------------------------------- 6a: sync, linear FM

typedef struct {
    FwVco master, slave;
    TestSrc mp, sp;
} SyncPair;

// Render n samples of the slave's output `out`, the master's saw into the
// slave's sync (hard) or soft input. force: the slave's path (1 ECO, 2 HIGH).
// (A saw crosses the sync threshold on its straight ramp, so the edge's time
// is found exactly; a pulse's smoothed edge is found to within ~0.07 sample.)
static void render_sync(SyncPair* s, int soft, double fm_hz, double ratio, int force, int out, float* y, int n) {
    make_vco(&s->master, &s->mp, (float)log2(fm_hz / FW_C4_HZ));
    make_vco(&s->slave, &s->sp, (float)log2(fm_hz * ratio / FW_C4_HZ));
    s->master.v[0].phase = 0.0;
    s->slave.v[0].phase = 0.3;
    s->master.force_ev = 0;
    s->slave.force_ev = force;
    const int port = soft ? FW_VCO_IN_SOFT : FW_VCO_IN_SYNC;
    s->slave.m.patched |= 1u << port;
    for (int done = 0; done < n; done += FW_BLOCK) {
        fw_module_process(&s->master.m, FW_BLOCK);
        s->slave.m.in[port] = s->master.m.out[FW_VCO_OUT_SAW];
        fw_module_process(&s->slave.m, FW_BLOCK);
        for (int i = 0; i < FW_BLOCK && done + i < n; ++i) y[done + i] = s->slave.m.out[out][i];
    }
}

// The same hard sync, naive: the master's rising edges at its exact period,
// the slave's saw restarted there with no anti-aliasing.
static void naive_sync(double fm_hz, double ratio, float* y, int n, double edge_offset) {
    const double fs = fm_hz * ratio;
    for (int i = 0; i < n; ++i) {
        const double t = (double)i / SR - edge_offset;
        double since = fmod(t * fm_hz, 1.0);
        if (since < 0.0) since += 1.0;
        const double ph = fmod(since / fm_hz * fs, 1.0);
        y[i] = (float)(5.0 * (2.0 * ph - 1.0));
    }
}

void test_vco_sync(void) {
    const int n = 16384, skip = 2048;
    float* y = (float*)malloc(sizeof(float) * SR); // (the soft sync part renders 1 s)
    float* z = (float*)malloc(sizeof(float) * SR);
    SyncPair s;
    const double fm = 1318.51, ratio = 2.37; // E6 master, slave 2.37x: a bright sync lead
    double a_naive, a_eco, a_high;
    // Hard sync locks the slave to the master's period: the output is
    // periodic at the master's frequency, whatever the slave's own pitch.
    render_sync(&s, 0, fm, ratio, 2, FW_VCO_OUT_SAW, y, n + skip);
    const double locked = tu_dft_mag(y + skip, n, fm, SR);
    CHECK(locked > 0.5);
    CHECK(tu_all_finite(y, n + skip));
    CHECK(tu_peak(y, n + skip) < 6.5f);
    a_high = alias_power(y + skip, n, fm, 80);
    render_sync(&s, 0, fm, ratio, 1, FW_VCO_OUT_SAW, y, n + skip);
    a_eco = alias_power(y + skip, n, fm, 80);
    // The naive reference, edge-aligned with the VCO pair's: the master's saw
    // rises through 0.5 V at phase 0.55, and the slave acts one sample later.
    naive_sync(fm, ratio, z, n + skip, 0.55 / fm + 1.0 / SR);
    a_naive = alias_power(z + skip, n, fm, 80);
    const double eco_db = 10.0 * log10(a_naive / a_eco), high_db = 10.0 * log10(a_naive / a_high);
    render_sync(&s, 0, fm, ratio, 2, FW_VCO_OUT_SAW, y, n + skip);
    const double h15 = alias_power_below(y + skip, n, fm, 80, 15000.0);
    render_sync(&s, 0, fm, ratio, 1, FW_VCO_OUT_SAW, y, n + skip);
    const double e15 = alias_power_below(y + skip, n, fm, 80, 15000.0);
    const double n15 = alias_power_below(z + skip, n, fm, 80, 15000.0);
    const double eco15 = 10.0 * log10(n15 / e15), high15 = 10.0 * log10(n15 / h15);
    printf("    hard sync (E6 master saw -> slave x2.37), alias reduction vs naive sync: all aliases ECO %.1f dB, "
           "HIGH %.1f dB; below 15 kHz ECO %.1f dB, HIGH %.1f dB\n",
           eco_db, high_db, eco15, high15);
    CHECK(eco_db > 8.0 && high_db > eco_db);
    CHECK(eco15 > 15.0);
    CHECK(high15 > eco15 + 10.0);

    // Every output stays band-limited and bounded under sync (the sine and
    // the triangle jump too at a restart).
    const int outs[3] = {FW_VCO_OUT_PULSE, FW_VCO_OUT_TRI, FW_VCO_OUT_SINE};
    for (int k = 0; k < 3; ++k) {
        render_sync(&s, 0, fm, ratio, 2, outs[k], y, n + skip);
        CHECK(tu_all_finite(y, n + skip));
        CHECK(tu_peak(y, n + skip) < 6.5f);
    }

    // Soft sync: a slave 2% sharp locks to the master (it restarts only when
    // within a quarter cycle of its own wrap anyway).
    const double f1 = 220.0;
    render_sync(&s, 1, f1, 1.02, 2, FW_VCO_OUT_SAW, y, SR);
    const double soft_hz = tu_rising_crossings(y + SR / 2, SR / 2) * 2.0; // per second (+/-2)
    render_sync(&s, 1, f1, 1.02, 2, FW_VCO_OUT_SINE, y, SR);
    const double soft_lock = tu_dft_mag(y + SR / 2, SR / 2, f1, SR);
    FwVco free_v;
    TestSrc fp;
    make_vco(&free_v, &fp, (float)log2(f1 * 1.02 / FW_C4_HZ));
    tu_render(&free_v.m, FW_VCO_OUT_SINE, z, SR, NULL, NULL);
    const double free_at = tu_dft_mag(z + SR / 2, SR / 2, f1, SR);
    // ... and at a ratio of 2.37 it is not a hard sync: it differs.
    render_sync(&s, 1, fm, ratio, 2, FW_VCO_OUT_SAW, y, n);
    render_sync(&s, 0, fm, ratio, 2, FW_VCO_OUT_SAW, z, n);
    double diff = 0.0;
    for (int i = skip; i < n; ++i) diff = fmax(diff, fabs(y[i] - z[i]));
    printf("    soft sync: a slave 2%% sharp locks to the master (sine at the master's pitch %.2f V, %.2f V free); "
           "%.0f rising crossings/s; differs from hard sync at x2.37 (by up to %.1f V)\n",
           soft_lock, free_at, soft_hz, diff);
    CHECK(soft_lock > 4.0 && free_at < 1.0);
    CHECK(fabs(soft_hz - f1) <= 2.0);
    CHECK(diff > 1.0);
    free(y);
    free(z);
}

void test_vco_linear_fm(void) {
    const int n = 16384;
    float* y = (float*)malloc(sizeof(float) * n);
    float* z = (float*)malloc(sizeof(float) * n);
    FwVco v;
    TestSrc p, lin;
    // Carrier 997 Hz, modulator 249.25 Hz (a quarter): at LIN FM 1, 5 V of
    // modulator swings the frequency from -997 to +2991 Hz - through zero,
    // the phase runs backwards for part of each cycle.
    const double f0 = 997.0, fmod_hz = f0 / 4.0;
    double worst = 0.0;
    double ph = 0.0, mph = 0.0;
    int backwards = 0;
    for (int force = 1; force <= 2; ++force) {
        make_vco(&v, &p, (float)log2(f0 / FW_C4_HZ));
        v.v[0].phase = 0.0;
        v.force_ev = force;
        fw_param_set_value(&v.m.params[FW_VCO_P_LINFM], 1.0f);
        fw_param_snap(&v.m.params[FW_VCO_P_LINFM]);
        v.m.in[FW_VCO_IN_LIN] = lin.buf;
        v.m.patched |= 1u << FW_VCO_IN_LIN;
        ph = 0.0, mph = 0.0;
        const int delay = force == 2 ? 2 : 0;
        float expect[FW_VCO_RING + FW_BLOCK];
        for (int done = 0; done < n; done += FW_BLOCK) {
            for (int i = 0; i < FW_BLOCK; ++i) {
                const float m = (float)(5.0 * sin(2.0 * M_PI * mph));
                lin.buf[i] = m;
                mph += fmod_hz / SR;
                // The VCO's own arithmetic: f = f0 (1 + 2 m / 5 V); its sine
                // is sampled before each step.
                expect[i] = (float)(5.0 * sin(2.0 * M_PI * ph));
                const double f = f0 * (1.0 + 2.0 * m / 5.0);
                if (f < 0.0) ++backwards;
                ph += f / SR;
                ph -= floor(ph);
            }
            fw_module_process(&v.m, FW_BLOCK);
            for (int i = 0; i < FW_BLOCK; ++i) {
                y[done + i] = v.m.out[FW_VCO_OUT_SAW][i];
                if (done + i >= 64 && i >= delay) // the sine follows the exact through-zero phase
                    worst = fmax(worst, fabs(v.m.out[FW_VCO_OUT_SINE][i] - expect[i - delay]));
            }
        }
        if (force == 2) {
            // The saw under through-zero FM: band-limited, vs a naive saw on the same phase.
            ph = 0.0, mph = 0.0;
            for (int i = 0; i < n; ++i) {
                z[i] = (float)(5.0 * (2.0 * ph - 1.0));
                const double m = 5.0 * sin(2.0 * M_PI * mph);
                mph += fmod_hz / SR;
                ph += f0 * (1.0 + 2.0 * m / 5.0) / SR;
                ph -= floor(ph);
            }
        }
    }
    const double a_bl = alias_power(y + 2048, n - 2048, fmod_hz, 400), a_nv = alias_power(z + 2048, n - 2048, fmod_hz, 400);
    printf("    linear FM through zero (997 Hz, -997..+2991 Hz, backwards %.0f%% of the time): sine follows the exact "
           "phase within %.2g V; saw aliasing %.1f dB below a naive saw\n",
           100.0 * backwards / (2.0 * n), worst, 10.0 * log10(a_nv / a_bl));
    CHECK(backwards > n / 10);
    CHECK(worst < 2e-3);
    CHECK(tu_all_finite(y, n) && tu_peak(y, n) < 6.5f);
    CHECK(10.0 * log10(a_nv / a_bl) > 10.0);
    free(y);
    free(z);
}
