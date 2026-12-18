// Milestone 6b: the KICK models (ANALOG BOOM, PUNCH CLICK, FM, RUMBLE next
// to CLASSIC), COLOUR, WIDTH; and the VCO's gate input for ANALOG.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/kick.h"
#include "dsp/quality.h"
#include "dsp/vco.h"
#include "test.h"
#include "test_util.h"

#define SR 48000
#define NM FW_KICK_NUM_MODELS
#define HIT_N (SR * 3 / 2) // 1.5 s per hit

static FwKick g_k;
static float g_l[SR * 4], g_r[SR * 4];
static float g_hit[NM][HIT_N];

static void set_snap(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

// A fresh KICK on model `model`, default knobs.
static void fresh(int model) {
    fw_kick_init(&g_k, NULL, (float)SR, &fw_kick_model_classic, 1234);
    set_snap(&g_k.m, FW_KICK_P_MODEL, (float)model);
}

// Render n samples (both outputs) into g_l / g_r from `at`.
static void render(int at, int n) {
    for (int s = 0; s < n; s += FW_BLOCK) {
        const int b = n - s < FW_BLOCK ? n - s : FW_BLOCK;
        fw_module_process(&g_k.m, b);
        memcpy(g_l + at + s, g_k.m.out[FW_KICK_OUT], sizeof(float) * (size_t)b);
        memcpy(g_r + at + s, g_k.m.out[FW_KICK_OUT_R], sizeof(float) * (size_t)b);
    }
}

// One hit of `model` at default knobs into g_l / g_r (n samples).
static void hit(int model, int n) {
    fresh(model);
    render(0, FW_BLOCK); // the knobs land (MODEL is read per block)
    fw_kick_trigger(&g_k, 1.0f);
    render(0, n);
}

static float max_discontinuity(const float* y, int from, int to) {
    float m = 0.0f;
    for (int i = from + 2; i < to; ++i) m = fmaxf(m, fabsf(y[i] - 2.0f * y[i - 1] + y[i - 2]));
    return m;
}

// Mean frequency between the first and the last zero crossing in
// [from, to), both interpolated to a fraction of a sample (sub-cent);
// rising only, or (both) every half period.
static double hz_crossings(const float* y, int from, int to, int both) {
    double first = -1.0, last = -1.0;
    int n = 0;
    for (int i = from + 1; i < to; ++i)
        if ((y[i - 1] < 0.0f && y[i] >= 0.0f) || (both && y[i - 1] >= 0.0f && y[i] < 0.0f)) {
            const double t = i - 1 + (double)y[i - 1] / (y[i - 1] - y[i]);
            if (first < 0.0) first = t;
            last = t;
            ++n;
        }
    return n >= 2 ? (n - 1) * (double)SR / (last - first) / (both ? 2.0 : 1.0) : 0.0;
}
static double hz_between(const float* y, int from, int to) { return hz_crossings(y, from, to, 0); }

// ------------------------------------------------------------------ FFT

static void fft(double* re, double* im, int n) {
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double a = -2.0 * 3.14159265358979323846 / len;
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < len / 2; ++k) {
                const double wr = cos(a * k), wi = sin(a * k);
                const double xr = re[i + k + len / 2] * wr - im[i + k + len / 2] * wi;
                const double xi = re[i + k + len / 2] * wi + im[i + k + len / 2] * wr;
                re[i + k + len / 2] = re[i + k] - xr, im[i + k + len / 2] = im[i + k] - xi;
                re[i + k] += xr, im[i + k] += xi;
            }
    }
}

#define FFT_N 65536
static double g_re[FFT_N], g_im[FFT_N];

// Power spectrum of x[at .. at + n) (rectangular: the slices are whole
// stretches of the hit, their edges are part of the sound); g_re = |X|^2.
static void power(const float* x, int at, int n) {
    for (int i = 0; i < FFT_N; ++i) g_re[i] = i < n ? x[at + i] : 0.0, g_im[i] = 0.0;
    fft(g_re, g_im, FFT_N);
    for (int i = 0; i <= FFT_N / 2; ++i) g_re[i] = g_re[i] * g_re[i] + g_im[i] * g_im[i];
}

static double band(double f1, double f2) {
    double s = 0.0;
    for (int i = (int)ceil(f1 * FFT_N / SR); i <= (int)(f2 * FFT_N / SR) && i <= FFT_N / 2; ++i) s += g_re[i];
    return s;
}

