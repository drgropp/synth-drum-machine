// LADDER (dsp/ladder.h): response, self-oscillation tracking 1 V/oct,
// stability under audio-rate modulation at full resonance, drive aliasing
// with and without oversampling, the switches.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "dsp/ladder.h"
#include "dsp/quality.h"
#include "test.h"
#include "test_util.h"

#define SR 48000
#define LPI 3.14159265358979323846

static void set(FwLadder* f, int p, float v) {
    fw_param_set_value(&f->m.params[p], v);
    fw_param_snap(&f->m.params[p]);
}

static void make_ladder(FwLadder* f, float cutoff, float res) {
    fw_ladder_init(f, NULL, (float)SR, 0x1ADDu);
    set(f, FW_LAD_P_CUTOFF, cutoff);
    set(f, FW_LAD_P_RES, res);
    set(f, FW_LAD_P_DRIVE, 0.0f);
    set(f, FW_LAD_P_ANALOG, 0.0f);
}

// Frequency from rising zero crossings (linear interpolation), over x[a..n).
static double zc_freq(const float* x, int a, int n) {
    double first = -1.0, last = -1.0;
    int count = 0;
    for (int i = a + 1; i < n; ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
            const double t = (i - 1) + (double)(-x[i - 1]) / (double)(x[i] - x[i - 1]);
            if (first < 0.0) first = t;
            else ++count;
            last = t;
        }
    return count > 0 ? count * (double)SR / (last - first) : 0.0;
}

typedef struct {
    TestSrc* audio;
    TestSrc* cv;
    TestSrc* pitch;
    double fm_hz, fm_depth, ph;
    double sine_hz, sine_amp, sph;
} Drive;

static void feed(void* user, int offset) {
    (void)offset;
    Drive* d = (Drive*)user;
    for (int i = 0; i < FW_BLOCK; ++i) {
        if (d->fm_hz > 0.0) {
            d->cv->buf[i] = (float)(d->fm_depth * sin(2.0 * LPI * d->ph));
            d->ph += d->fm_hz / SR;
        }
        if (d->sine_hz > 0.0) {
            d->audio->buf[i] = (float)(d->sine_amp * sin(2.0 * LPI * d->sph));
            d->sph += d->sine_hz / SR;
            if (d->sph >= 1.0) d->sph -= 1.0;
        }
    }
    if (d->ph >= 1.0) d->ph -= floor(d->ph);
}

static void wire(FwLadder* f, TestSrc* a, TestSrc* c, TestSrc* p) {
    tsrc_fill(a, 0.0f);
    tsrc_fill(c, 0.0f);
    tsrc_fill(p, 0.0f);
    f->m.in[FW_LAD_IN_AUDIO] = a->buf;
    f->m.in[FW_LAD_IN_CV] = c->buf;
    f->m.in[FW_LAD_IN_PITCH] = p->buf;
}

