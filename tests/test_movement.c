// Milestone 5 modulation modules: LFO, CLOCK DIV, SAMPLE & HOLD, QUANTIZER
// (with built-in and file scales).

#include <math.h>
#include <string.h>

#include "dsp/clock_div.h"
#include "dsp/dsp_math.h"
#include "dsp/lfo.h"
#include "dsp/quantizer.h"
#include "dsp/sample_hold.h"
#include "io/scale_file.h"
#include "test.h"
#include "test_util.h"

#define SR 48000.0f

// Inputs computed per sample by a callback; outputs gathered into arrays.
typedef void (*InputFn)(void* user, int64_t t, float* in);
static void drive(FwModule* m, int64_t total, InputFn fn, void* user, float** outs, int n_outs) {
    static float in[FW_MAX_IN][FW_BLOCK];
    for (int i = 0; i < m->cls->n_in && fn; ++i) fw_set_input(m, i, in[i]);
    for (int64_t t0 = 0; t0 < total; t0 += FW_BLOCK) {
        const int n = (int)(total - t0 < FW_BLOCK ? total - t0 : FW_BLOCK);
        for (int s = 0; s < n && fn; ++s) {
            float v[FW_MAX_IN] = {0};
            fn(user, t0 + s, v);
            for (int i = 0; i < m->cls->n_in; ++i) in[i][s] = v[i];
        }
        fw_module_process(m, n);
        for (int o = 0; o < n_outs; ++o)
            if (outs[o]) memcpy(outs[o] + t0, m->out[o], sizeof(float) * (size_t)n);
    }
}

static float pulse(int64_t t, int64_t period, int64_t offset) {
    return t >= offset && (t - offset) % period < 96 ? 10.0f : 0.0f;
}

// Rising edges above 2 V.
static int edges(const float* x, int n, int64_t* at, int max) {
    int k = 0, high = 0;
    for (int i = 0; i < n; ++i) {
        const int h = x[i] > 2.0f;
        if (h && !high) {
            if (at && k < max) at[k] = i;
            ++k;
        }
        high = h;
    }
    return k;
}