// The by-ear fingerprint of a hit: third-octave levels (25 Hz .. 16 kHz)
// in four time slices (the click 0-25 ms, the punch 25-100 ms, the body
// 100-400 ms, the tail 400-1200 ms), all in dB relative to the hit's whole
// energy: so the fingerprint holds the spectrum, how it changes, and the
// envelope, with the overall loudness matched away.
#define N_BANDS 29
#define N_SLICES 4
static const int k_slice[N_SLICES + 1] = {0, SR * 25 / 1000, SR / 10, SR * 4 / 10, SR * 12 / 10};

static void fingerprint(const float* x, double fp[N_SLICES][N_BANDS]) {
    double e[N_SLICES][N_BANDS], tot = 1e-30;
    for (int s = 0; s < N_SLICES; ++s) {
        power(x, k_slice[s], k_slice[s + 1] - k_slice[s]);
        for (int b = 0; b < N_BANDS; ++b) {
            const double fc = 25.0 * pow(2.0, b / 3.0);
            e[s][b] = band(fc * pow(2.0, -1.0 / 6.0), fc * pow(2.0, 1.0 / 6.0));
            tot += e[s][b];
        }
    }
    for (int s = 0; s < N_SLICES; ++s)
        for (int b = 0; b < N_BANDS; ++b) fp[s][b] = 10.0 * log10(e[s][b] / tot + 1e-12);
}

// Mean |dB difference| over the cells either hit puts energy in (above
// -60 dB of the hit's total; quieter cells floor at -70 dB).
static double fp_distance(double a[N_SLICES][N_BANDS], double b[N_SLICES][N_BANDS]) {
    double s = 0.0;
    int k = 0;
    for (int i = 0; i < N_SLICES; ++i)
        for (int j = 0; j < N_BANDS; ++j)
            if (a[i][j] > -60.0 || b[i][j] > -60.0) s += fabs(fmax(a[i][j], -70.0) - fmax(b[i][j], -70.0)), ++k;
    return k ? s / k : 0.0;
}

// ------------------------------------------------------------------ tests

static const char* model_name(int i) { return fw_kick_model_at(i)->name; }

void test_kick_models_pitch_envelope(void) {
    // Body only (no transient, no drive): each model sweeps down from far
    // above PITCH to (near) PITCH.
    printf("    pitch sweep, body only, PITCH 48 Hz (early 0-12 ms, late 250-450 ms):\n");
    for (int m = 0; m < NM; ++m) {
        fresh(m);
        set_snap(&g_k.m, FW_KICK_P_TRS_LEVEL, 0.0f);
        set_snap(&g_k.m, FW_KICK_P_DRIVE, 0.0f);
        set_snap(&g_k.m, FW_KICK_P_LENGTH, 2.0f);
        render(0, FW_BLOCK);
        fw_kick_trigger(&g_k, 1.0f);
        render(0, SR / 2);
        const double early = hz_crossings(g_l, 0, SR * 12 / 1000, 1);
        const double late = hz_between(g_l, SR / 4, SR * 45 / 100);
        printf("      %-12s early %6.1f Hz  late %5.1f Hz  (x%.1f)\n", model_name(m), early, late, early / late);
        CHECK(early > 1.8 * late);
        CHECK(late > 0.85 * 48.0 && late < 1.35 * 48.0);
        CHECK(tu_all_finite(g_l, SR / 2));
    }
}

// Renders every model's default hit into g_hit (used by the tests below).
static void render_all(void) {
    for (int m = 0; m < NM; ++m) {
        hit(m, HIT_N);
        memcpy(g_hit[m], g_l, sizeof g_hit[m]);
    }
}

void test_kick_models_levels_and_dc(void) {
    render_all();
    // The level that matters for a kick in a mix is the punch: the RMS of
    // the first 100 ms (long or short tails are character, not level).
    double rms_db[NM], lo = 1e9, hi = -1e9;
    printf("    default knobs, one hit:  rms 0-100 ms   peak    mean (DC)\n");
    for (int m = 0; m < NM; ++m) {
        rms_db[m] = 20.0 * log10(tu_rms(g_hit[m], SR / 10) + 1e-12);
        const float pk = tu_peak(g_hit[m], HIT_N);
        const double mean = tu_mean(g_hit[m], HIT_N);
        printf("      %-12s %10.1f dBV %7.2f V %9.5f V\n", model_name(m), rms_db[m], pk, mean);
        lo = fmin(lo, rms_db[m]), hi = fmax(hi, rms_db[m]);
        CHECK(pk > 3.0f && pk < 9.0f);
        CHECK(fabs(mean) < 0.003 * pk); // the hit as a whole carries no DC
    }
    printf("    level spread between the models %.1f dB (bound 6 dB)\n", hi - lo);
    CHECK(hi - lo <= 6.0);
    // Every model settles back to exactly silence (RUMBLE's tail included).
    for (int m = 0; m < NM; ++m) {
        hit(m, SR * 4);
        CHECK(tu_peak(g_l + SR * 4 - SR / 10, SR / 10) < 1e-4f);
    }
}

