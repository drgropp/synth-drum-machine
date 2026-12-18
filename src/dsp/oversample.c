#include "dsp/oversample.h"

#include <math.h>
#include <string.h>

#include "dsp/simd.h"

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

// ---------------------------------------------------------------- the 6a stages
//
// Two half-band designs built the same way: stage A (1x <-> 2x, 63 taps) and
// stage B (2x <-> 4x, 31 taps).

typedef struct {
    int taps, phase, delay;
    double beta;
    float* h;
    float* side;
    float centre;
    int ready;
} HalfBand;

static float ka_h[FW_OSA_TAPS], ka_side[FW_OSA_PHASE];
static float kb_h[FW_OS2_TAPS], kb_side[FW_OS2_PHASE];
static HalfBand g_hb_a = {FW_OSA_TAPS, FW_OSA_PHASE, FW_OSA_DELAY, FW_OSA_KAISER_BETA, ka_h, ka_side, 0.0f, 0};
static HalfBand g_hb_b = {FW_OS2_TAPS, FW_OS2_PHASE, FW_OS2_DELAY, FW_OS2_KAISER_BETA, kb_h, kb_side, 0.0f, 0};

static void build_hb(HalfBand* b) {
    if (b->ready) return;
    const int c = (b->taps - 1) / 2;
    const double pi = 3.14159265358979323846;
    double h[FW_OSA_TAPS], sum = 0.0;
    for (int i = 0; i < b->taps; ++i) {
        const int k = i - c;
        const double x = 0.5 * k;
        const double sinc = k == 0 ? 1.0 : sin(pi * x) / (pi * x);
        const double r = (double)k / c;
        h[i] = 0.5 * sinc * bessel_i0(b->beta * sqrt(1.0 - r * r)) / bessel_i0(b->beta);
        if (k != 0 && (k % 2) == 0) h[i] = 0.0;
        sum += h[i];
    }
    for (int i = 0; i < b->taps; ++i) b->h[i] = (float)(h[i] / sum);
    for (int j = 0; j < b->phase; ++j) b->side[j] = b->h[2 * j];
    b->centre = b->h[c];
    b->ready = 1;
}

const float* fw_osa_kernel(void) {
    build_hb(&g_hb_a);
    return ka_h;
}

const float* fw_os2_kernel(void) {
    build_hb(&g_hb_b);
    return kb_h;
}

// A delay line of `phase` samples, stored twice so a window is contiguous.
static inline float* hb_push(float* hist, int* pos, int phase, float x) {
    *pos = *pos == 0 ? phase - 1 : *pos - 1;
    hist[*pos] = x;
    hist[*pos + phase] = x;
    return hist + *pos;
}

static inline float hb_side(const HalfBand* b, const float* x) {
    float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    for (int j = 0; j < b->phase; j += 4) {
        a0 += b->side[j] * x[j];
        a1 += b->side[j + 1] * x[j + 1];
        a2 += b->side[j + 2] * x[j + 2];
        a3 += b->side[j + 3] * x[j + 3];
    }
    return (a0 + a1) + (a2 + a3);
}

#define PUSH_A(l, x) hb_push((l)->hist, &(l)->pos, FW_OSA_PHASE, (x))
#define PUSH_B(l, x) hb_push((l)->hist, &(l)->pos, FW_OS2_PHASE, (x))

static void reset_stage2(FwOversampler* os) {
    memset(&os->b_up, 0, sizeof os->b_up);
    memset(&os->b_down_a, 0, sizeof os->b_down_a);
    memset(&os->b_down_b, 0, sizeof os->b_down_b);
}

void fw_osn_init(FwOversampler* os, int factor) {
    build_hb(&g_hb_a);
    build_hb(&g_hb_b);
    memset(&os->a_up, 0, sizeof os->a_up);
    memset(&os->a_down_a, 0, sizeof os->a_down_a);
    memset(&os->a_down_b, 0, sizeof os->a_down_b);
    reset_stage2(os);
    os->factor = factor == 4 ? 4 : 2;
}

void fw_osn_set_factor(FwOversampler* os, int factor) {
    factor = factor == 4 ? 4 : 2;
    if (factor == os->factor) return;
    reset_stage2(os);
    os->factor = factor;
}

static inline void up_a(FwOversampler* os, float x, float* y) {
    const float* w = PUSH_A(&os->a_up, x);
    y[0] = 2.0f * hb_side(&g_hb_a, w);
    y[1] = 2.0f * g_hb_a.centre * w[FW_OSA_DELAY];
}