static void set(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

// ---------------------------------------------------------------- LFO

static float g_buf[8][1 << 20]; // 21.8 s each

void test_lfo_frequency_and_shapes(void) {
    static FwLfo l;
    fw_lfo_init(&l, "LFO", SR, 1);
    set(&l.m, FW_LFO_P_RATE, 2.0f);
    float* out[1] = {g_buf[0]};
    drive(&l.m, (int64_t)(4 * SR), NULL, NULL, out, 1);
    // 2 Hz for 4 s: 8 cycles, ~+/-5 V, the energy at 2 Hz.
    CHECK(tu_rising_crossings(g_buf[0], (int)(4 * SR)) >= 7 && tu_rising_crossings(g_buf[0], (int)(4 * SR)) <= 8);
    CHECK_NEAR(tu_peak(g_buf[0], (int)(4 * SR)), 5.0, 0.01);
    CHECK(tu_dft_mag(g_buf[0], (int)(4 * SR), 2.0, SR) > 10.0 * tu_dft_mag(g_buf[0], (int)(4 * SR), 4.0, SR));
    CHECK_NEAR(tu_mean(g_buf[0], (int)(4 * SR)), 0.0, 0.01);
    printf("    LFO 2 Hz sine: %d cycles in 4 s, peak %.3f V\n", tu_rising_crossings(g_buf[0], (int)(4 * SR)),
           tu_peak(g_buf[0], (int)(4 * SR)));

    // Pure shapes.
    CHECK_NEAR(fw_lfo_shape(FW_LFO_SINE, 0.25), 1.0, 1e-5);
    CHECK_NEAR(fw_lfo_shape(FW_LFO_TRI, 0.0), 0.0, 1e-6);
    CHECK_NEAR(fw_lfo_shape(FW_LFO_TRI, 0.25), 1.0, 1e-6);
    CHECK_NEAR(fw_lfo_shape(FW_LFO_TRI, 0.75), -1.0, 1e-6);
    CHECK_NEAR(fw_lfo_shape(FW_LFO_SAW, 0.0), -1.0, 1e-6);
    CHECK_NEAR(fw_lfo_shape(FW_LFO_SAW, 0.5), 0.0, 1e-6);
    CHECK(fw_lfo_shape(FW_LFO_SQUARE, 0.49) == 1.0f && fw_lfo_shape(FW_LFO_SQUARE, 0.51) == -1.0f);

    // Square: 50% duty; unipolar 0..10 V.
    fw_lfo_init(&l, "LFO", SR, 1);
    set(&l.m, FW_LFO_P_RATE, 4.0f);
    set(&l.m, FW_LFO_P_SHAPE, FW_LFO_SQUARE);
    set(&l.m, FW_LFO_P_BIPOLAR, 0.0f);
    drive(&l.m, (int64_t)SR, NULL, NULL, out, 1);
    int high = 0;
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < (int)SR; ++i) {
        high += g_buf[0][i] > 5.0f;
        lo = fminf(lo, g_buf[0][i]), hi = fmaxf(hi, g_buf[0][i]);
    }
    CHECK_NEAR(high, SR / 2, 4);
    CHECK(lo == 0.0f && hi == 10.0f);

    // Rate CV: +1 V doubles the rate.
    fw_lfo_init(&l, "LFO", SR, 1);
    set(&l.m, FW_LFO_P_RATE, 2.0f);
    static float one[FW_BLOCK];
    for (int i = 0; i < FW_BLOCK; ++i) one[i] = 1.0f;
    fw_set_input(&l.m, FW_LFO_IN_RATE, one);
    drive(&l.m, (int64_t)(4 * SR), NULL, NULL, out, 1);
    CHECK(tu_rising_crossings(g_buf[0], (int)(4 * SR)) >= 15 && tu_rising_crossings(g_buf[0], (int)(4 * SR)) <= 16);

    // Random stepped: one value per cycle, different cycles differ; smooth: no jumps.
    fw_lfo_init(&l, "LFO", SR, 7);
    set(&l.m, FW_LFO_P_RATE, 10.0f);
    set(&l.m, FW_LFO_P_SHAPE, FW_LFO_RND_STEP);
    drive(&l.m, (int64_t)SR, NULL, NULL, out, 1);
    int changes = 0;
    for (int i = 1; i < (int)SR; ++i) changes += g_buf[0][i] != g_buf[0][i - 1];
    CHECK(changes >= 9 && changes <= 10);
    CHECK(tu_peak(g_buf[0], (int)SR) <= 5.0f);
    fw_lfo_init(&l, "LFO", SR, 7);
    set(&l.m, FW_LFO_P_RATE, 10.0f);
    set(&l.m, FW_LFO_P_SHAPE, FW_LFO_RND_SMOOTH);
    drive(&l.m, (int64_t)SR, NULL, NULL, out, 1);
    float max_step = 0;
    for (int i = 1; i < (int)SR; ++i) max_step = fmaxf(max_step, fabsf(g_buf[0][i] - g_buf[0][i - 1]));
    CHECK(max_step < 0.01f); // 10 V over 4800 samples at most, cosine-shaped
}

static void lfo_clock_in(void* user, int64_t t, float* in) {
    (void)user;
    in[FW_LFO_IN_CLOCK] = pulse(t, 24000, 1000);
    in[FW_LFO_IN_RESET] = t >= 1000 && t < 1096 ? 10.0f : 0.0f; // reset with the first pulse
}