void test_kick_models_click_free_retrigger(void) {
    // Body only, the same model retriggered at 50 ms while ringing at full
    // level: the retrigger may not jump more than the model's own sharpest
    // edge in a single hit (x1.25 + 0.05 V).
    for (int m = 0; m < NM; ++m) {
        const int at = (int)(0.05 * SR) / FW_BLOCK * FW_BLOCK, n = SR / 2;
        fresh(m);
        set_snap(&g_k.m, FW_KICK_P_TRS_LEVEL, 0.0f);
        render(0, FW_BLOCK);
        fw_kick_trigger(&g_k, 1.0f);
        render(0, n);
        const float own = max_discontinuity(g_l, 0, n);
        fresh(m);
        set_snap(&g_k.m, FW_KICK_P_TRS_LEVEL, 0.0f);
        render(0, FW_BLOCK);
        fw_kick_trigger(&g_k, 1.0f);
        render(0, at);
        const float ringing = tu_peak(g_l + at - 600, 600);
        fw_kick_trigger(&g_k, 1.0f);
        render(at, n - at);
        const float re = max_discontinuity(g_l, at - 200, n);
        printf("    %-12s retrigger while ringing at %.2f V: jump %.4f V (own sharpest %.4f V)\n", model_name(m),
               ringing, re, own);
        CHECK(ringing > 2.0f);
        CHECK(re <= 1.25f * own + 0.05f);
    }
    // Changing MODEL while a hit rings: the old hit finishes with its own
    // model, the next one starts with the new; no jump either.
    fresh(0);
    set_snap(&g_k.m, FW_KICK_P_TRS_LEVEL, 0.0f);
    render(0, FW_BLOCK);
    fw_kick_trigger(&g_k, 1.0f);
    render(0, 4800);
    set_snap(&g_k.m, FW_KICK_P_MODEL, 3.0f);
    render(4800, 4800);
    fw_kick_trigger(&g_k, 1.0f);
    render(9600, 9600);
    const float jump = max_discontinuity(g_l, 4700, 19200);
    printf("    CLASSIC -> FM while ringing, then a hit: jump %.4f V\n", jump);
    CHECK(jump < 0.6f && tu_all_finite(g_l, 19200));
    CHECK(fw_kick_model(&g_k) == &fw_kick_model_fm);
}

void test_kick_models_differ_by_ear(void) {
    // The same knobs on every model: each pair's fingerprints (see
    // fingerprint(): third-octave spectra in four time slices, loudness
    // matched) must differ by at least 6 dB on average. For scale: two hits
    // of one model differ by 0 dB here; CLASSIC at PITCH 48 vs 54 Hz
    // (two semitones), a difference anyone hears, by under 6 dB.
    render_all();
    static double fp[NM][N_SLICES][N_BANDS];
    for (int m = 0; m < NM; ++m) fingerprint(g_hit[m], fp[m]);
    // The scale: CLASSIC two semitones up.
    static double fp_up[N_SLICES][N_BANDS];
    fresh(0);
    set_snap(&g_k.m, FW_KICK_P_PITCH, 48.0f * powf(2.0f, 2.0f / 12.0f));
    render(0, FW_BLOCK);
    fw_kick_trigger(&g_k, 1.0f);
    render(0, HIT_N);
    fingerprint(g_l, fp_up);
    const double ref = fp_distance(fp[0], fp_up);
    printf("    fingerprint distance, dB (need >= 6 for every pair; CLASSIC vs itself 2 semitones up: %.1f):\n", ref);
    printf("      %12s", "");
    for (int j = 0; j < NM; ++j) printf(" %12s", model_name(j));
    printf("\n");
    double least = 1e9;
    for (int i = 0; i < NM; ++i) {
        printf("      %12s", model_name(i));
        for (int j = 0; j < NM; ++j) {
            const double d = fp_distance(fp[i], fp[j]);
            printf(" %12.1f", d);
            if (j > i) least = fmin(least, d);
        }
        printf("\n");
    }
    printf("    closest pair %.1f dB\n", least);
    CHECK(least >= 6.0);
    CHECK(ref < 6.0); // the threshold is above a clearly audible tuning change
}