void test_ladder_self_osc_tracking(void) {
    const int n = 2 * SR;
    float* y = (float*)malloc(sizeof(float) * n);
    FwLadder f;
    TestSrc a, c, p;
    for (int q = 0; q < 2; ++q) {
        fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        double worst = 0.0, worst_hz = 0.0;
        float lvl_min = 1e9f, lvl_max = 0.0f;
        for (int o = 0; o <= 10; ++o) { // 5 octaves in half-octave steps, 1 V/oct
            const double volts = -2.0 + 0.5 * o; // 65 Hz .. 2093 Hz around a 261.6 Hz cutoff
            make_ladder(&f, 261.63f, 1.0f);
            set(&f, FW_LAD_P_KEYTRACK, 1.0f);
            wire(&f, &a, &c, &p);
            tsrc_fill(&p, (float)volts);
            tu_render(&f.m, FW_LAD_OUT, y, n, NULL, NULL);
            const double want = 261.63 * pow(2.0, volts);
            const double got = zc_freq(y, 3 * n / 4, n);
            const double cents = 1200.0 * log2(got / want);
            if (fabs(cents) > fabs(worst)) worst = cents, worst_hz = want;
            const float pk = tu_peak(y + 3 * n / 4, n / 4);
            lvl_min = fminf(lvl_min, pk);
            lvl_max = fmaxf(lvl_max, pk);
        }
        printf("    LADDER self-oscillation (%s), 65 Hz-2.1 kHz (5 oct, 1 V/oct): worst %+.2f cents at %.0f Hz, level %.2f-%.2f V\n",
               fw_quality_name(fw_quality()), worst, worst_hz, lvl_min, lvl_max);
        CHECK(fabs(worst) < (q ? 4.0 : 8.0)); // threshold: HIGH 4 cents, ECO 8 cents
        CHECK(lvl_min > 2.0f && lvl_max < 3.2f); // a steady, usable level at every pitch
    }
    // It starts by itself from silence (a swell, a fixed number of cycles:
    // once, when the patch starts), then keeps running: a new note retunes
    // the running sine at once, at full level.
    double onset_ms[2];
    const float onset_hz[2] = {65.4f, 261.63f};
    for (int i = 0; i < 2; ++i) {
        make_ladder(&f, onset_hz[i], 1.0f);
        wire(&f, &a, &c, &p);
        tu_render(&f.m, FW_LAD_OUT, y, n, NULL, NULL);
        int onset = -1;
        for (int k = 0; k < n; ++k)
            if (fabsf(y[k]) > 2.0f) {
                onset = k;
                break;
            }
        onset_ms[i] = onset * 1000.0 / SR;
        CHECK(onset > 0 && onset < (int)(1.5 * SR));
    }
    // Running at 261.6 Hz: up 1 V (an octave) through the pitch input.
    set(&f, FW_LAD_P_KEYTRACK, 1.0f);
    tsrc_fill(&p, 1.0f);
    const int after = SR / 4;
    tu_render(&f.m, FW_LAD_OUT, y, after, NULL, NULL);
    const double jumped = zc_freq(y, SR / 200, after); // from 5 ms after the jump
    const float lvl_after = tu_peak(y, SR / 50);       // its first 20 ms
    printf("    LADDER swell from silence: %.0f ms at 65 Hz, %.0f ms at 262 Hz; a 1 V jump while running: "
           "%+.2f cents from 5 ms, %.2f V in the first 20 ms\n",
           onset_ms[0], onset_ms[1], 1200.0 * log2(jumped / 523.25), lvl_after);
    CHECK(fabs(1200.0 * log2(jumped / 523.25)) < 8.0);
    CHECK(lvl_after > 2.0f);
    fw_quality_set(FW_QUALITY_HIGH);
    free(y);
}

static double gain(FwLadder* f, double hz, float amp) { return tu_sine_gain(&f->m, FW_LAD_IN_AUDIO, FW_LAD_OUT, hz, amp); }