void test_lfo_sync(void) {
    static FwLfo l;
    fw_lfo_init(&l, "LFO", SR, 1);
    set(&l.m, FW_LFO_P_SYNC, 1.0f);
    set(&l.m, FW_LFO_P_SHAPE, FW_LFO_SAW);
    set(&l.m, FW_LFO_P_DIV, 4); // 1 bar = 4 beats
    set(&l.m, FW_LFO_P_RATE, 0.1f); // (ignored once the tempo is known)
    const int64_t total = 1000 + 24000 * 41; // 120 BPM, 41 beats
    float* out[1] = {g_buf[0]};
    drive(&l.m, total, lfo_clock_in, NULL, out, 1);
    // On beat k (after the first pulse gives the tempo), phase = (k mod 4) / 4:
    // saw = -5, -2.5, 0, +2.5 V; checked one sample after each pulse.
    double worst = 0;
    for (int k = 2; k <= 40; ++k) {
        const float want = (float)(2.0 * (k % 4) / 4.0 - 1.0) * 5.0f;
        worst = fmax(worst, fabs(g_buf[0][1000 + 24000 * k + 1] - want));
    }
    printf("    LFO synced to 1 bar at 120 BPM: worst phase error over 40 beats %.4f V\n", worst);
    CHECK(worst < 0.01);
    // A cycle is a bar: the saw wraps once every 96000 samples.
    int64_t at[16];
    int nw = 0;
    for (int64_t i = 1000 + 24000 * 4; i < total - 1; ++i)
        if (g_buf[0][i + 1] < g_buf[0][i] - 5.0f && nw < 16) at[nw++] = i + 1;
    CHECK(nw >= 9);
    for (int k = 1; k < nw; ++k) CHECK(at[k] - at[k - 1] == 96000);
}

// ---------------------------------------------------------------- CLOCK DIV

typedef struct {
    int64_t reset_at, stop_at;
} DivIn;

static void div_in(void* user, int64_t t, float* in) {
    const DivIn* d = user;
    in[FW_CDIV_IN_CLOCK] = t < d->stop_at ? pulse(t, 1000, 0) : 0.0f;
    in[FW_CDIV_IN_RESET] = d->reset_at >= 0 && t >= d->reset_at && t < d->reset_at + 50 ? 10.0f : 0.0f;
}

void test_clock_div_ratios(void) {
    static FwClockDiv d;
    fw_clock_div_init(&d, "DIV", SR);
    DivIn in = {-1, 1 << 30};
    float* out[FW_CDIV_NUM_OUT];
    for (int o = 0; o < FW_CDIV_NUM_OUT; ++o) out[o] = g_buf[o];
    const int total = 48 * 1000; // 48 pulses, the last one's period complete
    drive(&d.m, total, div_in, &in, out, FW_CDIV_NUM_OUT);
    const int want[FW_CDIV_NUM_OUT] = {24, 16, 12, 6, 3, 95, 189};
    // (x2 / x4 need one measured period: the first pulse brings only itself.)
    for (int o = 0; o < FW_CDIV_NUM_OUT; ++o) {
        const int got = edges(g_buf[o], total, NULL, 0);
        if (got != want[o]) printf("    output %s: %d pulses, expected %d\n", d.m.cls->outputs[o].name, got, want[o]);
        CHECK(got == want[o]);
    }
    // Multiplied pulses are evenly spaced (exactly, for a steady clock).
    static int64_t at[256];
    const int n4 = edges(g_buf[FW_CDIV_OUT_X4], total, at, 256);
    int even = 1;
    for (int k = 2; k < n4 && k < 256; ++k) even &= at[k] - at[k - 1] == 250;
    CHECK(even);
    const int n2 = edges(g_buf[FW_CDIV_OUT_X2], total, at, 256);
    even = 1;
    for (int k = 2; k < n2 && k < 256; ++k) even &= at[k] - at[k - 1] == 500;
    CHECK(even);
    // /3 fires on pulses 0, 3, 6 ...; a reset makes the next pulse fire all.
    edges(g_buf[FW_CDIV_OUT_D3], total, at, 256);
    CHECK(at[0] == 0 && at[1] == 3000 && at[2] == 6000);
    fw_clock_div_init(&d, "DIV", SR);
    in.reset_at = 5500; // after pulse 5: the next one (6000) is "pulse 0" again
    in.stop_at = 15000;
    drive(&d.m, 20000, div_in, &in, out, FW_CDIV_NUM_OUT);
    edges(g_buf[FW_CDIV_OUT_D16], 20000, at, 256);
    CHECK(at[0] == 0 && at[1] == 6000);
    edges(g_buf[FW_CDIV_OUT_D3], 20000, at, 256);
    CHECK(at[0] == 0 && at[1] == 3000 && at[2] == 6000 && at[3] == 9000);
    // The clock stops after the pulse at 14000: its x4 pulses come, then nothing.
    CHECK(edges(g_buf[FW_CDIV_OUT_X4] + 14000, 1000, NULL, 0) == 4);
    CHECK(edges(g_buf[FW_CDIV_OUT_X4] + 15000, 5000, NULL, 0) == 0);
}