// Energy above 2 kHz relative to the total, first 150 ms, dB. The hit
// starts from silence; the window fades out over its length (half a Hann)
// so the big low body doesn't leak into the top at the cut.
static double brightness(const float* x) {
    const int n = SR * 15 / 100;
    for (int i = 0; i < FFT_N; ++i)
        g_re[i] = i < n ? x[i] * (0.5 + 0.5 * cos(3.14159265358979323846 * i / (n - 1))) : 0.0, g_im[i] = 0.0;
    fft(g_re, g_im, FFT_N);
    for (int i = 0; i <= FFT_N / 2; ++i) g_re[i] = g_re[i] * g_re[i] + g_im[i] * g_im[i];
    return 10.0 * log10(band(2000.0, SR / 2.0) / (band(10.0, SR / 2.0) + 1e-30) + 1e-15);
}

void test_kick_colour(void) {
    // COLOUR 0 (warm) is darker, 1 (hard) is brighter than neutral, on every
    // model, by at least 2 dB of energy above 2 kHz.
    printf("    energy above 2 kHz, first 150 ms:  warm   neutral   hard (dB re total)\n");
    for (int m = 0; m < NM; ++m) {
        double b[3];
        for (int c = 0; c < 3; ++c) {
            fresh(m);
            set_snap(&g_k.m, FW_KICK_P_COLOUR, 0.5f * c);
            render(0, FW_BLOCK);
            fw_kick_trigger(&g_k, 1.0f);
            render(0, SR / 4);
            b[c] = brightness(g_l);
            CHECK(tu_all_finite(g_l, SR / 4) && tu_peak(g_l, SR / 4) < 9.0f);
        }
        printf("      %-12s %21.1f %9.1f %6.1f\n", model_name(m), b[0], b[1], b[2]);
        CHECK(b[0] <= b[1] - 2.0);
        CHECK(b[2] >= b[1] + 2.0);
    }
}

void test_kick_width(void) {
    // WIDTH 0: r is l exactly (mono). WIDTH 1: the side signal stays out of
    // the attack (first 3 ms) and out of the low end (below 100 Hz, 30 dB
    // under the mid), and shows up in the tail.
    hit(0, SR / 2);
    CHECK(memcmp(g_l, g_r, sizeof(float) * (SR / 2)) == 0);
    printf("    WIDTH 1:        side in attack   side < 100 Hz   side in the tail (60-400 ms), dB re mid\n");
    for (int m = 0; m < NM; ++m) {
        fresh(m);
        set_snap(&g_k.m, FW_KICK_P_WIDTH, 1.0f);
        render(0, FW_BLOCK);
        fw_kick_trigger(&g_k, 1.0f);
        render(0, SR / 2);
        static float mid[SR / 2], side[SR / 2];
        for (int i = 0; i < SR / 2; ++i) mid[i] = 0.5f * (g_l[i] + g_r[i]), side[i] = 0.5f * (g_l[i] - g_r[i]);
        const double att = 20.0 * log10(tu_peak(side, SR * 3 / 1000) / (tu_peak(mid, SR * 3 / 1000) + 1e-12) + 1e-12);
        power(side, 0, SR / 2);
        const double s_lo = band(10.0, 100.0);
        power(mid, 0, SR / 2);
        const double m_lo = band(10.0, 100.0);
        const double lo = 10.0 * log10(s_lo / (m_lo + 1e-30) + 1e-15);
        const int a = SR * 6 / 100, b = SR * 4 / 10;
        const double tail = 20.0 * log10(tu_rms(side + a, b - a) / (tu_rms(mid + a, b - a) + 1e-12) + 1e-12);
        printf("      %-12s %15.1f %15.1f %15.1f\n", model_name(m), att, lo, tail);
        CHECK(att < -40.0);
        CHECK(lo < -30.0);
        CHECK(tail > -45.0); // (a clean sine body has little above 150 Hz to widen: by design)
    }
}

// ------------------------------------------------------------------ VCO gate

static FwVco g_vco;
static float g_pitch[FW_BLOCK], g_gate[FW_BLOCK];

