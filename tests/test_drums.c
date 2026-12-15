// Milestone 5 drum voices: SNARE v1 and HAT v1 - levels, accent, timing,
// no DC, and a click-free choke.

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/hat.h"
#include "dsp/snare.h"
#include "test.h"

#define SR 48000.0f
#define LEN (48000 * 2)

static float g_out[LEN], g_ref[LEN];
static float g_trig[3][LEN];

static void set(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

static void pulse(float* x, int at) {
    for (int i = at; i < at + 96 && i < LEN; ++i) x[i] = 10.0f;
}

// Render `m` for n samples with inputs from g_trig[0..n_in) into dst.
static void render(FwModule* m, int n_in, float* dst, int n) {
    float silent[FW_BLOCK] = {0};
    for (int t0 = 0; t0 < n; t0 += FW_BLOCK) {
        const int k = n - t0 < FW_BLOCK ? n - t0 : FW_BLOCK;
        for (int i = 0; i < n_in; ++i) m->in[i] = g_trig[i] + t0;
        (void)silent;
        fw_module_process(m, k);
        memcpy(dst + t0, m->out[0], sizeof(float) * (size_t)k);
    }
}

static float peak(const float* x, int from, int to) {
    float p = 0.0f;
    for (int i = from; i < to; ++i) p = fmaxf(p, fabsf(x[i]));
    return p;
}

static double mean(const float* x, int from, int to) {
    double s = 0.0;
    for (int i = from; i < to; ++i) s += x[i];
    return s / (to - from);
}

static int first_sound(const float* x, int n) {
    for (int i = 0; i < n; ++i)
        if (fabsf(x[i]) > 1e-4f) return i;
    return -1;
}

// Time (s) for the 10 ms RMS envelope to fall 40 dB below its peak.
static double ring_time(const float* x, int from, int to) {
    double best = 0.0;
    int at_best = from;
    const int w = 480;
    for (int i = from; i + w < to; i += w) {
        double s = 0;
        for (int j = 0; j < w; ++j) s += x[i + j] * x[i + j];
        if (s > best) best = s, at_best = i;
    }
    for (int i = at_best; i + w < to; i += w) {
        double s = 0;
        for (int j = 0; j < w; ++j) s += x[i + j] * x[i + j];
        if (s < best * 1e-4) return (double)(i - from) / SR;
    }
    return (double)(to - from) / SR;
}

static FwSnare g_snare;
static FwHat g_hat;

void test_snare_levels_and_dc(void) {
    FwSnare* s = &g_snare;
    memset(g_trig, 0, sizeof g_trig);
    pulse(g_trig[0], 1000);
    for (int i = 0; i < LEN; ++i) g_trig[1][i] = 10.0f; // accent: full
    fw_snare_init(s, "SNARE", SR, 7);
    render(&s->m, 3, g_out, LEN);
    const float pk = peak(g_out, 0, LEN);
    const int start = first_sound(g_out, LEN);
    const double dc = mean(g_out, 1000, LEN);
    const double ring = ring_time(g_out, 1000, LEN);
    printf("    snare: peak %.2f V, starts at +%d samples, rings %.0f ms, DC %.5f V\n", pk, start - 1000, ring * 1000.0, dc);
    CHECK(pk > 3.0f && pk < 7.5f);
    CHECK(start >= 1000 && start <= 1000 + FW_DRUM_LATENCY + 1);
    CHECK(fabs(dc) < 0.005);
    CHECK(ring > 0.08 && ring < 0.6);
    CHECK(peak(g_out, LEN - 4800, LEN) < 1e-3f); // over, and settled to zero
    // Accent: an unaccented hit (accent 0 V, ACCENT 60%) is 40% of the level.
    for (int i = 0; i < LEN; ++i) g_trig[1][i] = 0.0f;
    fw_snare_init(s, "SNARE", SR, 7);
    render(&s->m, 3, g_ref, LEN);
    CHECK_NEAR(peak(g_ref, 0, LEN) / pk, 0.4, 0.05); // (DRIVE 15% bends it a little)
    // Full drive: louder harmonics, still no DC and no runaway level.
    for (int i = 0; i < LEN; ++i) g_trig[1][i] = 10.0f;
    fw_snare_init(s, "SNARE", SR, 7);
    set(&s->m, FW_SNARE_P_DRIVE, 1.0f);
    render(&s->m, 3, g_out, LEN);
    printf("    snare at full drive: peak %.2f V, DC %.5f V\n", peak(g_out, 0, LEN), mean(g_out, 1000, LEN));
    CHECK(peak(g_out, 0, LEN) < 9.0f && fabs(mean(g_out, 1000, LEN)) < 0.005);
    // TONE: all body vs all wires changes the spectrum (more HF energy with wires).
    double hf[2];
    for (int k = 0; k < 2; ++k) {
        fw_snare_init(s, "SNARE", SR, 7);
        set(&s->m, FW_SNARE_P_TONE, (float)k);
        set(&s->m, FW_SNARE_P_DRIVE, 0.0f);
        render(&s->m, 3, g_out, 12000);
        double d = 0, e = 0;
        for (int i = 1001; i < 12000; ++i) d += (g_out[i] - g_out[i - 1]) * (g_out[i] - g_out[i - 1]), e += g_out[i] * g_out[i];
        hf[k] = d / e;
    }
    CHECK(hf[1] > 10.0 * hf[0]);
}

void test_hat_levels_and_choke(void) {
    FwHat* h = &g_hat;
    // Closed and open on their own.
    double ring[2];
    float pk[2];
    for (int k = 0; k < 2; ++k) {
        memset(g_trig, 0, sizeof g_trig);
        pulse(g_trig[k], 1000);
        for (int i = 0; i < LEN; ++i) g_trig[2][i] = 10.0f;
        fw_hat_init(h, "HAT", SR, 3);
        render(&h->m, 3, g_out, LEN);
        pk[k] = peak(g_out, 0, LEN);
        ring[k] = ring_time(g_out, 1000, LEN);
        const double dc = mean(g_out, 1000, LEN);
        printf("    hat %s: peak %.2f V, rings %.0f ms, DC %.5f V\n", k ? "open" : "closed", pk[k], ring[k] * 1000.0, dc);
        CHECK(pk[k] > 2.0f && pk[k] < 7.5f);
        CHECK(fabs(dc) < 0.005);
        CHECK(first_sound(g_out, LEN) >= 1000);
    }
    CHECK(ring[0] < 0.08 && ring[1] > 0.2 && ring[1] > 4.0 * ring[0]);

    // Choke: open at 1000, a silent closed hit (velocity 0) at 6000. The open
    // hat must fade out over 4 ms - its slope never steeper than the hat's
    // own, so no click - and be gone after.
    const int at = 6000;
    memset(g_trig, 0, sizeof g_trig);
    pulse(g_trig[1], 1000);
    for (int i = 0; i < LEN; ++i) g_trig[2][i] = 10.0f;
    fw_hat_init(h, "HAT", SR, 3);
    set(&h->m, FW_HAT_P_ACCENT, 1.0f);
    render(&h->m, 3, g_ref, 20000); // unchoked reference
    pulse(g_trig[0], at);
    for (int i = at; i < LEN; ++i) g_trig[2][i] = 0.0f;
    fw_hat_init(h, "HAT", SR, 3);
    set(&h->m, FW_HAT_P_ACCENT, 1.0f); // accent 0 V -> velocity 0: the closed hit is silent
    render(&h->m, 3, g_out, 20000);
    const int fade = (int)(FW_DRUM_FADE_MS * 0.001f * SR);
    float slope_ref = 0.0f, slope = 0.0f;
    for (int i = at; i < at + fade + 2 * FW_DRUM_LATENCY; ++i) {
        slope_ref = fmaxf(slope_ref, fabsf(g_ref[i] - g_ref[i - 1]));
        slope = fmaxf(slope, fabsf(g_out[i] - g_out[i - 1]));
    }
    const float before = peak(g_ref, at - 480, at);
    const float after = peak(g_out, at + fade + 2 * FW_DRUM_LATENCY, at + fade + 2 * FW_DRUM_LATENCY + 4800);
    printf("    choke: open hat at %.2f V faded to %.4f V in %.0f ms; steepest step %.3f V (unchoked %.3f V)\n", before, after,
           FW_DRUM_FADE_MS, slope, slope_ref);
    CHECK(after < 0.01f * before);
    CHECK(slope <= slope_ref * 1.02f);
    // Until the choke, identical to the unchoked hat.
    int same = 1;
    for (int i = 0; i < at; ++i) same &= g_out[i] == g_ref[i]; // (the FIR sees the hit from its first tap)
    for (int i = 0; i < at && !same; ++i)
        if (g_out[i] != g_ref[i]) {
            printf("    first difference at %d: %g vs %g\n", i, g_out[i], g_ref[i]);
            break;
        }
    CHECK(same);
    // Manual hits (UI ring) land at the next block.
    fw_hat_init(h, "HAT", SR, 3);
    memset(g_trig, 0, sizeof g_trig);
    fw_hat_trigger(h, 1.0f, 1);
    render(&h->m, 3, g_out, 4800);
    CHECK(fw_hat_hits(h) == 1 && peak(g_out, 0, 4800) > 1.0f);
}
