// KICK module (+ classic model), TEST CLOCK, MIX bus.

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dsp/dsp_math.h"
#include "dsp/kick.h"
#include "dsp/mixbus.h"
#include "dsp/clock.h"
#include "dsp/output.h"
#include "midi/midi_cv.h"
#include "tu_engine.h"
#include "engine/engine.h"
#include "test.h"
#include "test_util.h"

#define SR 48000

static void set_snap(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

static void make_kick(FwKick* k) { fw_kick_init(k, NULL, (float)SR, &fw_kick_model_classic, 1234); }

// Body only: no transient, clean, no attack: the pure sine sweep.
static void make_body_kick(FwKick* k, float base, float depth, float p_decay, float curve) {
    make_kick(k);
    set_snap(&k->m, FW_KICK_P_PITCH, base);
    set_snap(&k->m, FW_KICK_P_DEPTH, depth);
    set_snap(&k->m, FW_KICK_P_PDECAY, p_decay);
    set_snap(&k->m, FW_KICK_P_CURVE, curve);
    set_snap(&k->m, FW_KICK_P_TRS_LEVEL, 0.0f);
    set_snap(&k->m, FW_KICK_P_DRIVE, 0.0f);
    set_snap(&k->m, FW_KICK_P_ATTACK, 0.0f);
    set_snap(&k->m, FW_KICK_P_HOLD, 0.5f);
    set_snap(&k->m, FW_KICK_P_LENGTH, 3.0f);
}

static void render(FwKick* k, float* y, int n) { tu_render(&k->m, FW_KICK_OUT, y, n, NULL, NULL); }

// Instantaneous frequency from zero crossings: f at time t (seconds after
// the hit, latency removed) is estimated from the half period around t.
static double freq_at_mid(const float* y, int n, double t, double* t_mid) {
    double prev = -1.0;
    for (int i = 1; i < n; ++i) {
        // Ignore sign flips of near-silence (filter pre-ringing before a hit).
        if ((y[i - 1] < 0.0f) != (y[i] < 0.0f) && fabsf(y[i - 1] - y[i]) > 1e-3f) {
            double tc = (i - 1 + y[i - 1] / (y[i - 1] - y[i]) - FW_KICK_LATENCY) / SR;
            if (prev >= 0.0 && tc >= t) {
                if (t_mid) *t_mid = 0.5 * (prev + tc);
                return 0.5 / (tc - prev);
            }
            prev = tc;
        }
    }
    return 0.0;
}

static double freq_at(const float* y, int n, double t) { return freq_at_mid(y, n, t, NULL); }

void test_kick_pitch_envelope(void) {
    const int n = SR / 2;
    float* y = (float*)malloc(sizeof(float) * n);
    FwKick k;
    // Start pitch: with a slow, smooth sweep the first cycles sit at
    // base * 2^depth = 200 Hz.
    make_body_kick(&k, 50.0f, 2.0f, 0.5f, 0.0f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, n);
    double f0 = freq_at(y, n, 0.0);
    CHECK_NEAR(f0, 200.0, 200.0 * 0.03);

    // 50 Hz end, sweep from 2 octaves up (200 Hz), reaching 50 Hz at 100 ms.
    make_body_kick(&k, 50.0f, 2.0f, 0.1f, 0.5f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, n);
    // During the sweep the pitch follows the curve (each estimate averages
    // a half cycle; compare with the curve at that half cycle's midpoint).
    const double probes[4] = {0.01, 0.025, 0.05, 0.075};
    for (int i = 0; i < 4; ++i) {
        double tm = 0.0;
        double f = freq_at_mid(y, n, probes[i], &tm);
        double expect = 50.0 * exp2(2.0 * fw_kick_pitch_shape((float)(tm / 0.1), 0.5f));
        printf("    sweep at %4.1f ms: %6.1f Hz (curve says %6.1f Hz)\n", tm * 1000.0, f, expect);
        CHECK_NEAR(f, expect, expect * 0.04);
    }
    // End: exactly the base pitch once the sweep time has passed.
    CHECK_NEAR(freq_at(y, n, 0.15), 50.0, 0.5);
    CHECK_NEAR(freq_at(y, n, 0.30), 50.0, 0.5);

    // Pitch CV: +1 V doubles the end pitch.
    make_body_kick(&k, 50.0f, 0.0f, 0.1f, 0.5f);
    TestSrc pv;
    tsrc_fill(&pv, 1.0f);
    k.m.in[FW_KICK_IN_PITCH] = pv.buf;
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, n);
    CHECK_NEAR(freq_at(y, n, 0.2), 100.0, 1.0);

    // Shape: endpoints exact, monotonic, snappy drops faster than smooth.
    CHECK(fw_kick_pitch_shape(0.0f, 0.3f) == 1.0f);
    CHECK(fw_kick_pitch_shape(1.0f, 0.3f) == 0.0f);
    CHECK(fw_kick_pitch_shape(0.25f, 1.0f) < fw_kick_pitch_shape(0.25f, 0.0f) - 0.3f);
    int mono = 1;
    for (int i = 1; i <= 100; ++i)
        if (fw_kick_pitch_shape(i / 100.0f, 0.7f) > fw_kick_pitch_shape((i - 1) / 100.0f, 0.7f)) mono = 0;
    CHECK(mono);

    // In the rendered sound, a snappy curve is lower than a smooth one at 20 ms.
    float* y2 = (float*)malloc(sizeof(float) * n);
    make_body_kick(&k, 50.0f, 2.0f, 0.1f, 0.0f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, n);
    make_body_kick(&k, 50.0f, 2.0f, 0.1f, 1.0f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y2, n);
    CHECK(freq_at(y2, n, 0.02) < freq_at(y, n, 0.02) * 0.8);
    free(y);
    free(y2);
}