// ---------------------------------------------------------------- S&H

static void sh_in(void* user, int64_t t, float* in) {
    (void)user;
    in[FW_SH_IN] = (float)t * 0.001f;
    in[FW_SH_IN_TRIG] = pulse(t, 700, 100);
}

void test_sample_hold(void) {
    static FwSampleHold h;
    fw_sample_hold_init(&h, "S&H", SR, 3);
    float* out[1] = {g_buf[0]};
    drive(&h.m, 7000, sh_in, NULL, out, 1);
    int ok = 1;
    for (int k = 0; k < 9; ++k) {
        const int64_t t = 100 + 700 * k;
        ok &= g_buf[0][t] == (float)t * 0.001f && g_buf[0][t + 699 < 7000 ? t + 699 : 6999] == (float)t * 0.001f;
    }
    CHECK(ok);
    CHECK(g_buf[0][99] == 0.0f);
    // Unpatched input: its own noise, a new value per trigger, within +/-5 V.
    fw_sample_hold_init(&h, "S&H", SR, 3);
    static float trig[FW_BLOCK];
    float vals[20];
    int nv = 0;
    for (int b = 0; b < 20; ++b) {
        for (int s = 0; s < FW_BLOCK; ++s) trig[s] = s < 10 ? 10.0f : 0.0f;
        fw_set_input(&h.m, FW_SH_IN_TRIG, trig);
        fw_module_process(&h.m, FW_BLOCK);
        vals[nv++] = h.m.out[FW_SH_OUT][FW_BLOCK - 1];
    }
    int distinct = 1, inside = 1;
    for (int i = 0; i < nv; ++i) {
        inside &= fabsf(vals[i]) <= 5.0f;
        for (int j = 0; j < i; ++j) distinct &= vals[i] != vals[j];
    }
    CHECK(distinct && inside);
}

// ---------------------------------------------------------------- QUANTIZER

static float quant_once(FwQuantizer* q, float v) {
    static float in[FW_BLOCK];
    for (int s = 0; s < FW_BLOCK; ++s) in[s] = v;
    fw_set_input(&q->m, FW_QUANT_IN, in);
    fw_module_process(&q->m, FW_BLOCK);
    return q->m.out[FW_QUANT_OUT][FW_BLOCK - 1];
}

static float cents_of(float v) { return v * 1200.0f; }