// 8 strikes of the same note (0 V), 0.25 s each with a 0.05 s gap; the
// per-strike offset (analog.note) after each, and the frequency of each.
static void strikes(int patched, float* note, double* hz) {
    fw_vco_init(&g_vco, "VCO", (float)SR, 77);
    set_snap(&g_vco.m, FW_VCO_P_ANALOG, 0.5f);
    for (int i = 0; i < FW_BLOCK; ++i) g_pitch[i] = 0.0f;
    g_vco.m.in[FW_VCO_IN_PITCH] = g_pitch;
    if (patched) {
        g_vco.m.in[FW_VCO_IN_GATE] = g_gate;
        g_vco.m.patched |= 1u << FW_VCO_IN_GATE;
    }
    static float y[SR / 4];
    const int on = SR / 4 / FW_BLOCK * FW_BLOCK, off = SR / 20 / FW_BLOCK * FW_BLOCK;
    for (int k = 0; k < 8; ++k) {
        for (int i = 0; i < FW_BLOCK; ++i) g_gate[i] = 0.0f;
        for (int s = 0; s < off; s += FW_BLOCK) fw_module_process(&g_vco.m, FW_BLOCK);
        for (int i = 0; i < FW_BLOCK; ++i) g_gate[i] = 10.0f;
        for (int s = 0; s < on; s += FW_BLOCK) {
            fw_module_process(&g_vco.m, FW_BLOCK);
            memcpy(y + s, g_vco.m.out[FW_VCO_OUT_SINE], sizeof(float) * FW_BLOCK);
        }
        note[k] = g_vco.v[0].analog.note;
        hz[k] = hz_between(y, SR / 50, on);
    }
}

void test_vco_gate_new_strike(void) {
    // The same key struck 8 times: with the gate patched every strike gets
    // its own offset (the offsets differ from strike to strike); without it
    // (old patches) the pitch never jumps, so the offset stays the one it
    // had. Same seed both runs: the slow drift is the same in both, so the
    // frequency ratio between the runs is the per-strike offset alone.
    float n_on[8], n_off[8];
    double hz_on[8], hz_off[8];
    strikes(1, n_on, hz_on);
    strikes(0, n_off, hz_off);
    int changed = 0, same = 0;
    double ct[8], mean = 0.0, var = 0.0;
    for (int k = 0; k < 8; ++k) {
        if (k) changed += n_on[k] != n_on[k - 1], same += n_off[k] == n_off[k - 1];
        ct[k] = 1200.0 * log2(hz_on[k] / hz_off[k]);
        mean += ct[k] / 8.0;
    }
    for (int k = 0; k < 8; ++k) var += (ct[k] - mean) * (ct[k] - mean) / 8.0;
    printf("    same note x8, ANALOG 50%%: gate patched: %d/7 strikes re-rolled, unpatched: %d/7 kept; per-strike "
           "offset spread %.2f cents (need >= 1)\n",
           changed, same, sqrt(var));
    CHECK(changed == 7 && same == 7);
    CHECK(sqrt(var) >= 1.0);
    // ANALOG 0: the gate changes nothing at all.
    fw_vco_init(&g_vco, "VCO", (float)SR, 77);
    set_snap(&g_vco.m, FW_VCO_P_ANALOG, 0.0f);
    static float a[SR / 10], b[SR / 10];
    g_vco.m.in[FW_VCO_IN_PITCH] = g_pitch;
    for (int s = 0; s < SR / 10; s += FW_BLOCK) {
        fw_module_process(&g_vco.m, FW_BLOCK);
        memcpy(a + s, g_vco.m.out[FW_VCO_OUT_SAW], sizeof(float) * FW_BLOCK);
    }
    fw_vco_init(&g_vco, "VCO", (float)SR, 77);
    set_snap(&g_vco.m, FW_VCO_P_ANALOG, 0.0f);
    g_vco.m.in[FW_VCO_IN_PITCH] = g_pitch;
    g_vco.m.in[FW_VCO_IN_GATE] = g_gate;
    g_vco.m.patched |= 1u << FW_VCO_IN_GATE;
    for (int s = 0; s < SR / 10; s += FW_BLOCK) {
        for (int i = 0; i < FW_BLOCK; ++i) g_gate[i] = (s / FW_BLOCK) % 7 < 3 ? 10.0f : 0.0f;
        fw_module_process(&g_vco.m, FW_BLOCK);
        memcpy(b + s, g_vco.m.out[FW_VCO_OUT_SAW], sizeof(float) * FW_BLOCK);
    }
    CHECK(memcmp(a, b, sizeof a) == 0);
}
