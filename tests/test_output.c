#include <math.h>
#include <stdlib.h>

#include "dsp/output.h"
#include "dsp/oversample.h"
#include "test.h"
#include "test_util.h"

#define SR 48000

void test_soft_limit_curve(void) {
    // Transparent below the knee.
    CHECK(fw_soft_limit(0.5f) == 0.5f);
    CHECK(fw_soft_limit(-0.7f) == -0.7f);
    // Bounded by the ceiling, monotonic, odd, continuous slope at the knee.
    float prev = -10.0f;
    int mono = 1, bounded = 1;
    for (int i = -2000; i <= 2000; ++i) {
        float x = i * 0.01f;
        float y = fw_soft_limit(x);
        if (y < prev - 1e-6f) mono = 0; // allow 1-ulp float noise
        if (fabsf(y) > FW_OUT_CEILING) bounded = 0;
        prev = y;
    }
    CHECK(mono);
    CHECK(bounded);
    CHECK(fw_soft_limit(-3.0f) == -fw_soft_limit(3.0f));
    float k = FW_OUT_KNEE, e = 1e-3f;
    float slope = (fw_soft_limit(k + e) - fw_soft_limit(k)) / e;
    CHECK_NEAR(slope, 1.0, 0.01);
}

void test_oversampler(void) {
    // The kernel is a proper half-band: unity DC, centre 0.5, even taps 0.
    const float* h = fw_os_kernel();
    double sum = 0;
    for (int i = 0; i < FW_OS_TAPS; ++i) sum += h[i];
    CHECK_NEAR(sum, 1.0, 1e-6);
    CHECK_NEAR(h[(FW_OS_TAPS - 1) / 2], 0.5, 0.01);
    CHECK(h[(FW_OS_TAPS - 1) / 2 + 2] == 0.0f);

    // Up then down: a 1 kHz sine passes at unity gain.
    FwOversampler2x os;
    fw_os_init(&os);
    const int n = 8192;
    float* y = (float*)malloc(sizeof(float) * n);
    float* up = (float*)malloc(sizeof(float) * n * 2);
    for (int i = 0; i < n; ++i) {
        float x = sinf(2.0f * 3.14159265f * 1000.0f * i / SR);
        float u[2];
        fw_os_up(&os, x, u);
        up[2 * i] = u[0];
        up[2 * i + 1] = u[1];
        y[i] = fw_os_down(&os, u);
    }
    CHECK_NEAR(tu_dft_mag(y + 512, n - 512, 1000.0, SR), 1.0, 0.005);
    // Passband is flat to 20 kHz (within 0.1 dB), for a sine at 18 kHz.
    fw_os_init(&os);
    for (int i = 0; i < n; ++i) {
        float x = sinf(2.0f * 3.14159265f * 18000.0f * i / SR);
        float u[2];
        fw_os_up(&os, x, u);
        y[i] = fw_os_down(&os, u);
    }
    CHECK_NEAR(20.0 * log10(tu_dft_mag(y + 512, n - 512, 18000.0, SR)), 0.0, 0.1);

    // Upsampled 10 kHz sine: the zero-stuffing image at 48 - 10 = 38 kHz is
    // suppressed > 60 dB.
    fw_os_init(&os);
    for (int i = 0; i < n; ++i) {
        float u[2];
        fw_os_up(&os, sinf(2.0f * 3.14159265f * 10000.0f * i / SR), u);
        up[2 * i] = u[0];
        up[2 * i + 1] = u[1];
    }
    double sig = tu_dft_mag(up + 512, 2 * n - 512, 10000.0, 2.0 * SR);
    double img = tu_dft_mag(up + 512, 2 * n - 512, 38000.0, 2.0 * SR);
    CHECK(20.0 * log10(img / sig) < -60.0);

    // Decimation: a 2x-rate tone at 36 kHz (which would alias to 12 kHz)
    // is suppressed > 60 dB.
    fw_os_init(&os);
    for (int i = 0; i < n; ++i) {
        float in2[2] = {sinf(2.0f * 3.14159265f * 36000.0f * (2 * i) / (2 * SR)),
                        sinf(2.0f * 3.14159265f * 36000.0f * (2 * i + 1) / (2 * SR))};
        y[i] = fw_os_down(&os, in2);
    }
    CHECK(20.0 * log10(tu_dft_mag(y + 512, n - 512, 12000.0, SR)) < -60.0);
    free(y);
    free(up);
}

static void make_out(FwOutput* o, TestSrc* l) {
    fw_output_init(o, NULL, (float)SR);
    fw_set_input(&o->m, FW_OUT_IN_L, l->buf); // R stays normalled to L
}

typedef struct {
    TestSrc src;
    double phase, inc;
    float amp, dc;
} Feed;