// Envelope: peak of |y| in consecutive windows.
static float window_peak(const float* y, int from, int len) { return tu_peak(y + from, len); }

void test_kick_amp_shape(void) {
    const int n = SR * 2;
    float* y = (float*)malloc(sizeof(float) * n);
    FwKick k;
    make_body_kick(&k, 60.0f, 0.0f, 0.05f, 0.5f);
    set_snap(&k.m, FW_KICK_P_ATTACK, 0.005f);
    set_snap(&k.m, FW_KICK_P_HOLD, 0.1f);
    set_snap(&k.m, FW_KICK_P_LENGTH, 0.5f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, n);
    const int lat = FW_KICK_LATENCY, w = SR / 100; // 10 ms windows (60 Hz: > half a cycle)

    // Attack: rises from zero; reaches full (5 V) within the attack + a cycle.
    CHECK(window_peak(y, lat, 48) < 1.0f); // first ms: still small
    CHECK_NEAR(window_peak(y, lat + (int)(0.05 * SR), w), 5.0, 0.15);
    // Hold: still full just before the hold ends (t = 95..105 ms).
    CHECK_NEAR(window_peak(y, lat + (int)(0.095 * SR), w), 5.0, 0.15);
    // Decay: LENGTH is the time to -60 dB (5 mV) after attack + hold.
    int t60 = -1;
    for (int i = lat + (int)(0.105 * SR); i + w < n; i += w / 4)
        if (window_peak(y, i, w) < 0.005f) {
            t60 = i - lat;
            break;
        }
    CHECK_NEAR(t60 / (double)SR, 0.105 + 0.5, 0.05);
    // Halfway through the decay it is at about -30 dB.
    float mid = window_peak(y, lat + (int)((0.105 + 0.25) * SR), w);
    CHECK_NEAR(20.0 * log10(mid / 5.0), -30.0, 2.0);
    // And it ends in silence: the voice frees itself.
    CHECK(!k.slots[0].active && !k.slots[1].active && !k.slots[2].active);
    free(y);
}