void test_ladder_response(void) {
    FwLadder f;
    TestSrc a, c, p;
    // 4-pole, RES 0: unity passband, -12 dB at the cutoff (four stages at
    // -3 dB), then 24 dB/oct.
    make_ladder(&f, 1000.0f, 0.0f);
    wire(&f, &a, &c, &p);
    const double g_pass = gain(&f, 50.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.0f);
    wire(&f, &a, &c, &p);
    const double g_fc = gain(&f, 1000.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.0f);
    wire(&f, &a, &c, &p);
    const double g4 = gain(&f, 4000.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.0f);
    wire(&f, &a, &c, &p);
    const double g8 = gain(&f, 8000.0, 1.0f);
    const double slope4 = 20.0 * log10(g4 / g8);
    // 2-pole: -6 dB at the cutoff, 12 dB/oct.
    make_ladder(&f, 1000.0f, 0.0f);
    set(&f, FW_LAD_P_POLES, 0.0f);
    wire(&f, &a, &c, &p);
    const double g2_fc = gain(&f, 1000.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.0f);
    set(&f, FW_LAD_P_POLES, 0.0f);
    wire(&f, &a, &c, &p);
    const double g2_4 = gain(&f, 4000.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.0f);
    set(&f, FW_LAD_P_POLES, 0.0f);
    wire(&f, &a, &c, &p);
    const double g2_8 = gain(&f, 8000.0, 1.0f);
    const double slope2 = 20.0 * log10(g2_4 / g2_8);
    printf("    LADDER RES 0: passband %.2f dB, at cutoff %.1f dB; 4-pole %.1f dB/oct, 2-pole %.1f dB/oct (at cutoff %.1f dB)\n",
           20.0 * log10(g_pass), 20.0 * log10(g_fc), slope4, slope2, 20.0 * log10(g2_fc));
    CHECK_NEAR(20.0 * log10(g_pass), 0.0, 0.2);
    CHECK_NEAR(20.0 * log10(g_fc), -12.0, 0.6);
    CHECK(slope4 > 21.0 && slope4 < 25.0);
    CHECK_NEAR(20.0 * log10(g2_fc), -6.0, 0.6);
    CHECK(slope2 > 10.0 && slope2 < 13.0);

    // Resonance: a peak at the cutoff; the lows drop (classic ladder) unless BASS is on.
    make_ladder(&f, 1000.0f, 0.8f);
    wire(&f, &a, &c, &p);
    const double r_peak = gain(&f, 1000.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.8f);
    wire(&f, &a, &c, &p);
    const double r_low = gain(&f, 50.0, 1.0f);
    make_ladder(&f, 1000.0f, 0.8f);
    set(&f, FW_LAD_P_BASS, 1.0f);
    wire(&f, &a, &c, &p);
    const double b_low = gain(&f, 50.0, 1.0f);
    printf("    LADDER RES 0.8: peak at cutoff %+.1f dB; lows (50 Hz) %+.1f dB, with BASS %+.1f dB\n",
           20.0 * log10(r_peak), 20.0 * log10(r_low), 20.0 * log10(b_low));
    CHECK(r_peak > 4.0 * g_fc); // the peak: at least 12 dB above the RES-0 response at the cutoff
    CHECK(20.0 * log10(r_low) < -9.0);
    CHECK_NEAR(20.0 * log10(b_low), 0.0, 1.0);

    // Cutoff CV (1 oct/V at CV AMT 1) and keytrack: +1 V moves the -12 dB point an octave.
    make_ladder(&f, 500.0f, 0.0f);
    wire(&f, &a, &c, &p);
    tsrc_fill(&c, 1.0f);
    const double g_cv = gain(&f, 1000.0, 1.0f);
    CHECK_NEAR(20.0 * log10(g_cv), -12.0, 0.6);
    make_ladder(&f, 500.0f, 0.0f);
    set(&f, FW_LAD_P_KEYTRACK, 1.0f);
    wire(&f, &a, &c, &p);
    tsrc_fill(&p, 1.0f);
    const double g_kt = gain(&f, 1000.0, 1.0f);
    CHECK_NEAR(20.0 * log10(g_kt), -12.0, 0.6);
}

typedef struct {
    TestSrc *a, *c;
    double ph, ph2;
    unsigned rng;
    int mode;
} Mod;

static void mod_feed(void* user, int offset) {
    (void)offset;
    Mod* d = (Mod*)user;
    for (int i = 0; i < FW_BLOCK; ++i) {
        // A loud saw in; the cutoff swept at audio rate (+/-4 oct at 3.1 kHz),
        // or jumped at random every sample (+/-5 oct).
        d->a->buf[i] = (float)(10.0 * d->ph2 - 5.0) * 1.6f;
        d->ph2 += 110.0 / SR;
        if (d->ph2 >= 1.0) d->ph2 -= 1.0;
        if (d->mode == 0) {
            d->c->buf[i] = (float)(4.0 * sin(2.0 * LPI * d->ph));
            d->ph += 3100.0 / SR;
            if (d->ph >= 1.0) d->ph -= 1.0;
        } else {
            d->rng = d->rng * 1664525u + 1013904223u;
            d->c->buf[i] = (float)((d->rng >> 8) / 8388608.0 - 1.0) * 5.0f;
        }
    }
}

