#include "test_util.h"

#include <math.h>
#include <stdlib.h>

void tu_render(FwModule* m, int out, float* dst, int total, void (*before_block)(void*, int), void* user) {
    int off = 0;
    while (off < total) {
        int n = total - off < FW_BLOCK ? total - off : FW_BLOCK;
        if (before_block) before_block(user, off);
        fw_module_process(m, n);
        for (int i = 0; i < n; ++i) dst[off + i] = m->out[out][i];
        off += n;
    }
}

double tu_rms(const float* x, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
    return sqrt(s / n);
}

double tu_mean(const float* x, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += x[i];
    return s / n;
}

float tu_peak(const float* x, int n) {
    float p = 0.0f;
    for (int i = 0; i < n; ++i) p = fabsf(x[i]) > p ? fabsf(x[i]) : p;
    return p;
}

int tu_all_finite(const float* x, int n) {
    for (int i = 0; i < n; ++i)
        if (!isfinite(x[i])) return 0;
    return 1;
}

int tu_rising_crossings(const float* x, int n) {
    int c = 0;
    for (int i = 1; i < n; ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) ++c;
    return c;
}

double tu_dft_mag(const float* x, int n, double hz, double sr) {
    double re = 0.0, im = 0.0, wsum = 0.0;
    const double w0 = 2.0 * 3.14159265358979323846 * hz / sr;
    for (int i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * cos(2.0 * 3.14159265358979323846 * i / (n - 1));
        re += x[i] * w * cos(w0 * i);
        im -= x[i] * w * sin(w0 * i);
        wsum += w;
    }
    return 2.0 * sqrt(re * re + im * im) / wsum;
}

typedef struct {
    TestSrc src;
    double phase, inc;
    float amp;
} SineFeed;

static void sine_block(void* user, int off) {
    (void)off;
    SineFeed* f = (SineFeed*)user;
    for (int i = 0; i < FW_BLOCK; ++i) {
        f->src.buf[i] = f->amp * (float)sin(f->phase);
        f->phase += f->inc;
    }
}

double tu_sine_gain(FwModule* m, int in, int out, double hz, float amp) {
    const int total = 48000 / 2, settle = 48000 / 4;
    float* y = (float*)malloc(sizeof(float) * total);
    SineFeed f = {{{0}}, 0.0, 2.0 * 3.14159265358979323846 * hz / m->sample_rate, amp};
    m->in[in] = f.src.buf;
    tu_render(m, out, y, total, sine_block, &f);
    double r = tu_rms(y + settle, total - settle) / (amp / sqrt(2.0));
    free(y);
    return r;
}