void test_kick_accent(void) {
    const int n = SR / 4;
    float* y = (float*)malloc(sizeof(float) * n);
    FwKick k;
    TestSrc trig, acc;
    float peaks[4];
    const float accent_v[4] = {10.0f, 5.0f, 10.0f, 5.0f};
    const float amount[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    for (int i = 0; i < 4; ++i) {
        make_body_kick(&k, 50.0f, 1.0f, 0.05f, 0.5f);
        set_snap(&k.m, FW_KICK_P_ACCENT, amount[i]);
        tsrc_fill(&trig, 0.0f);
        trig.buf[10] = 10.0f; // a trigger pulse in the first block
        tsrc_fill(&acc, accent_v[i]);
        k.m.in[FW_KICK_IN_TRIG] = trig.buf;
        k.m.in[FW_KICK_IN_ACCENT] = acc.buf;
        fw_module_process(&k.m, FW_BLOCK);
        tsrc_fill(&trig, 0.0f);
        render(&k, y, n);
        peaks[i] = tu_peak(y, n);
    }
    CHECK_NEAR(peaks[0], 5.0, 0.15);
    CHECK_NEAR(peaks[1] / peaks[0], 0.5, 0.02); // ACCENT 100%: 5 V accent = half
    CHECK_NEAR(peaks[2], peaks[0], 0.05);       // ACCENT 0%: accent CV ignored
    CHECK_NEAR(peaks[3], peaks[0], 0.05);

    // Manual triggers carry their own velocity.
    make_body_kick(&k, 50.0f, 1.0f, 0.05f, 0.5f);
    fw_kick_trigger(&k, 0.25f);
    render(&k, y, n);
    CHECK_NEAR(tu_peak(y, n) / peaks[0], 0.25, 0.02);
    free(y);
}

void test_kick_no_dc(void) {
    const int n = SR * 2;
    float* y = (float*)malloc(sizeof(float) * n);
    const float drives[2] = {0.2f, 1.0f};
    for (int d = 0; d < 2; ++d) {
        FwKick k;
        make_kick(&k);
        set_snap(&k.m, FW_KICK_P_DRIVE, drives[d]);
        fw_kick_trigger(&k, 1.0f);
        render(&k, y, n);
        const float pk = tu_peak(y, n);
        // The hit as a whole has no DC, and it settles exactly back to 0 V.
        CHECK(fabs(tu_mean(y, n)) < 0.002 * pk);
        CHECK(tu_peak(y + n - SR / 10, SR / 10) < 1e-4f);
    }
    free(y);
}

// Discontinuity: how far each sample lands from the straight line through
// the two before it (the second difference). A smooth signal scores tiny
// values (a 220 Hz sine at 5 V: 0.004 V); a jump of S volts scores ~S.
static float max_discontinuity(const float* y, int from, int to) {
    float m = 0.0f;
    for (int i = from + 2; i < to; ++i) m = fmaxf(m, fabsf(y[i] - 2.0f * y[i - 1] + y[i - 2]));
    return m;
}

static void make_body_defaults(FwKick* k) {
    make_kick(k);
    set_snap(&k->m, FW_KICK_P_TRS_LEVEL, 0.0f);
    set_snap(&k->m, FW_KICK_P_DRIVE, 0.0f);
}

void test_kick_no_clicks(void) {
    // Default amp/phase settings, body only (the transient is a deliberate
    // click). Bound: 1% of the full 5 V level.
    const int n = SR / 2;
    const float bound = 0.05f;
    float* y = (float*)malloc(sizeof(float) * n);
    FwKick k;
    make_body_defaults(&k);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, n);
    const float at_trigger = max_discontinuity(y, 0, n);
    printf("    discontinuity at trigger %.4f V (bound %.2f V)\n", at_trigger, bound);
    CHECK(at_trigger <= bound);

    // Retrigger at 50 ms, while the old hit rings at full level (in HOLD).
    make_body_defaults(&k);
    fw_kick_trigger(&k, 1.0f);
    const int at = (int)(0.05 * SR) / FW_BLOCK * FW_BLOCK;
    render(&k, y, at);
    const float ringing = tu_peak(y + at - 600, 600);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y + at, n - at);
    const float at_retrig = max_discontinuity(y, at - 200, n);
    printf("    discontinuity at retrigger %.4f V (old hit ringing at %.2f V)\n", at_retrig, ringing);
    CHECK(ringing > 4.0f);
    CHECK(at_retrig <= bound);

    // Retrigger through the trig input too (sample-accurate, mid-block).
    make_body_defaults(&k);
    TestSrc trig;
    tsrc_fill(&trig, 0.0f);
    k.m.in[FW_KICK_IN_TRIG] = trig.buf;
    trig.buf[5] = 10.0f;
    render(&k, y, FW_BLOCK);
    tsrc_fill(&trig, 0.0f);
    render(&k, y + FW_BLOCK, at - FW_BLOCK);
    trig.buf[37] = 10.0f;
    render(&k, y + at, FW_BLOCK);
    tsrc_fill(&trig, 0.0f);
    render(&k, y + at + FW_BLOCK, n - at - FW_BLOCK);
    CHECK(max_discontinuity(y, 0, n) <= bound);
    CHECK(fw_kick_hits(&k) == 2);

    // The metric does catch real clicks: a 90 degree start phase (the
    // deliberate "click" setting) and a hard cut of a ringing hit.
    make_body_defaults(&k);
    set_snap(&k.m, FW_KICK_P_PHASE, 90.0f);
    set_snap(&k.m, FW_KICK_P_ATTACK, 0.0f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, y, SR / 10);
    CHECK(max_discontinuity(y, 0, SR / 10) > 10.0f * bound);
    CHECK(ringing > 50.0f * bound);

    // Retrigger storm (hits 1 ms apart) stays finite and bounded.
    make_kick(&k);
    for (int i = 0; i < 6; ++i) {
        fw_kick_trigger(&k, 1.0f);
        render(&k, y, FW_BLOCK);
    }
    render(&k, y, n);
    CHECK(tu_all_finite(y, n));
    CHECK(tu_peak(y, n) < 10.0f);
    free(y);
}