void test_quantizer_builtin(void) {
    static FwQuantizer q;
    fw_quantizer_init(&q, "QUANT", SR); // major, root C
    CHECK_NEAR(cents_of(quant_once(&q, 0.0f)), 0.0, 0.01);
    fw_quantizer_init(&q, "QUANT", SR);
    CHECK_NEAR(cents_of(quant_once(&q, 180.0f / 1200.0f)), 200.0, 0.01); // -> D
    fw_quantizer_init(&q, "QUANT", SR);
    CHECK_NEAR(cents_of(quant_once(&q, 640.0f / 1200.0f)), 700.0, 0.01); // F# -> G (F is 500)
    fw_quantizer_init(&q, "QUANT", SR);
    CHECK_NEAR(cents_of(quant_once(&q, 1190.0f / 1200.0f)), 1200.0, 0.01); // B+90 -> C5
    fw_quantizer_init(&q, "QUANT", SR);
    CHECK_NEAR(cents_of(quant_once(&q, -150.0f / 1200.0f)), -100.0, 0.01); // -> B3
    // Root D, major: C# is a note, C isn't.
    fw_quantizer_init(&q, "QUANT", SR);
    set(&q.m, FW_QUANT_P_ROOT, 2);
    CHECK_NEAR(cents_of(quant_once(&q, 30.0f / 1200.0f)), 100.0, 0.01); // C+30 -> C# (B is 130 away)
    // Transpose by scale steps: C + 2 steps = E.
    fw_quantizer_init(&q, "QUANT", SR);
    set(&q.m, FW_QUANT_P_TRANSPOSE, 2);
    CHECK_NEAR(cents_of(quant_once(&q, 0.0f)), 400.0, 0.01);
    // Every built-in: every output is a scale pitch, and a sweep visits each degree.
    for (int b = 0; b < fw_scale_builtin_count(); ++b) {
        fw_quantizer_init(&q, "QUANT", SR);
        fw_quantizer_set_scale(&q, fw_scale_builtin(b));
        int visited[FW_SCALE_MAX] = {0}, all_in = 1;
        for (int c = -1200; c <= 2400; c += 7) {
            const float o = cents_of(quant_once(&q, (float)c / 1200.0f));
            const float r = fmodf(o + 12000.0f, 1200.0f);
            int found = 0;
            for (int d = 0; d < fw_scale_builtin(b)->n; ++d)
                if (fabsf(r - fw_scale_builtin(b)->deg[d]) < 0.01f) found = 1, visited[d] = 1;
            all_in &= found;
        }
        int all_visited = 1;
        for (int d = 0; d < fw_scale_builtin(b)->n; ++d) all_visited &= visited[d];
        CHECK(all_in && all_visited);
    }

    // Hysteresis: rising through the C/D midpoint switches above it, falling below.
    fw_quantizer_init(&q, "QUANT", SR);
    float up_at = 0, down_at = 0;
    for (float c = 0; c <= 200; c += 1)
        if (cents_of(quant_once(&q, c / 1200.0f)) > 100.0f && up_at == 0) up_at = c;
    for (float c = 200; c >= 0; c -= 1)
        if (cents_of(quant_once(&q, c / 1200.0f)) < 100.0f && down_at == 0) down_at = c;
    printf("    quantizer C/D boundary: up at %.0f ct, down at %.0f ct\n", up_at, down_at);
    CHECK(up_at > 100.0f && up_at <= 100.0f + FW_QUANT_HYST_CENTS / 2 + 1 && down_at < 100.0f &&
          down_at >= 100.0f - FW_QUANT_HYST_CENTS / 2 - 1);

    // `changed` fires once per note change; with trig patched, out moves only on triggers.
    fw_quantizer_init(&q, "QUANT", SR);
    int nb = 0;
    for (int c = 0; c <= 1200; c += 5, ++nb) {
        quant_once(&q, (float)c / 1200.0f);
        memcpy(g_buf[0] + nb * FW_BLOCK, q.m.out[FW_QUANT_OUT_CHANGED], sizeof(float) * FW_BLOCK);
    }
    const int changes = edges(g_buf[0], nb * FW_BLOCK, NULL, 0);
    if (changes != 8) printf("    changed fired %d times\n", changes);
    CHECK(changes == 8); // C (first note), D E F G A B C5
    fw_quantizer_init(&q, "QUANT", SR);
    static float trig[FW_BLOCK];
    fw_set_input(&q.m, FW_QUANT_IN_TRIG, trig);
    CHECK_NEAR(cents_of(quant_once(&q, 0.55f)), 0.0, 0.01); // no trigger yet: holds 0
    trig[3] = 10.0f;
    CHECK_NEAR(cents_of(quant_once(&q, 0.55f)), 700.0, 0.01); // 660 ct -> G
}

