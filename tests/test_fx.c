// Milestone 6b effects: DELAY, CHORUS, REVERB, DRIVE (+ the shared curves),
// and the CPU table for them and the KICK models.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "dsp/chorus.h"
#include "dsp/clock.h"
#include "dsp/delay.h"
#include "dsp/drive.h"
#include "dsp/dsp_math.h"
#include "dsp/kick.h"
#include "dsp/quality.h"
#include "dsp/reverb.h"
#include "dsp/shaper.h"
#include "test.h"
#include "test_util.h"

#define SR 48000
#define MAXN (SR * 12)

static float g_l[MAXN], g_r[MAXN];
static float g_in_l[FW_BLOCK], g_in_r[FW_BLOCK], g_aux[FW_BLOCK];

static void set_snap(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

typedef void (*FillFn)(int offset); // fills g_in_l / g_in_r / g_aux for the block at `offset`

// Render n samples of a stereo module (inputs 0/1 = l/r) into g_l / g_r.
static void render(FwModule* m, int n, FillFn fill) {
    m->in[0] = g_in_l;
    m->in[1] = g_in_r;
    for (int s = 0; s < n; s += FW_BLOCK) {
        fill(s);
        fw_module_process(m, FW_BLOCK);
        memcpy(g_l + s, m->out[0], sizeof(float) * FW_BLOCK);
        memcpy(g_r + s, m->out[1], sizeof(float) * FW_BLOCK);
    }
}

static void fill_impulse(int off) {
    for (int i = 0; i < FW_BLOCK; ++i) g_in_l[i] = g_in_r[i] = (off + i == 0) ? 1.0f : 0.0f;
}
static int argmax_abs(const float* x, int from, int to) {
    int k = from;
    for (int i = from; i < to; ++i)
        if (fabsf(x[i]) > fabsf(x[k])) k = i;
    return k;
}

// Interpolated peak position (parabola through the top three samples).
static double peak_at(const float* x, int from, int to) {
    const int k = argmax_abs(x, from, to);
    const double a = fabs(x[k - 1]), b = fabs(x[k]), c = fabs(x[k + 1]);
    const double den = a - 2.0 * b + c;
    return k + (den != 0.0 ? 0.5 * (a - c) / den : 0.0);
}

// ------------------------------------------------------------------ DELAY

static FwDelay g_dly;
static FwClock g_clk;

static void dly_fresh(float time_s, float fb) {
    fw_delay_init(&g_dly, NULL, (float)SR, 5);
    set_snap(&g_dly.m, FW_DLY_P_TIME, time_s);
    set_snap(&g_dly.m, FW_DLY_P_FEEDBACK, fb);
    set_snap(&g_dly.m, FW_DLY_P_WOW, 0.0f);
    set_snap(&g_dly.m, FW_DLY_P_TONE, 1.0f);
    set_snap(&g_dly.m, FW_DLY_P_MIX, 1.0f);
}

void test_delay_time(void) {
    // An impulse: the echoes land on TIME, n x TIME, within half a sample,
    // at both qualities (the loop saturator's oversampling delay is taken
    // off the read time).
    const float times[3] = {0.02f, 0.375f, 1.9f};
    for (int q = 0; q < 2; ++q) {
        fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        for (int t = 0; t < 3; ++t) {
            dly_fresh(times[t], 0.5f);
            const int n = (int)(times[t] * SR * 3.5f) / FW_BLOCK * FW_BLOCK + FW_BLOCK;
            render(&g_dly.m, n, fill_impulse);
            double worst = 0.0;
            for (int e = 1; e <= 3; ++e) {
                const double want = e * times[t] * SR;
                const int lo = (int)(want - 0.3 * times[t] * SR), hi = (int)(want + 0.3 * times[t] * SR);
                const double got = peak_at(g_l, lo < 2 ? 2 : lo, hi);
                worst = fmax(worst, fabs(got - want));
            }
            printf("    %s TIME %.3f s: echoes 1-3 within %.3f samples (bound 0.5)\n", q ? "HIGH" : "ECO ",
                   times[t], worst);
            CHECK(worst <= 0.5);
        }
    }
    fw_quality_set(FW_QUALITY_HIGH);
}

static void fill_impulse_with_clock(int off) {
    fill_impulse(off);
    fw_module_process(&g_clk.m, FW_BLOCK);
    memcpy(g_aux, g_clk.m.out[FW_CLOCK_OUT_CLOCK], sizeof g_aux);
}
static void fill_late_impulse_with_clock(int off) {
    fill_impulse_with_clock(off);
    for (int i = 0; i < FW_BLOCK; ++i) g_in_l[i] = g_in_r[i] = (off + i == SR * 2) ? 1.0f : 0.0f;
}

void test_delay_sync(void) {
    // SYNC to a running CLOCK: the echo lands on DIV x the beat the clock
    // plays (1/8 dotted at 120 BPM: 0.375 s; 1/4 triplet... the DIVs below).
    const float bpms[2] = {120.0f, 97.0f};
    const int divs[3] = {3, 1, 4}; // 1/8D, 1/8T, 1/4
    for (int b = 0; b < 2; ++b)
        for (int d = 0; d < 3; ++d) {
            fw_clock_init(&g_clk, NULL, (float)SR);
            set_snap(&g_clk.m, FW_CLOCK_P_BPM, bpms[b]);
            set_snap(&g_clk.m, FW_CLOCK_P_RUN, 1.0f);
            dly_fresh(1.0f, 0.0f);
            set_snap(&g_dly.m, FW_DLY_P_SYNC, 1.0f);
            set_snap(&g_dly.m, FW_DLY_P_DIV, (float)divs[d]);
            g_dly.m.in[FW_DLY_IN_CLOCK] = g_aux;
            g_dly.m.patched |= 1u << FW_DLY_IN_CLOCK;
            // 2 s for the delay to learn the tempo and glide there, then a click.
            render(&g_dly.m, SR * 4, fill_late_impulse_with_clock);
            const double beat = 60.0 / bpms[b] * SR;
            const double want = fw_delay_div_beats(divs[d]) * beat;
            const double got = peak_at(g_l, SR * 2 + 16, SR * 4 - 2) - SR * 2;
            printf("    SYNC %3.0f BPM, DIV %d: echo after %.1f samples, %.1f wanted (%.3f%%)\n", bpms[b], divs[d],
                   got, want, 100.0 * fabs(got - want) / want);
            CHECK(fabs(got - want) <= 0.002 * want + 1.0);
        }
    // Unpatched clock: SYNC falls back to TIME.
    dly_fresh(0.25f, 0.0f);
    set_snap(&g_dly.m, FW_DLY_P_SYNC, 1.0f);
    render(&g_dly.m, SR / 2, fill_impulse);
    CHECK(fabs(peak_at(g_l, 100, SR / 2 - 2) - 0.25 * SR) <= 0.5);
}

static unsigned g_seed = 1;
static float noise(void) {
    g_seed = g_seed * 1664525u + 1013904223u;
    return (float)((g_seed >> 8) * (1.0 / 8388608.0) - 1.0);
}
static void fill_loud_burst(int off) {
    for (int i = 0; i < FW_BLOCK; ++i) {
        const int t = off + i;
        g_in_l[i] = t < SR / 2 ? 10.0f * noise() : 0.0f;
        g_in_r[i] = t < SR / 2 ? 10.0f * sinf(0.03f * t) : 0.0f;
    }
}
static void fill_loud_all(int off) {
    (void)off;
    for (int i = 0; i < FW_BLOCK; ++i) g_in_l[i] = g_in_r[i] = 10.0f * noise();
}

void test_delay_feedback_bounded(void) {
    // FEEDBACK at its maximum (110%), a 10 V burst and a 10 V input that
    // never stops, with ping-pong, the shortest and a long time, wow on:
    // 10 s later it is still bounded by the tape's ceiling (+25%: the
    // read interpolation and the oversampler's filters ring a little past
    // the curve's top), finite, and (past 100%) self-oscillating rather
    // than dying out; and the last second is no louder than the first ten.
    for (int c = 0; c < 4; ++c) {
        dly_fresh(c & 1 ? 0.02f : 0.6f, 1.1f);
        set_snap(&g_dly.m, FW_DLY_P_WOW, 1.0f);
        set_snap(&g_dly.m, FW_DLY_P_PING, c >= 2 ? 1.0f : 0.0f);
        render(&g_dly.m, SR * 10, c < 2 ? fill_loud_burst : fill_loud_all);
        const float pk = fmaxf(tu_peak(g_l, SR * 10), tu_peak(g_r, SR * 10));
        const float last = tu_peak(g_l + SR * 9, SR);
        printf("    FEEDBACK 110%%, %s, TIME %.2f s%s: peak %.2f V, last second %.2f V (ceiling %.1f V)\n",
               c < 2 ? "burst" : "endless 10 V noise", c & 1 ? 0.02 : 0.6, c >= 2 ? ", PING" : "", pk, last,
               FW_DLY_CEILING_V);
        CHECK(tu_all_finite(g_l, SR * 10) && tu_all_finite(g_r, SR * 10));
        CHECK(pk <= FW_DLY_CEILING_V * 1.25f);
        CHECK(tu_peak(g_l + SR * 9, SR) <= pk);
        CHECK(last > 0.5f);
    }
    // FEEDBACK 100% and below: the repeats die away (the loop's filters
    // and the saturator lose a little every pass).
    dly_fresh(0.05f, 0.9f);
    render(&g_dly.m, SR * 10, fill_loud_burst);
    printf("    FEEDBACK 90%%: last second %.4f V\n", tu_peak(g_l + SR * 9, SR));
    CHECK(tu_peak(g_l + SR * 9, SR) < 0.05f);
}

void test_delay_ping_pong(void) {
    // PING: a mono click answers left, right, left ...
    dly_fresh(0.1f, 0.6f);
    set_snap(&g_dly.m, FW_DLY_P_PING, 1.0f);
    render(&g_dly.m, SR / 2, fill_impulse);
    const int e1 = SR / 10, e2 = SR / 5;
    const float l1 = tu_peak(g_l + e1 - 50, 100), r1 = tu_peak(g_r + e1 - 50, 100);
    const float l2 = tu_peak(g_l + e2 - 50, 100), r2 = tu_peak(g_r + e2 - 50, 100);
    printf("    PING: echo 1 L %.3f R %.3f, echo 2 L %.3f R %.3f\n", l1, r1, l2, r2);
    CHECK(l1 > 0.2f && r1 < 0.01f && r2 > 0.1f && l2 < 0.01f);
}

// ------------------------------------------------------------------ REVERB

static FwReverb g_rvb;

// RT60 from the Schroeder backward-integrated energy of x, fitted between
// -5 and -25 dB (T20 x 3).
static double rt60(const float* x, int n) {
    static double edc[MAXN];
    double acc = 0.0;
    for (int i = n - 1; i >= 0; --i) acc += (double)x[i] * x[i], edc[i] = acc;
    const double tot = edc[0];
    int i5 = -1, i25 = -1;
    for (int i = 0; i < n; ++i) {
        const double db = 10.0 * log10(edc[i] / tot + 1e-30);
        if (i5 < 0 && db <= -5.0) i5 = i;
        if (i25 < 0 && db <= -25.0) {
            i25 = i;
            break;
        }
    }
    if (i5 < 0 || i25 < 0) return -1.0;
    return 3.0 * (double)(i25 - i5) / SR;
}

void test_reverb_decay(void) {
    // DAMPING 0 (a flat tail): the measured RT60 is within 25% of DECAY,
    // plate and hall, short to long.
    const float decays[3] = {0.8f, 2.5f, 6.0f};
    for (int mode = 0; mode < 2; ++mode)
        for (int d = 0; d < 3; ++d) {
            fw_reverb_init(&g_rvb, NULL, (float)SR);
            set_snap(&g_rvb.m, FW_RVB_P_MODE, (float)mode);
            set_snap(&g_rvb.m, FW_RVB_P_DECAY, decays[d]);
            set_snap(&g_rvb.m, FW_RVB_P_DAMPING, 0.0f);
            set_snap(&g_rvb.m, FW_RVB_P_PREDELAY, 0.0f);
            set_snap(&g_rvb.m, FW_RVB_P_MIX, 1.0f);
            const int n = (int)(decays[d] * 1.6f * SR) / FW_BLOCK * FW_BLOCK;
            render(&g_rvb.m, n, fill_impulse);
            const double t = rt60(g_l, n), tr = rt60(g_r, n);
            printf("    %s DECAY %.1f s: RT60 L %.2f s, R %.2f s\n", mode ? "HALL " : "PLATE", decays[d], t, tr);
            CHECK(fabs(t - decays[d]) <= 0.25 * decays[d] && fabs(tr - decays[d]) <= 0.25 * decays[d]);
            CHECK(tu_all_finite(g_l, n) && tu_all_finite(g_r, n));
        }
}

static void fill_dc_and_tone(int off) {
    for (int i = 0; i < FW_BLOCK; ++i) {
        const int t = off + i;
        g_in_l[i] = g_in_r[i] = 1.0f + 2.0f * sinf(6.2831853f * 330.0f * t / SR);
    }
}

void test_reverb_stereo_no_dc(void) {
    // A 1 V DC offset with a tone: none of the DC reaches the wet output;
    // and the two sides of the tail are decorrelated (a stereo reverb,
    // not one signal twice).
    fw_reverb_init(&g_rvb, NULL, (float)SR);
    set_snap(&g_rvb.m, FW_RVB_P_MIX, 1.0f);
    render(&g_rvb.m, SR * 4, fill_dc_and_tone);
    const double ml = tu_mean(g_l + SR * 2, SR * 2), mr = tu_mean(g_r + SR * 2, SR * 2);
    printf("    1 V DC in: wet mean L %.5f V, R %.5f V\n", ml, mr);
    CHECK(fabs(ml) < 0.002 && fabs(mr) < 0.002);
    for (int mode = 0; mode < 2; ++mode) {
        fw_reverb_init(&g_rvb, NULL, (float)SR);
        set_snap(&g_rvb.m, FW_RVB_P_MODE, (float)mode);
        set_snap(&g_rvb.m, FW_RVB_P_MIX, 1.0f);
        render(&g_rvb.m, SR * 2, fill_impulse);
        double sl = 0, sr = 0, slr = 0;
        for (int i = SR / 10; i < SR * 2; ++i) sl += g_l[i] * g_l[i], sr += g_r[i] * g_r[i], slr += g_l[i] * g_r[i];
        const double corr = slr / sqrt(sl * sr + 1e-30);
        printf("    %s tail: L/R correlation %.3f (bound 0.3), level L/R %.2f dB\n", mode ? "HALL " : "PLATE", corr,
               10.0 * log10(sl / sr));
        CHECK(fabs(corr) < 0.3);
        CHECK(fabs(10.0 * log10(sl / sr)) < 2.0);
    }
}

// ------------------------------------------------------------------ aliasing

#define AL_N 32768
#define AL_HZ (48000.0 / 16.5) // 2909 Hz: the aliases land midway between the harmonics

// In-place radix-2 FFT.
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
static double g_re[AL_N], g_im[AL_N];

// The aliases: the strongest line that isn't a harmonic of AL_HZ (the
// aliases of a sine through a curve are discrete lines too), relative to
// the fundamental, dB; over the steady part of x. Blackman-Harris window
// (4-term, sidelobes -92 dB); bins more than 40 Hz from every harmonic.
static double alias_db(const float* x) {
    const double a = 2.0 * 3.14159265358979323846 / (AL_N - 1);
    for (int i = 0; i < AL_N; ++i) {
        const double win = 0.35875 - 0.48829 * cos(a * i) + 0.14128 * cos(2 * a * i) - 0.01168 * cos(3 * a * i);
        g_re[i] = x[SR / 4 + i] * win, g_im[i] = 0.0;
    }
    fft(g_re, g_im, AL_N);
    double fund = 0.0, worst = 0.0;
    for (int i = 1; i < AL_N / 2; ++i) {
        const double f = (double)i * SR / AL_N, mag = sqrt(g_re[i] * g_re[i] + g_im[i] * g_im[i]);
        const double nearest = floor(f / AL_HZ + 0.5);
        if (fabs(f - AL_HZ) < 40.0) fund = fmax(fund, mag);
        else if (f > 40.0 && fabs(f - nearest * AL_HZ) >= 40.0) worst = fmax(worst, mag);
    }
    return 20.0 * log10(worst / (fund + 1e-30) + 1e-30);
}

static float g_amp = 5.0f;
static void fill_sine(int off) {
    for (int i = 0; i < FW_BLOCK; ++i) g_in_l[i] = g_in_r[i] = g_amp * sinf((float)(6.283185307 * AL_HZ * (off + i) / SR));
}

static FwDrive g_drv;
static FwChorus g_cho;

void test_drive_curves_and_dc(void) {
    // The shared curves: slope 1 at 0 (small signals pass at unity), odd
    // (except TUBE, which is asymmetric on purpose), bounded.
    for (int c = 0; c < FW_SHAPE_COUNT; ++c) {
        const float slope = (fw_shape((FwShapeCurve)c, 1e-3f) - fw_shape((FwShapeCurve)c, -1e-3f)) / 2e-3f;
        float pk = 0.0f;
        for (float x = -50.0f; x <= 50.0f; x += 0.01f) pk = fmaxf(pk, fabsf(fw_shape((FwShapeCurve)c, x)));
        printf("    curve %-4s: slope at 0 %.3f, |y| <= %.2f\n", fw_shape_name((FwShapeCurve)c), slope, pk);
        CHECK(fabsf(slope - 1.0f) < 0.02f && pk <= 1.6f);
    }
    // DRIVE: every curve at full drive, 5 V in: no DC out (TUBE makes some;
    // the blocker removes it), bounded, finite.
    for (int c = 0; c < FW_SHAPE_COUNT; ++c) {
        fw_drive_init(&g_drv, NULL, (float)SR);
        set_snap(&g_drv.m, FW_DRV_P_DRIVE, 1.0f);
        set_snap(&g_drv.m, FW_DRV_P_CURVE, (float)c);
        g_amp = 5.0f;
        render(&g_drv.m, SR * 2, fill_sine);
        const double mean = tu_mean(g_l + SR, SR);
        const float pk = tu_peak(g_l, SR * 2);
        printf("    DRIVE 100%% %-4s: mean %.5f V, peak %.2f V\n", fw_shape_name((FwShapeCurve)c), mean, pk);
        CHECK(fabs(mean) < 0.005 && pk < 12.0f && tu_all_finite(g_l, SR * 2));
    }
    // DRIVE at 0 with MIX 1, TONE flat: a small signal passes at unity.
    fw_drive_init(&g_drv, NULL, (float)SR);
    set_snap(&g_drv.m, FW_DRV_P_DRIVE, 0.0f);
    set_snap(&g_drv.m, FW_DRV_P_TONE, 0.5f);
    set_snap(&g_drv.m, FW_DRV_P_LEVEL, 1.0f);
    g_amp = 0.1f;
    render(&g_drv.m, SR, fill_sine);
    const double g = tu_rms(g_l + SR / 2, SR / 2) / (0.1 / sqrt(2.0));
    printf("    DRIVE 0, 0.1 V: gain %.3f\n", g);
    CHECK(fabs(g - 1.0) < 0.05);
}

void test_fx_aliasing(void) {
    // A 2.9 kHz sine driven hard: the strongest alias (a harmonic above
    // Nyquist folded back), with and without oversampling. With it (ECO 2x,
    // HIGH 4x) it must be lower than without, by at least 6 dB at ECO and
    // 12 dB at HIGH.
    for (int which = 0; which < 2; ++which) {
        double db[3];
        for (int v = 0; v < 3; ++v) { // 0: 1x, 1: ECO, 2: HIGH
            fw_quality_set(v == 2 ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
            FwModule* m;
            if (which == 0) {
                fw_drive_init(&g_drv, NULL, (float)SR);
                set_snap(&g_drv.m, FW_DRV_P_DRIVE, 0.8f);
                set_snap(&g_drv.m, FW_DRV_P_CURVE, (float)FW_SHAPE_HARD);
                g_drv.force_1x = v == 0;
                m = &g_drv.m;
                g_amp = 5.0f;
            } else {
                g_cho.sat_l.force_1x = g_cho.sat_r.force_1x = v == 0;
                fw_chorus_init(&g_cho, NULL, (float)SR, 3);
                g_cho.sat_l.force_1x = g_cho.sat_r.force_1x = v == 0;
                g_cho.hiss = 0.0f; // (the hiss would hide the aliases)
                set_snap(&g_cho.m, FW_CHO_P_DEPTH, 0.0f); // a still delay: harmonics stay put
                set_snap(&g_cho.m, FW_CHO_P_MIX, 1.0f);
                m = &g_cho.m;
                g_amp = 10.0f;
            }
            render(m, SR / 4 + AL_N + FW_BLOCK, fill_sine);
            db[v] = alias_db(g_l);
        }
        printf("    %s, 2.9 kHz %s: strongest alias %.1f dB (1x), %.1f dB (ECO 2x), %.1f dB (HIGH 4x) re fundamental\n",
               which ? "CHORUS (BBD saturation)" : "DRIVE HARD 80%", which ? "at 10 V" : "at 5 V", db[0], db[1], db[2]);
        CHECK(db[1] <= db[0] - 6.0);
        CHECK(db[2] <= db[0] - 12.0);
    }
    fw_quality_set(FW_QUALITY_HIGH);
}

void test_chorus_no_dc_and_modes(void) {
    // No DC added (a zero-mean signal in, zero-mean out); both modes move
    // the sound (L and R differ, the wet part is there); MIX 0 is dry.
    for (int mode = 0; mode < 2; ++mode) {
        fw_chorus_init(&g_cho, NULL, (float)SR, 3);
        set_snap(&g_cho.m, FW_CHO_P_MODE, (float)mode);
        set_snap(&g_cho.m, FW_CHO_P_DEPTH, 1.0f);
        set_snap(&g_cho.m, FW_CHO_P_MIX, 1.0f);
        g_amp = 5.0f;
        render(&g_cho.m, SR * 3, fill_sine);
        const double ml = tu_mean(g_l + SR, SR * 2), mr = tu_mean(g_r + SR, SR * 2);
        double diff = 0.0;
        for (int i = SR; i < SR * 3; ++i) diff += (g_l[i] - g_r[i]) * (g_l[i] - g_r[i]);
        diff = sqrt(diff / (SR * 2));
        printf("    CHORUS %s: mean L %.5f R %.5f V, L-R rms %.2f V\n", mode ? "DEEP" : "SOFT", ml, mr, diff);
        CHECK(fabs(ml) < 0.002 && fabs(mr) < 0.002);
        CHECK(diff > 0.5);
    }
    fw_chorus_init(&g_cho, NULL, (float)SR, 3);
    set_snap(&g_cho.m, FW_CHO_P_MIX, 0.0f);
    render(&g_cho.m, SR / 10, fill_sine);
    float err = 0.0f;
    for (int i = 0; i < SR / 10; ++i)
        err = fmaxf(err, fabsf(g_l[i] - g_amp * sinf((float)(6.283185307 * AL_HZ * i / SR))));
    CHECK(err == 0.0f); // MIX 0: exactly the dry signal
}

// ------------------------------------------------------------------ CPU

static FwKick g_kick;

static void fill_music(int off) {
    for (int i = 0; i < FW_BLOCK; ++i) {
        const int t = off + i;
        g_in_l[i] = 4.0f * sinf(6.2831853f * 220.0f * t / SR) * (t % 12000 < 6000 ? 1.0f : 0.3f);
        g_in_r[i] = 4.0f * sinf(6.2831853f * 277.0f * t / SR);
    }
}

// % of one core to run m alone in real time at 48 kHz, best of 3 1-second runs.
static double pct(FwModule* m, int is_kick) {
    double best = 1e9;
    m->in[0] = g_in_l;
    if (!is_kick) m->in[1] = g_in_r;
    for (int run = 0; run < 3; ++run) {
        const clock_t t0 = clock();
        for (int s = 0; s < SR; s += FW_BLOCK) {
            if (is_kick) {
                if (s % (SR / 2) == 0) fw_kick_trigger(&g_kick, 1.0f); // a hit every half second
            } else {
                fill_music(s);
            }
            fw_module_process(m, FW_BLOCK);
        }
        const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        best = fmin(best, secs);
    }
    return 100.0 * best;
}

void test_cpu_6b(void) {
    printf("    CPU per module, %% of one core at 48 kHz (best of 3):     ECO     HIGH\n");
    int ok = 1;
    for (int k = 0; k < 4 + FW_KICK_NUM_MODELS + 2; ++k) {
        double p[2];
        char name[64];
        for (int q = 0; q < 2; ++q) {
            fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
            FwModule* m;
            int is_kick = 0;
            if (k == 0) {
                fw_delay_init(&g_dly, NULL, (float)SR, 1);
                set_snap(&g_dly.m, FW_DLY_P_WOW, 0.5f);
                m = &g_dly.m;
                snprintf(name, sizeof name, "DELAY (wow on)");
            } else if (k == 1) {
                fw_chorus_init(&g_cho, NULL, (float)SR, 1);
                m = &g_cho.m;
                snprintf(name, sizeof name, "CHORUS");
            } else if (k == 2) {
                fw_reverb_init(&g_rvb, NULL, (float)SR);
                m = &g_rvb.m;
                snprintf(name, sizeof name, "REVERB");
            } else if (k == 3) {
                fw_drive_init(&g_drv, NULL, (float)SR);
                m = &g_drv.m;
                snprintf(name, sizeof name, "DRIVE");
            } else {
                const int model = k - 4 < FW_KICK_NUM_MODELS ? k - 4 : 0;
                fw_kick_init(&g_kick, NULL, (float)SR, &fw_kick_model_classic, 1);
                set_snap(&g_kick.m, FW_KICK_P_MODEL, (float)model);
                if (k == 4 + FW_KICK_NUM_MODELS) set_snap(&g_kick.m, FW_KICK_P_COLOUR, 1.0f);
                if (k == 5 + FW_KICK_NUM_MODELS) set_snap(&g_kick.m, FW_KICK_P_WIDTH, 1.0f);
                m = &g_kick.m;
                is_kick = 1;
                snprintf(name, sizeof name, "KICK %s%s", fw_kick_model_at(model)->name,
                         k == 4 + FW_KICK_NUM_MODELS ? " + COLOUR 100%" : k == 5 + FW_KICK_NUM_MODELS ? " + WIDTH 100%" : "");
            }
            p[q] = pct(m, is_kick);
        }
        printf("      %-34s %20.2f%% %7.2f%%\n", name, p[0], p[1]);
        ok &= p[0] < 25.0 && p[1] < 25.0;
    }
    fw_quality_set(FW_QUALITY_HIGH);
    CHECK(ok); // a sanity bound (see test_cpu_per_module)
}