static double alias_power(const float* y, int n, double f0) {
    double p = 0.0;
    for (int k = 2; k <= 60; ++k) {
        double f = k * f0;
        if (f < SR / 2.0) continue;
        double fa = fmod(f, (double)SR);
        if (fa > SR / 2.0) fa = SR - fa;
        double nearest = round(fa / f0) * f0;
        if (fabs(fa - nearest) < 80.0 || fa < 80.0 || fa > 20000.0) continue;
        double m = tu_dft_mag(y, n, fa, SR);
        p += m * m;
    }
    return p;
}

void test_kick_drive_aliasing(void) {
    // A steady, high tone (no sweep, no transient) through full DRIVE, with
    // and without the 2x oversampler.
    const int n = 16384, skip = 4800;
    float* a = (float*)malloc(sizeof(float) * (n + skip));
    float* b = (float*)malloc(sizeof(float) * (n + skip));
    const double f0 = 50.0 * exp2(4.9); // 1493 Hz: harmonics fold back quickly
    TestSrc pv;
    tsrc_fill(&pv, 4.9f);
    for (int os = 0; os < 2; ++os) {
        FwKick k;
        make_body_kick(&k, 50.0f, 0.0f, 0.05f, 0.5f);
        set_snap(&k.m, FW_KICK_P_DRIVE, 1.0f);
        set_snap(&k.m, FW_KICK_P_HOLD, 0.5f);
        k.m.in[FW_KICK_IN_PITCH] = pv.buf;
        k.oversample = os;
        fw_kick_trigger(&k, 1.0f);
        render(&k, os ? a : b, n + skip);
    }
    double a_os = alias_power(a + skip, n, f0), a_1x = alias_power(b + skip, n, f0);
    double fund = tu_dft_mag(a + skip, n, f0, SR);
    double improvement = 10.0 * log10(a_1x / a_os);
    printf("    drive aliasing: %.1f dB below fundamental with 2x, %.1f dB better than 1x\n",
           -10.0 * log10(a_os / (fund * fund)), improvement);
    CHECK(improvement > 15.0);
    // The drive really is saturating: odd harmonics are present.
    CHECK(tu_dft_mag(a + skip, n, 3 * f0, SR) > 0.05 * fund);

    // Curve: clean at 0, level-matched at full scale, odd-symmetric.
    CHECK(fw_kick_drive_curve(0.3f, 0.0f) == 0.3f);
    CHECK_NEAR(fw_kick_drive_curve(1.0f, 1.0f), 1.0, 1e-5);
    CHECK_NEAR(fw_kick_drive_curve(-0.4f, 0.7f), -fw_kick_drive_curve(0.4f, 0.7f), 1e-6);
    CHECK(fw_kick_drive_curve(0.3f, 1.0f) > 0.6f); // low levels are pushed up
    free(a);
    free(b);
}

static FwEngine g_kick_engine;