void test_ladder_stability(void) {
    const int n = SR;
    float* y = (float*)malloc(sizeof(float) * n);
    FwLadder f;
    TestSrc a, c, p;
    float worst = 0.0f;
    int all_ok = 1;
    for (int q = 0; q < 2; ++q)
        for (int mode = 0; mode < 2; ++mode)
            for (int poles = 0; poles < 2; ++poles)
                for (int bass = 0; bass < 2; ++bass) {
                    fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
                    make_ladder(&f, 2000.0f, 1.0f);
                    set(&f, FW_LAD_P_DRIVE, 1.0f);
                    set(&f, FW_LAD_P_POLES, (float)poles);
                    set(&f, FW_LAD_P_BASS, (float)bass);
                    set(&f, FW_LAD_P_ANALOG, 1.0f);
                    wire(&f, &a, &c, &p);
                    Mod d = {&a, &c, 0.0, 0.0, 99u, mode};
                    tu_render(&f.m, FW_LAD_OUT, y, n, mod_feed, &d);
                    all_ok &= tu_all_finite(y, n);
                    worst = fmaxf(worst, tu_peak(y, n));
                }
    fw_quality_set(FW_QUALITY_HIGH);
    printf("    LADDER at full RES + DRIVE, cutoff swept at 3.1 kHz (+/-4 oct) or jumped every sample (+/-5 oct): "
           "finite, peak %.1f V (ECO and HIGH, 2/4-pole, BASS on/off)\n", worst);
    CHECK(all_ok);
    CHECK(worst < 20.0f);
    free(y);
}

// Alias power: DFT power at the folded frequencies of the odd harmonics
// above Nyquist (skipping any close to a true harmonic).
static double alias_power(const float* y, int n, double f0) {
    double pw = 0.0;
    for (int k = 3; k <= 61; k += 2) {
        const double fk = k * f0;
        if (fk < SR / 2.0) continue;
        double fa = fmod(fk, (double)SR);
        if (fa > SR / 2.0) fa = SR - fa;
        // Audible band only: above 20 kHz sits the decimators' transition band
        // (the same for 2x and 4x), inaudible.
        if (fa > 20000.0 || fabs(fa - round(fa / f0) * f0) < 80.0 || fa < 80.0) continue;
        const double m = tu_dft_mag(y, n, fa, SR);
        pw += m * m;
    }
    return pw;
}

void test_ladder_drive_aliasing(void) {
    const int n = 16384, skip = 4096;
    const double f0 = 4987.0;
    float* y = (float*)malloc(sizeof(float) * (n + skip));
    FwLadder f;
    TestSrc a, c, p;
    double ap[3], fund[3];
    const int factors[3] = {1, 2, 4};
    for (int i = 0; i < 3; ++i) {
        make_ladder(&f, 18000.0f, 0.0f);
        set(&f, FW_LAD_P_DRIVE, 1.0f);
        f.force_factor = factors[i];
        wire(&f, &a, &c, &p);
        Drive d = {&a, &c, &p, 0.0, 0.0, 0.0, f0, 5.0, 0.0};
        tu_render(&f.m, FW_LAD_OUT, y, n + skip, feed, &d);
        ap[i] = alias_power(y + skip, n, f0);
        fund[i] = tu_dft_mag(y + skip, n, f0, SR);
    }
    const double r1 = 10.0 * log10(fund[0] * fund[0] / ap[0]), r2 = 10.0 * log10(fund[1] * fund[1] / ap[1]),
                 r4 = 10.0 * log10(fund[2] * fund[2] / ap[2]);
    printf("    LADDER full DRIVE, 5 kHz sine: audible aliases %.1f dB below the fundamental at 1x, %.1f dB at 2x (ECO), %.1f dB at 4x (HIGH)\n",
           r1, r2, r4);
    CHECK(r2 > r1 + 10.0);
    CHECK(r4 > r2 + 3.0);
    free(y);
}
