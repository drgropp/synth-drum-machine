#include "dsp/oversample.h"

#include <math.h>
#include <string.h>

static float k_h[FW_OS_TAPS];        // full kernel
static float k_side[FW_OS_PHASE];    // the nonzero side taps h[0], h[2], ... h[126]
static float k_centre;               // h[63] (0.5)
static int k_h_ready = 0;

// Zeroth-order modified Bessel function (series), for the Kaiser window.
static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 50; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

// Build the half-band kernel once. Called from fw_os_init (setup time,
// before the audio thread runs), never from the audio path.
static void build_kernel(void) {
    if (k_h_ready) return;
    const int c = (FW_OS_TAPS - 1) / 2;
    const double pi = 3.14159265358979323846;
    double sum = 0.0;
    double h[FW_OS_TAPS];
    for (int i = 0; i < FW_OS_TAPS; ++i) {
        const int k = i - c;
        const double x = 0.5 * k;
        const double sinc = k == 0 ? 1.0 : sin(pi * x) / (pi * x);
        const double r = (double)k / c;
        const double w = bessel_i0(FW_OS_KAISER_BETA * sqrt(1.0 - r * r)) / bessel_i0(FW_OS_KAISER_BETA);
        h[i] = 0.5 * sinc * w;
        // Exact zeros at even offsets from centre (half-band property).
        if (k != 0 && (k % 2) == 0) h[i] = 0.0;
        sum += h[i];
    }
    for (int i = 0; i < FW_OS_TAPS; ++i) k_h[i] = (float)(h[i] / sum);
    // Centre index 63 is odd, so the nonzero side taps sit at even indices.
    for (int j = 0; j < FW_OS_PHASE; ++j) k_side[j] = k_h[2 * j];
    k_centre = k_h[c];
    k_h_ready = 1;
}

const float* fw_os_kernel(void) {
    build_kernel();
    return k_h;
}

static void line_reset(FwFirLine* l) {
    memset(l->hist, 0, sizeof l->hist);
    l->pos = 0;
}

static void line_push(FwFirLine* l, float x) {
    l->pos = l->pos == 0 ? FW_OS_PHASE - 1 : l->pos - 1;
    l->hist[l->pos] = x;
    l->hist[l->pos + FW_OS_PHASE] = x;
}

// x[j] = sample j steps ago (0 = newest).
static const float* line_window(const FwFirLine* l) { return l->hist + l->pos; }

// Dot product with the side taps; four accumulators so it pipelines.
static float side_fir(const float* x) {
    float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    for (int j = 0; j < FW_OS_PHASE; j += 4) {
        a0 += k_side[j] * x[j];
        a1 += k_side[j + 1] * x[j + 1];
        a2 += k_side[j + 2] * x[j + 2];
        a3 += k_side[j + 3] * x[j + 3];
    }
    return (a0 + a1) + (a2 + a3);
}

void fw_os_init(FwOversampler2x* os) {
    build_kernel();
    line_reset(&os->up);
    line_reset(&os->down_a);
    line_reset(&os->down_b);
}

void fw_os_up(FwOversampler2x* os, float x, float out2[2]) {
    // Zero-stuffing halves the level, so the interpolator has gain 2.
    line_push(&os->up, x);
    const float* w = line_window(&os->up);
    out2[0] = 2.0f * side_fir(w);
    out2[1] = 2.0f * k_centre * w[FW_OS_DELAY];
}

float fw_os_down(FwOversampler2x* os, const float in2[2]) {
    line_push(&os->down_a, in2[0]);
    line_push(&os->down_b, in2[1]);
    return side_fir(line_window(&os->down_b)) + k_centre * line_window(&os->down_a)[FW_OS_DELAY];
}