void test_kick_level_in_patch(void) {
    // Default kick (with transient and drive), through MIX and OUTPUT: the
    // limiter never engages. Hit by the clock's accented downbeat (full
    // velocity) and by a full-velocity manual hit.
    FwEngine* e = &g_kick_engine;
    tu_engine_classic(e, SR);
    FwKick* kick = (FwKick*)tu_mod(e, "KICK");
    FwOutput* out = (FwOutput*)tu_mod(e, "OUTPUT");
    FwModule* clock = tu_mod(e, "CLOCK");
    FwMidiCv* kb = (FwMidiCv*)tu_mod(e, "KEYBOARD");
    const int n = SR * 45 / 100; // 0.45 s: less than one beat at 124 BPM
    float* st = (float*)malloc(sizeof(float) * 2 * n);
    fw_kick_trigger(kick, 1.0f);
    fw_engine_render(e, st, n);
    float pl, pr, pre;
    fw_output_take_peaks(out, &pl, &pr, &pre);
    printf("    default kick peak: %.1f dBFS (limiter knee %.1f dBFS)\n", 20.0 * log10(pre),
           20.0 * log10(FW_OUT_KNEE));
    CHECK(pre > 0.25f);         // it is a real, loud kick...
    CHECK(pre < FW_OUT_KNEE);   // ...that stays clean of the limiter
    CHECK(fw_kick_hits(kick) == 1);

    fw_param_set_value(&clock->params[FW_CLOCK_P_RUN], 1.0f);
    fw_engine_render(e, st, n);
    fw_output_take_peaks(out, &pl, &pr, &pre);
    CHECK(pre < FW_OUT_KNEE);
    CHECK(fw_kick_hits(kick) == 2); // 124 BPM: the downbeat only in 0.45 s

    // Kick and a held synth note together, 4 s of beats: still under the knee.
    fw_midi_cv_note_on(kb, 48, 1.0f);
    float worst = 0.0f;
    for (int i = 0; i < 9; ++i) {
        fw_engine_render(e, st, n);
        fw_output_take_peaks(out, &pl, &pr, &pre);
        worst = fmaxf(worst, pre);
    }
    printf("    kick + synth note peak: %.1f dBFS\n", 20.0 * log10(worst));
    CHECK(worst < FW_OUT_KNEE);
    free(st);
}

void test_kick_cpu(void) {
    // One kick retriggered every 250 ms (so two voices overlap in each fade),
    // default sound, 20 s of audio.
    FwKick k;
    make_kick(&k);
    const int total = SR * 20;
    float y[FW_BLOCK] = {0};
    clock_t t0 = clock();
    for (int s = 0; s < total; s += FW_BLOCK) {
        if (s % (SR / 4) < FW_BLOCK) fw_kick_trigger(&k, 1.0f);
        fw_module_process(&k.m, FW_BLOCK);
        y[0] += k.m.out[0][0];
    }
    double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
    double pct = 100.0 * secs / 20.0;
    printf("    CPU per kick voice: %.2f%% of one core (busy, retriggered 4x per second)\n", pct);
    CHECK(pct < 10.0);
    CHECK(isfinite(y[0]));

    // Idle costs next to nothing.
    make_kick(&k);
    t0 = clock();
    for (int s = 0; s < total; s += FW_BLOCK) fw_module_process(&k.m, FW_BLOCK);
    double idle = 100.0 * (double)(clock() - t0) / CLOCKS_PER_SEC / 20.0;
    printf("    idle kick: %.2f%% of one core\n", idle);
    CHECK(idle < 1.0);
    CHECK(k.m.out[0][FW_BLOCK - 1] == 0.0f);
}

void test_kick_model_interface(void) {
    const FwKickModel* m = &fw_kick_model_classic;
    CHECK(strcmp(m->name, "CLASSIC") == 0);
    CHECK(m->voice_size <= FW_KICK_VOICE_BYTES);
    CHECK(m->voice_init && m->voice_trigger && m->voice_render);
    // A module can be built around any model: it renders through the table.
    FwKick k;
    make_kick(&k);
    CHECK(k.model == m);
    // Nothing triggered: exact silence.
    float y[SR / 10];
    render(&k, y, SR / 10);
    CHECK(tu_peak(y, SR / 10) == 0.0f);
    // The transient layer adds a bright click: more energy above 2 kHz in
    // the first 10 ms with TRS LVL up than with it off.
    float a[480], b[480];
    make_kick(&k);
    set_snap(&k.m, FW_KICK_P_TRS_LEVEL, 0.0f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, a, 480);
    make_kick(&k);
    set_snap(&k.m, FW_KICK_P_TRS_LEVEL, 1.0f);
    fw_kick_trigger(&k, 1.0f);
    render(&k, b, 480);
    double ea = 0, eb = 0;
    for (double f = 2000; f < 8000; f += 500) {
        ea += pow(tu_dft_mag(a, 480, f, SR), 2);
        eb += pow(tu_dft_mag(b, 480, f, SR), 2);
    }
    CHECK(eb > 20.0 * ea);
}