static inline float down_a(FwOversampler* os, const float* in) {
    const float* wa = PUSH_A(&os->a_down_a, in[0]);
    const float* wb = PUSH_A(&os->a_down_b, in[1]);
    return hb_side(&g_hb_a, wb) + g_hb_a.centre * wa[FW_OSA_DELAY];
}

void fw_osn_up(FwOversampler* os, float x, float* out) {
    if (os->factor == 2) {
        up_a(os, x, out);
        return;
    }
    float y[2];
    up_a(os, x, y);
    for (int i = 0; i < 2; ++i) {
        const float* w = PUSH_B(&os->b_up, y[i]);
        out[2 * i] = 2.0f * hb_side(&g_hb_b, w);
        out[2 * i + 1] = 2.0f * g_hb_b.centre * w[FW_OS2_DELAY];
    }
}

float fw_osn_down(FwOversampler* os, const float* in) {
    if (os->factor == 2) return down_a(os, in);
    float y[2];
    for (int i = 0; i < 2; ++i) {
        const float* wa = PUSH_B(&os->b_down_a, in[2 * i]);
        const float* wb = PUSH_B(&os->b_down_b, in[2 * i + 1]);
        y[i] = hb_side(&g_hb_b, wb) + g_hb_b.centre * wa[FW_OS2_DELAY];
    }
    return down_a(os, y);
}

static float measure_latency(int factor) {
    FwOversampler os;
    fw_osn_init(&os, factor);
    double num = 0.0, den = 0.0;
    for (int i = 0; i < 256; ++i) {
        float up[FW_OS_MAX_FACTOR];
        fw_osn_up(&os, i == 0 ? 1.0f : 0.0f, up);
        const double y = fw_osn_down(&os, up);
        num += i * y, den += y;
    }
    return (float)(num / den);
}

float fw_osn_latency(int factor) {
    static float lat2 = -1.0f, lat4 = -1.0f;
    if (factor == 4) {
        if (lat4 < 0.0f) lat4 = measure_latency(4);
        return lat4;
    }
    if (lat2 < 0.0f) lat2 = measure_latency(2);
    return lat2;
}

// ---------------------------------------------------------------- four at once (7a)


// Re-base a voice's window (newest first at hist[pos]) into lane `lane`.
static void gather_line(float (*dst)[4], int phase, const float* hist, int pos, int lane) {
    for (int k = 0; k < phase; ++k) dst[k][lane] = dst[k + phase][lane] = hist[pos + k];
}

static void scatter_line(float* hist, int* pos, const float (*src)[4], int phase, int at, int lane) {
    for (int k = 0; k < 2 * phase; ++k) hist[k] = src[k][lane];
    *pos = at;
}

void fw_osn4_gather(FwOversampler4* o, FwOversampler* const v[4]) {
    for (int l = 0; l < 4; ++l) {
        const FwOversampler* s = v[l];
        gather_line(o->a_up.hist, FW_OSA_PHASE, s->a_up.hist, s->a_up.pos, l);
        gather_line(o->a_down_a.hist, FW_OSA_PHASE, s->a_down_a.hist, s->a_down_a.pos, l);
        gather_line(o->a_down_b.hist, FW_OSA_PHASE, s->a_down_b.hist, s->a_down_b.pos, l);
        gather_line(o->b_up.hist, FW_OS2_PHASE, s->b_up.hist, s->b_up.pos, l);
        gather_line(o->b_down_a.hist, FW_OS2_PHASE, s->b_down_a.hist, s->b_down_a.pos, l);
        gather_line(o->b_down_b.hist, FW_OS2_PHASE, s->b_down_b.hist, s->b_down_b.pos, l);
    }
    o->a_up.pos = o->a_down_a.pos = o->a_down_b.pos = 0;
    o->b_up.pos = o->b_down_a.pos = o->b_down_b.pos = 0;
    o->factor = v[0]->factor;
}

void fw_osn4_scatter(const FwOversampler4* o, FwOversampler* const v[4]) {
    for (int l = 0; l < 4; ++l) {
        FwOversampler* s = v[l];
        scatter_line(s->a_up.hist, &s->a_up.pos, (const float (*)[4])o->a_up.hist, FW_OSA_PHASE, o->a_up.pos, l);
        scatter_line(s->a_down_a.hist, &s->a_down_a.pos, (const float (*)[4])o->a_down_a.hist, FW_OSA_PHASE,
                     o->a_down_a.pos, l);
        scatter_line(s->a_down_b.hist, &s->a_down_b.pos, (const float (*)[4])o->a_down_b.hist, FW_OSA_PHASE,
                     o->a_down_b.pos, l);
        scatter_line(s->b_up.hist, &s->b_up.pos, (const float (*)[4])o->b_up.hist, FW_OS2_PHASE, o->b_up.pos, l);
        scatter_line(s->b_down_a.hist, &s->b_down_a.pos, (const float (*)[4])o->b_down_a.hist, FW_OS2_PHASE,
                     o->b_down_a.pos, l);
        scatter_line(s->b_down_b.hist, &s->b_down_b.pos, (const float (*)[4])o->b_down_b.hist, FW_OS2_PHASE,
                     o->b_down_b.pos, l);
    }
}