void test_quantizer_scale_files(void) {
    FwScale s;
    char err[128];
    // Cents and ratios; '!' comments; the last pitch is the period.
    const char* dorian = "! dorian.scl\n!\nDorian mode\n 7\n!\n200.0\n300.\n500.0\n700.0\n900.0\n1000.0\n2/1\n";
    CHECK(fw_scale_parse(dorian, "x", &s, err, sizeof err) == 0);
    CHECK(s.n == 7 && strcmp(s.name, "Dorian mode") == 0 && s.period == 1200.0f && s.deg[2] == 300.0f);
    const char* just = "Just major\n7\n9/8\n5/4\n4/3\n3/2\n5/3\n15/8\n2\n";
    CHECK(fw_scale_parse(just, "x", &s, err, sizeof err) == 0);
    CHECK_NEAR(s.deg[4], 701.955, 0.01); // 3/2
    CHECK_NEAR(s.deg[2], 386.314, 0.01); // 5/4
    // A non-octave period (Bohlen-Pierce style: 13 steps of a 3/1 tritave).
    const char* bp = "\n13\n146.3\n292.6\n438.9\n585.2\n731.5\n877.8\n1024.1\n1170.4\n1316.7\n1463.0\n1609.3\n1755.6\n3/1\n";
    CHECK(fw_scale_parse(bp, "bp", &s, err, sizeof err) == 0);
    CHECK(s.n == 13 && strcmp(s.name, "bp") == 0);
    CHECK_NEAR(s.period, 1901.955, 0.01);
    // Bad files say why.
    CHECK(fw_scale_parse("x\nseven\n", "x", &s, err, sizeof err) != 0 && strstr(err, "line 2"));
    CHECK(fw_scale_parse("x\n3\n100.0\nfoo\n2/1\n", "x", &s, err, sizeof err) != 0 && strstr(err, "line 4"));
    CHECK(fw_scale_parse("x\n3\n100.0\n50.0\n2/1\n", "x", &s, err, sizeof err) != 0);
    CHECK(fw_scale_parse("x\n3\n100.0\n200.0\n", "x", &s, err, sizeof err) != 0);
    CHECK(fw_scale_parse("x\n2\n1300.0\n2/1\n", "x", &s, err, sizeof err) != 0);
    // The scale files shipped in scales/ all load.
    const char* files[] = {"scales/dorian.scl", "scales/just-major.scl", "scales/blues.scl", "scales/19-edo.scl"};
    for (int i = 0; i < 4; ++i) {
        const int ok = fw_scale_load_file(files[i], &s, err, sizeof err) == 0;
        if (!ok) printf("    %s: %s\n", files[i], err);
        CHECK(ok);
    }

    // Through the module: words round trip, and a scale loaded while it runs
    // is picked up at the next block.
    static FwQuantizer q;
    fw_quantizer_init(&q, "QUANT", SR);
    CHECK(fw_scale_parse(just, "x", &s, err, sizeof err) == 0);
    FwScale back;
    fw_quantizer_set_scale(&q, &s);
    CHECK(fw_quantizer_get_scale(&q, &back) == 0 && back.n == 7 && back.deg[4] == s.deg[4] &&
          strcmp(back.name, "Just major") == 0);
    CHECK_NEAR(cents_of(quant_once(&q, 0.58f)), 701.955, 0.01); // 696 ct -> the just fifth
    fw_quantizer_set_scale(&q, fw_scale_builtin(0));            // chromatic
    CHECK_NEAR(cents_of(quant_once(&q, 0.58f)), 700.0, 0.01);
    // 19-EDO from a file: steps of 63.16 cents.
    CHECK(fw_scale_load_file("scales/19-edo.scl", &s, err, sizeof err) == 0);
    fw_quantizer_set_scale(&q, &s);
    CHECK_NEAR(cents_of(quant_once(&q, 130.0f / 1200.0f)), 2.0 * 1200.0 / 19.0, 0.01);
    // Garbage words are ignored: the last good scale stays.
    const uint32_t bad[2] = {0u, 0u};
    fw_data_write(&q.m, 0, bad, 2);
    CHECK_NEAR(cents_of(quant_once(&q, 130.0f / 1200.0f)), 2.0 * 1200.0 / 19.0, 0.01);
}