static void feed_block(void* user, int off) {
    (void)off;
    Feed* f = (Feed*)user;
    for (int i = 0; i < FW_BLOCK; ++i) {
        f->src.buf[i] = f->dc + f->amp * (float)sin(f->phase);
        f->phase += f->inc;
    }
}

void test_output_stage(void) {
    FwOutput o;
    const int n = SR;
    float* y = (float*)malloc(sizeof(float) * n);

    // DC is removed.
    Feed f = {{{0}}, 0.0, 0.0, 0.0f, 3.0f};
    make_out(&o, &f.src);
    tu_render(&o.m, FW_OUT_OUT_L, y, n, feed_block, &f);
    CHECK(fabsf(y[n - 1]) < 1e-3f);

    // 10 Vpp sine at 1 kHz -> -6 dBFS (0.5 peak), unlimited.
    Feed g = {{{0}}, 0.0, 2.0 * 3.14159265358979 * 1000.0 / SR, 5.0f, 0.0f};
    make_out(&o, &g.src);
    tu_render(&o.m, FW_OUT_OUT_L, y, n, feed_block, &g);
    CHECK_NEAR(tu_dft_mag(y + 4800, n - 4800, 1000.0, SR), 0.5, 0.005);
    // R is normalled to L.
    CHECK(o.m.out[FW_OUT_OUT_R][10] == o.m.out[FW_OUT_OUT_L][10]);
    float pl, pr, pre;
    fw_output_take_peaks(&o, &pl, &pr, &pre);
    CHECK_NEAR(pl, 0.5, 0.01);
    CHECK_NEAR(pr, 0.5, 0.01);
    fw_output_take_peaks(&o, &pl, &pr, &pre); // read-and-reset
    CHECK(pl == 0.0f);

    // A huge input (+20 dB over full scale) is held under the ceiling.
    Feed h = {{{0}}, 0.0, 2.0 * 3.14159265358979 * 9000.0 / SR, 100.0f, 0.0f};
    make_out(&o, &h.src);
    tu_render(&o.m, FW_OUT_OUT_L, y, n, feed_block, &h);
    CHECK(tu_all_finite(y, n));
    CHECK(tu_peak(y + 4800, n - 4800) <= 1.0f);
    fw_output_take_peaks(&o, &pl, &pr, &pre);
    CHECK(pre > 1.0f); // meter shows the limiter is working

    // LEVEL knob at minimum mutes.
    make_out(&o, &g.src);
    fw_param_set_value(&o.m.params[FW_OUT_P_LEVEL], 0.0f);
    fw_param_snap(&o.m.params[FW_OUT_P_LEVEL]);
    tu_render(&o.m, FW_OUT_OUT_L, y, 4800, feed_block, &g);
    CHECK(tu_peak(y, 4800) == 0.0f);
    free(y);
}

// Alias power of a limited tone: DFT power at the folded frequencies of
// harmonics 2..40 above Nyquist that land away from true harmonics.
static double limiter_alias_power(const float* y, int len, double f0) {
    double p = 0.0;
    for (int k = 2; k <= 40; ++k) {
        double f = k * f0;
        if (f < SR / 2.0) continue;
        double fa = fmod(f, (double)SR);
        if (fa > SR / 2.0) fa = SR - fa;
        double nearest = round(fa / f0) * f0;
        if (fabs(fa - nearest) < 100.0 || fa < 100.0 || fa > 20000.0) continue;
        double m = tu_dft_mag(y, len, fa, SR);
        p += m * m;
    }
    return p;
}

void test_output_limiter_aliasing(void) {
    // Same tone, same curve: limiter run at 2x (the output module) versus
    // the bare curve at 1x. Oversampling must cut the audible aliasing a lot.
    const double f0 = 3730.0;
    const int n = 32768, skip = 4800;
    float* y2x = (float*)malloc(sizeof(float) * n);
    float* y1x = (float*)malloc(sizeof(float) * n);
    FwOutput o;
    Feed f = {{{0}}, 0.0, 2.0 * 3.14159265358979 * f0 / SR, 15.0f, 0.0f}; // 1.5x full scale
    make_out(&o, &f.src);
    tu_render(&o.m, FW_OUT_OUT_L, y2x, n, feed_block, &f);
    for (int i = 0; i < n; ++i) y1x[i] = fw_soft_limit(1.5f * (float)sin(2.0 * 3.14159265358979 * f0 * i / SR));
    double a2 = limiter_alias_power(y2x + skip, n - skip, f0);
    double a1 = limiter_alias_power(y1x + skip, n - skip, f0);
    double fund = tu_dft_mag(y2x + skip, n - skip, f0, SR);
    double improvement = 10.0 * log10(a1 / a2);
    double alias_db = 10.0 * log10(a2 / (fund * fund));
    printf("    limiter aliasing: %.1f dB below fundamental, %.1f dB better than 1x\n", -alias_db, improvement);
    CHECK(improvement > 20.0);
    CHECK(alias_db < -60.0);
    free(y2x);
    free(y1x);
}