void test_clock(void) {
    FwClock c;
    fw_clock_init(&c, NULL, (float)SR);
    const int n = SR * 2 - SR / 10; // 1.9 s: beats at 0, 0.5, 1.0, 1.5 s
    float* trig = (float*)malloc(sizeof(float) * n);
    float* acc = (float*)malloc(sizeof(float) * n);
    // Stopped: nothing.
    tu_render(&c.m, FW_CLOCK_OUT_CLOCK, trig, SR / 10, NULL, NULL);
    CHECK(tu_peak(trig, SR / 10) == 0.0f);
    CHECK(c.m.out[FW_CLOCK_OUT_RUN][0] == 0.0f);

    // 120 BPM: a trigger every 24000 samples, starting immediately.
    fw_param_set_value(&c.m.params[FW_CLOCK_P_BPM], 120.0f);
    fw_param_set_value(&c.m.params[FW_CLOCK_P_RUN], 1.0f);
    int off = 0, edges[16], ne = 0, prev = 0, resets = 0, run_low = 0;
    while (off < n) {
        fw_module_process(&c.m, FW_BLOCK);
        for (int i = 0; i < FW_BLOCK; ++i) {
            trig[off + i] = c.m.out[FW_CLOCK_OUT_CLOCK][i];
            acc[off + i] = c.m.out[FW_CLOCK_OUT_ACCENT][i];
            resets += c.m.out[FW_CLOCK_OUT_RESET][i] > 5.0f;
            run_low += c.m.out[FW_CLOCK_OUT_RUN][i] < 5.0f;
        }
        off += FW_BLOCK;
    }
    // reset: one 2 ms pulse with the first beat; run: high throughout.
    CHECK(resets == 96);
    CHECK(run_low == 0);
    for (int i = 0; i < n; ++i) {
        int high = trig[i] > 5.0f;
        if (high && !prev && ne < 16) edges[ne++] = i;
        prev = high;
    }
    CHECK(ne == 4);
    CHECK(edges[0] == 0);
    for (int i = 1; i < ne; ++i) CHECK(abs(edges[i] - edges[i - 1] - 24000) <= 1);
    // Pulse width 2 ms, accent: downbeat 10 V, other beats 7.5 V.
    CHECK(trig[95] > 5.0f && trig[97] < 5.0f);
    CHECK(acc[edges[0] + 10] == FW_CLOCK_ACCENT_DOWNBEAT);
    CHECK(acc[edges[1] + 10] == FW_CLOCK_ACCENT_BEAT);
    // Stop.
    fw_param_set_value(&c.m.params[FW_CLOCK_P_RUN], 0.0f);
    tu_render(&c.m, FW_CLOCK_OUT_CLOCK, trig, SR, NULL, NULL);
    CHECK(tu_peak(trig + FW_BLOCK * 2, SR - FW_BLOCK * 2) == 0.0f);
    CHECK(c.m.out[FW_CLOCK_OUT_RUN][0] == 0.0f);
    free(trig);
    free(acc);
}

void test_mixbus(void) {
    FwMixBus b;
    fw_mixbus_init(&b, NULL, (float)SR);
    TestSrc a, k;
    tsrc_fill(&a, 1.0f);
    tsrc_fill(&k, 2.0f);
    b.m.in[FW_BUS_IN_SYNTH] = a.buf;
    b.m.in[FW_BUS_IN_KICK] = k.buf;
    fw_module_process(&b.m, FW_BLOCK);
    CHECK_NEAR(b.m.out[0][0], 0.7 * 1.0 + 2.0, 1e-5); // synth default gain 0.7 (-3.1 dB)
    set_snap(&b.m, FW_BUS_P_SYNTH, 0.0f);
    set_snap(&b.m, FW_BUS_P_KICK, 0.5f);
    fw_module_process(&b.m, FW_BLOCK);
    CHECK_NEAR(b.m.out[0][0], 1.0, 1e-5);
}
