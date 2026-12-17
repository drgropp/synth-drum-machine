#include "dsp/blep.h"

#include <math.h>

#define RES 512 // table points per sample
#define TAB (FW_BLEP_HIGH_H * RES + 2)

// u = |x| in [0, H]: s_neg[u] = S(-u) (the band-limited step before the
// corner), i_neg[u] = its integral from -H to -u (the ramp residual).
static float s_neg[TAB], i_neg[TAB];
static int ready = 0;

#define KAISER_BETA 5.0
#define CUT 0.9 // the sinc's cutoff, a little under Nyquist

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 50; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

// A Kaiser-windowed sinc over the 6 samples. Chosen by measurement (a saw
// at 2349 Hz, tests/test_vco.c): aliases landing below 15 kHz 36 dB lower
// than with the 2-sample kernel, and brighter too (-0.8 dB at 14 kHz,
// against -2.5 dB).
static double kernel(double x) {
    const double pi = 3.14159265358979323846;
    const double h = FW_BLEP_HIGH_H;
    if (fabs(x) >= h) return 0.0;
    const double a = pi * CUT * x;
    const double sinc = x == 0.0 ? 1.0 : sin(a) / a;
    const double r = x / h;
    return sinc * bessel_i0(KAISER_BETA * sqrt(1.0 - r * r)) / bessel_i0(KAISER_BETA);
}

void fw_blep_init(void) {
    if (ready) return;
    // Integrate on a fine grid from -H, in double; normalise the area to 1.
    const int sub = 16;
    const int n = FW_BLEP_HIGH_H * RES * sub; // -H .. 0
    const double dx = 1.0 / (RES * sub);
    double total = 0.0;
    for (int i = 0; i < 2 * n; ++i) total += 0.5 * (kernel(-FW_BLEP_HIGH_H + i * dx) + kernel(-FW_BLEP_HIGH_H + (i + 1) * dx)) * dx;
    double s = 0.0, integ = 0.0;
    for (int i = 0; i <= n; ++i) {
        if (i % sub == 0) {
            const int u = FW_BLEP_HIGH_H * RES - i / sub; // u = -x in table steps
            s_neg[u] = (float)(s / total);
            i_neg[u] = (float)(integ / total);
        }
        const double x0 = -FW_BLEP_HIGH_H + i * dx;
        const double ds = 0.5 * (kernel(x0) + kernel(x0 + dx)) * dx;
        integ += (s + 0.5 * ds) * dx;
        s += ds;
    }
    s_neg[TAB - 1] = s_neg[TAB - 2] = 0.0f;
    i_neg[TAB - 1] = i_neg[TAB - 2] = 0.0f;
    // With the area normalised, S(0) = 0.5 exactly by symmetry.
    ready = 1;
}

int fw_blep_half_width(FwBlepKind k) { return k == FW_BLEP_HIGH ? FW_BLEP_HIGH_H : 1; }

static inline float lookup(const float* t, float u) {
    const float p = u * RES;
    if (!(p < (float)(FW_BLEP_HIGH_H * RES))) return 0.0f; // (also NaN)
    const int i = (int)p;
    const float f = p - (float)i;
    return t[i] + (t[i + 1] - t[i]) * f;
}

float fw_blep_step(FwBlepKind k, float x, int after) {
    const float u = fabsf(x);
    if (k == FW_BLEP_LINEAR) {
        if (u >= 1.0f) return 0.0f;
        const float a = 1.0f - u;
        const float s = 0.5f * a * a; // S(-u)
        return after ? -s : s;
    }
    const float s = lookup(s_neg, u);
    return after ? -s : s;
}

float fw_blep_ramp(FwBlepKind k, float x) {
    const float u = fabsf(x);
    if (k == FW_BLEP_LINEAR) {
        if (u >= 1.0f) return 0.0f;
        const float a = 1.0f - u;
        return a * a * a * (1.0f / 6.0f);
    }
    return lookup(i_neg, u);
}
