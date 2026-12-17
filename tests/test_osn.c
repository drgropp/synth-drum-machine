// 2x / 4x oversampling (dsp/oversample.h, fw_osn_*): the passband is flat,
// the round trip a pure delay, and what a nonlinearity makes above the band
// is removed before it can fold back.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/oversample.h"
#include "test.h"

#define R 48000
#define M_PI 3.14159265358979323846

static FwOversampler g_os;

// Round trip of a sine at f: gain and delay (samples) at factor.
static void round_trip(int factor, double f, double* gain_db, int* delay) {
    fw_osn_init(&g_os, factor);
    static float x[R / 2], y[R / 2];
    const int n = R / 2;
    for (int i = 0; i < n; ++i) {
        x[i] = (float)sin(2.0 * M_PI * f * i / R);
        float up[FW_OS_MAX_FACTOR];
        fw_osn_up(&g_os, x[i], up);
        y[i] = fw_osn_down(&g_os, up);
    }
    // Delay: the best-matching shift.
    int best = 0;
    double best_e = 1e30;
    for (int d = 0; d < 200; ++d) {
        double e = 0.0;
        for (int i = n / 2; i < n / 2 + 2000; ++i) e += (y[i] - x[i - d]) * (y[i] - x[i - d]);
        if (e < best_e) best_e = e, best = d;
    }
    double px = 0.0, py = 0.0;
    for (int i = n / 2; i < n; ++i) px += x[i] * x[i], py += y[i] * y[i];
    *gain_db = 10.0 * log10(py / px);
    *delay = best;
}

// Level (dB re a full-scale sine) after decimation of a tone made at the
// oversampled rate at frequency f (above the band: it would fold back).
static double fold_db(int factor, double f) {
    fw_osn_init(&g_os, factor);
    const int n = R / 4;
    double p = 0.0;
    int k = 0;
    for (int i = 0; i < n; ++i) {
        float in[FW_OS_MAX_FACTOR];
        for (int j = 0; j < factor; ++j) in[j] = (float)sin(2.0 * M_PI * f * (i * factor + j) / (R * (double)factor));
        const float y = fw_osn_down(&g_os, in);
        if (i > 400) p += (double)y * y, ++k;
    }
    return 10.0 * log10(2.0 * p / k + 1e-30);
}

void test_oversampler_factors(void) {
    double worst_flat = 0.0;
    int d2 = 0, d4 = 0;
    const double freqs[] = {100.0, 1000.0, 10000.0, 18000.0};
    for (int fi = 0; fi < 2; ++fi)
        for (size_t i = 0; i < sizeof freqs / sizeof *freqs; ++i) {
            double g;
            int d;
            round_trip(fi ? 4 : 2, freqs[i], &g, &d);
            worst_flat = fmax(worst_flat, fabs(g));
            *(fi ? &d4 : &d2) = d;
        }
    // Latency: where an impulse comes out (the peak of the round trip).
    for (int fi = 0; fi < 2; ++fi) {
        fw_osn_init(&g_os, fi ? 4 : 2);
        float best = 0.0f;
        int at = -1;
        for (int i = 0; i < 300; ++i) {
            float up[FW_OS_MAX_FACTOR];
            fw_osn_up(&g_os, i == 0 ? 1.0f : 0.0f, up);
            const float y = fw_osn_down(&g_os, up);
            if (fabsf(y) > best) best = fabsf(y), at = i;
        }
        *(fi ? &d4 : &d2) = at;
    }
    // Folds: 2x stream at 30-45 kHz, 4x stream also at 60-90 kHz.
    double worst_fold2 = -999.0, worst_fold4 = -999.0;
    const double f2[] = {28000.0, 34000.0, 40000.0, 46000.0};
    const double f4[] = {28000.0, 40000.0, 60000.0, 75000.0, 90000.0};
    for (size_t i = 0; i < 4; ++i) worst_fold2 = fmax(worst_fold2, fold_db(2, f2[i]));
    for (size_t i = 0; i < 5; ++i) worst_fold4 = fmax(worst_fold4, fold_db(4, f4[i]));
    printf("    oversampling: passband 100 Hz-18 kHz within %.3f dB; latency 2x %d, 4x %d samples; "
           "folds left: 2x %.1f dB, 4x %.1f dB (28 kHz and up)\n",
           worst_flat, d2, d4, worst_fold2, worst_fold4);
    CHECK(worst_flat < 0.05);
    CHECK(d2 >= 30 && d2 <= 31 && d4 >= 38 && d4 <= 39); // 31 and 38.5 samples of group delay
    CHECK(worst_fold2 < -60.0 && worst_fold4 < -60.0);
    // Changing the factor on the fly: no blow-up, output still finite and bounded.
    fw_osn_init(&g_os, 2);
    float peak = 0.0f;
    for (int i = 0; i < 4000; ++i) {
        if (i == 2000) fw_osn_set_factor(&g_os, 4);
        float up[FW_OS_MAX_FACTOR];
        fw_osn_up(&g_os, (float)sin(0.05 * i), up);
        peak = fmaxf(peak, fabsf(fw_osn_down(&g_os, up)));
    }
    CHECK(isfinite(peak) && peak < 1.5f);
}