static inline float* hb_push4(float (*hist)[4], int* pos, int phase, FwV4 x) {
    *pos = *pos == 0 ? phase - 1 : *pos - 1;
    fw_v4_store(hist[*pos], x);
    fw_v4_store(hist[*pos + phase], x);
    return hist[*pos];
}

// hb_side on four lanes: the same four accumulators, the same order.
static inline FwV4 hb_side4(const HalfBand* b, const float* x) {
    FwV4 a0 = fw_v4_set1(0.0f), a1 = a0, a2 = a0, a3 = a0;
    for (int j = 0; j < b->phase; j += 4) {
        a0 = fw_v4_add(a0, fw_v4_mul(fw_v4_set1(b->side[j]), fw_v4_load(x + 4 * j)));
        a1 = fw_v4_add(a1, fw_v4_mul(fw_v4_set1(b->side[j + 1]), fw_v4_load(x + 4 * (j + 1))));
        a2 = fw_v4_add(a2, fw_v4_mul(fw_v4_set1(b->side[j + 2]), fw_v4_load(x + 4 * (j + 2))));
        a3 = fw_v4_add(a3, fw_v4_mul(fw_v4_set1(b->side[j + 3]), fw_v4_load(x + 4 * (j + 3))));
    }
    return fw_v4_add(fw_v4_add(a0, a1), fw_v4_add(a2, a3));
}

static inline void up_a4(FwOversampler4* o, FwV4 x, FwV4* y) {
    const float* w = hb_push4(o->a_up.hist, &o->a_up.pos, FW_OSA_PHASE, x);
    y[0] = fw_v4_mul(fw_v4_set1(2.0f), hb_side4(&g_hb_a, w));
    y[1] = fw_v4_mul(fw_v4_set1(2.0f * g_hb_a.centre), fw_v4_load(w + 4 * FW_OSA_DELAY));
}

static inline FwV4 down_a4(FwOversampler4* o, const FwV4* in) {
    const float* wa = hb_push4(o->a_down_a.hist, &o->a_down_a.pos, FW_OSA_PHASE, in[0]);
    const float* wb = hb_push4(o->a_down_b.hist, &o->a_down_b.pos, FW_OSA_PHASE, in[1]);
    return fw_v4_add(hb_side4(&g_hb_a, wb), fw_v4_mul(fw_v4_set1(g_hb_a.centre), fw_v4_load(wa + 4 * FW_OSA_DELAY)));
}

void fw_osn4_up(FwOversampler4* o, const float* x, float* out) {
    FwV4 y[2];
    up_a4(o, fw_v4_load(x), y);
    if (o->factor == 2) {
        fw_v4_store(out, y[0]);
        fw_v4_store(out + 4, y[1]);
        return;
    }
    for (int i = 0; i < 2; ++i) {
        const float* w = hb_push4(o->b_up.hist, &o->b_up.pos, FW_OS2_PHASE, y[i]);
        fw_v4_store(out + 4 * (2 * i), fw_v4_mul(fw_v4_set1(2.0f), hb_side4(&g_hb_b, w)));
        fw_v4_store(out + 4 * (2 * i + 1), fw_v4_mul(fw_v4_set1(2.0f * g_hb_b.centre), fw_v4_load(w + 4 * FW_OS2_DELAY)));
    }
}

void fw_osn4_down(FwOversampler4* o, const float* in, float* y_out) {
    FwV4 y[2];
    if (o->factor == 2) {
        y[0] = fw_v4_load(in), y[1] = fw_v4_load(in + 4);
        fw_v4_store(y_out, down_a4(o, y));
        return;
    }
    for (int i = 0; i < 2; ++i) {
        const float* wa = hb_push4(o->b_down_a.hist, &o->b_down_a.pos, FW_OS2_PHASE, fw_v4_load(in + 4 * (2 * i)));
        const float* wb = hb_push4(o->b_down_b.hist, &o->b_down_b.pos, FW_OS2_PHASE, fw_v4_load(in + 4 * (2 * i + 1)));
        y[i] = fw_v4_add(hb_side4(&g_hb_b, wb), fw_v4_mul(fw_v4_set1(g_hb_b.centre), fw_v4_load(wa + 4 * FW_OS2_DELAY)));
    }
    fw_v4_store(y_out, down_a4(o, y));
}
