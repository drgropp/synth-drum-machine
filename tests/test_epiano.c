// EPIANO (dsp/epiano.c, dsp/epiano_models.c) and instrument switching
// (PLAY, midi/midi_router.c): pitch across the range for both models,
// velocity -> brightness and pickup drive, the sustain pedal, voice stealing
// without clicks, switching instruments with notes held, LISTEN = OWN, the
// learned PLAY buttons, PLAY in the patch, no DC, CPU at 12 voices.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "dsp/epiano.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "engine/patch_file.h"
#include "engine/registry.h"
#include "midi/midi.h"
#include "midi/midi_cv.h"
#include "midi/midi_learn.h"
#include "midi/midi_router.h"
#include "rack/edit.h"
#include "rack/view.h"
#include "test.h"
#include "tu_engine.h"

#define SR 48000
#define MAXN (SR * 4)

static FwEpiano g_ep;
static float g_l[MAXN], g_r[MAXN];

static void set(FwEpiano* e, int p, float v) {
    fw_param_set_value(&e->m.params[p], v);
    fw_param_snap(&e->m.params[p]);
}

static void fresh(int model) {
    fw_epiano_init(&g_ep, "EP", (float)SR);
    set(&g_ep, FW_EP_P_MODEL, (float)model);
    set(&g_ep, FW_EP_P_SPREAD, 0.0f);
}

// Render n samples (at offset `at` in the buffers).
static void render(FwEpiano* e, int at, int n) {
    for (int done = 0; done < n;) {
        const int k = n - done < FW_BLOCK ? n - done : FW_BLOCK;
        e->m.cls->process(&e->m, k);
        memcpy(g_l + at + done, e->m.out[FW_EP_OUT_L], sizeof(float) * (size_t)k);
        memcpy(g_r + at + done, e->m.out[FW_EP_OUT_R], sizeof(float) * (size_t)k);
        done += k;
    }
}

// |DTFT| of x[0..n) (Hann window) at f Hz: Goertzel.
static double mag_at(const float* x, int n, double f) {
    const double w = 2.0 * 3.14159265358979323846 * f / SR, c = 2.0 * cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < n; ++i) {
        const double hann = 0.5 - 0.5 * cos(2.0 * 3.14159265358979323846 * i / (n - 1));
        const double s = x[i] * hann + c * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2);
}

// The frequency of the strongest component within +/-60 cents of f0.
static double peak_near(const float* x, int n, double f0) {
    const double lo = f0 * pow(2.0, -60.0 / 1200.0), hi = f0 * pow(2.0, 60.0 / 1200.0);
    const double step = 0.5 * SR / n; // half a bin
    double best = f0, best_m = -1.0;
    for (double f = lo; f <= hi; f += step) {
        const double m = mag_at(x, n, f);
        if (m > best_m) best_m = m, best = f;
    }
    double a = best - step, b = best + step; // golden section inside the peak
    const double gr = 0.6180339887;
    double c = b - gr * (b - a), d = a + gr * (b - a);
    double mc = mag_at(x, n, c), md = mag_at(x, n, d);
    for (int it = 0; it < 30; ++it) {
        if (mc > md) b = d, d = c, md = mc, c = b - gr * (b - a), mc = mag_at(x, n, c);
        else a = c, c = d, mc = md, d = a + gr * (b - a), md = mag_at(x, n, d);
    }
    return 0.5 * (a + b);
}

static double rms(const float* x, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
    return sqrt(s / (n > 0 ? n : 1));
}

static double max_d2(const float* x, int n) { // largest |second difference|: a click detector
    double m = 0.0;
    for (int i = 2; i < n; ++i) m = fmax(m, fabs((double)x[i] - 2.0 * x[i - 1] + x[i - 2]));
    return m;
}

static double note_hz(int note) { return 440.0 * pow(2.0, (note - 69) / 12.0); }

// ---------------------------------------------------------------- pitch

void test_epiano_pitch(void) {
    static const int notes[] = {21, 28, 33, 40, 48, 55, 60, 64, 69, 76, 84, 91, 96, 102, 108};
    const int nn = (int)(sizeof notes / sizeof notes[0]);
    for (int model = 0; model < 2; ++model) {
        double worst = 0.0;
        int worst_note = 0;
        for (int i = 0; i < nn; ++i) {
            fresh(model);
            fw_epiano_note_on(&g_ep, notes[i], 90);
            const double f0 = note_hz(notes[i]);
            const int n = f0 < 200.0 ? SR : SR / 2;
            render(&g_ep, 0, SR / 5 + n);
            const double f = peak_near(g_l + SR / 5, n, f0);
            const double cents = 1200.0 * log2(f / f0);
            if (fabs(cents) > worst) worst = fabs(cents), worst_note = notes[i];
        }
        CHECK(worst < 1.0);
        printf("    %s pitch, notes 21..108 (A0..C8): worst error %.3f cents (note %d)\n", model ? "TINE" : "REED", worst,
               worst_note);
    }
    // TUNE SPREAD: a fixed, small detune per key, within +/-12 cents.
    float lo = 0.0f, hi = 0.0f;
    for (int k = 0; k < 128; ++k) {
        const float c = fw_epiano_key_cents(k, 1.0f);
        lo = fminf(lo, c), hi = fmaxf(hi, c);
    }
    CHECK(lo >= -12.0f && hi <= 12.0f && hi - lo > 12.0f);
    CHECK(fw_epiano_key_cents(60, 0.0f) == 0.0f && fw_epiano_key_cents(60, 0.5f) == fw_epiano_key_cents(60, 0.5f));
    fresh(1);
    set(&g_ep, FW_EP_P_SPREAD, 1.0f);
    fw_epiano_note_on(&g_ep, 57, 90);
    render(&g_ep, 0, SR / 5 + SR / 2);
    const double sp = 1200.0 * log2(peak_near(g_l + SR / 5, SR / 2, note_hz(57)) / note_hz(57));
    CHECK(fabs(sp - fw_epiano_key_cents(57, 1.0f)) < 1.0);
}

// ---------------------------------------------------------------- velocity

// Brightness: rms of the first difference over rms (mean frequency, roughly).
static double brightness(int model, int vel) {
    fresh(model);
    fw_epiano_note_on(&g_ep, 60, vel);
    const int n = SR / 4;
    render(&g_ep, 0, n);
    static float d[SR];
    for (int i = 1; i < n; ++i) d[i] = g_l[i] - g_l[i - 1];
    d[0] = 0.0f;
    return rms(d, n) / rms(g_l, n);
}

// Drive: what the pickup adds, 2nd and 3rd harmonics over the fundamental
// (neither model has partials at x2 or x3: only the pickup makes them).
static double drive_ratio(int model, int vel, float drive) {
    fresh(model);
    set(&g_ep, FW_EP_P_DRIVE, drive);
    fw_epiano_note_on(&g_ep, 57, vel);
    render(&g_ep, 0, SR * 6 / 10);
    const float* x = g_l + SR / 5;
    const int n = SR * 4 / 10;
    const double f0 = note_hz(57);
    const double h = hypot(mag_at(x, n, 2.0 * f0), mag_at(x, n, 3.0 * f0));
    return h / mag_at(x, n, f0);
}

void test_epiano_velocity(void) {
    static const int vels[] = {20, 50, 80, 110, 127};
    for (int model = 0; model < 2; ++model) {
        double b[5], dr[5];
        int bright_up = 1, drive_up = 1;
        for (int i = 0; i < 5; ++i) {
            b[i] = brightness(model, vels[i]);
            dr[i] = drive_ratio(model, vels[i], 0.3f);
            if (i) bright_up &= b[i] > b[i - 1], drive_up &= dr[i] > dr[i - 1];
        }
        CHECK(bright_up && b[4] > 1.5 * b[0]);
        CHECK(drive_up && dr[4] > 3.0 * dr[0]);
        // ... and the DRIVE knob drives harder.
        CHECK(drive_ratio(model, 100, 0.9f) > 1.5 * drive_ratio(model, 100, 0.1f));
        printf("    %s velocity 20 -> 127: brightness %.3f -> %.3f, pickup harmonics (H2+H3)/H1 %.1f%% -> %.1f%%\n",
               model ? "TINE" : "REED", b[0], b[4], 100.0 * dr[0], 100.0 * dr[4]);
    }
    // Attack noise grows with velocity (the hammer's thud).
    fresh(1);
    fw_epiano_note_on(&g_ep, 60, 30);
    const float soft = g_ep.slot[0].v.noise;
    fresh(1);
    fw_epiano_note_on(&g_ep, 60, 127);
    CHECK(g_ep.slot[0].v.noise > 4.0f * soft);
}

// ---------------------------------------------------------------- pedal

void test_epiano_sustain(void) {
    for (int model = 0; model < 2; ++model) {
        // Without the pedal a released key is damped: gone within half a second.
        fresh(model);
        fw_epiano_note_on(&g_ep, 60, 100);
        render(&g_ep, 0, SR / 5);
        const double on = rms(g_l + SR / 10, SR / 10);
        fw_epiano_note_off(&g_ep, 60);
        render(&g_ep, 0, SR / 2);
        CHECK(rms(g_l + SR * 4 / 10, SR / 10) < 0.01 * on && fw_epiano_voices(&g_ep) == 0);
        // With it (CC 64), the note rings on after the key is up ...
        fresh(model);
        FwMidiMsg m = fw_midi_cc(1, 64, 127);
        fw_epiano_midi(&g_ep.m, &m);
        fw_epiano_note_on(&g_ep, 60, 100);
        render(&g_ep, 0, SR / 5);
        fw_epiano_note_off(&g_ep, 60);
        render(&g_ep, 0, SR / 2);
        const double held = rms(g_l + SR * 4 / 10, SR / 10);
        CHECK(held > 0.15 * on && fw_epiano_voices(&g_ep) == 1);
        // ... a key pressed and released again under the pedal too ...
        fw_epiano_note_on(&g_ep, 64, 100);
        fw_epiano_note_off(&g_ep, 64);
        render(&g_ep, 0, SR / 4);
        CHECK(fw_epiano_voices(&g_ep) == 2);
        // ... until the pedal comes up.
        m = fw_midi_cc(1, 64, 0);
        fw_epiano_midi(&g_ep.m, &m);
        render(&g_ep, 0, SR / 2);
        CHECK(fw_epiano_voices(&g_ep) == 0);
        // A key still held when the pedal comes up keeps sounding.
        fresh(model);
        fw_epiano_sustain(&g_ep, 1);
        fw_epiano_note_on(&g_ep, 60, 100);
        fw_epiano_sustain(&g_ep, 0);
        render(&g_ep, 0, SR / 2);
        CHECK(fw_epiano_voices(&g_ep) == 1);
        printf("    %s sustain: released key %.0f%% of its level 0.4 s later with the pedal, gone without\n",
               model ? "TINE" : "REED", 100.0 * held / on);
    }
}

// ---------------------------------------------------------------- stealing

// 24 notes, a new one every 30 ms, none released: 12 voices, then each new
// note steals. The output's largest second difference with stealing vs. the
// same first 12 notes alone (attacks only): no worse.
void test_epiano_voice_stealing(void) {
    for (int model = 0; model < 2; ++model) {
        double d2[2];
        int max_voices = 0;
        for (int run = 0; run < 2; ++run) {
            fresh(model);
            // Run 0: C2..B3 in whole tones. Run 1: those, then the semitones
            // between them (the same range: the same high frequencies).
            const int count = run ? 24 : 12, gap = SR * 30 / 1000;
            int at = 0;
            for (int k = 0; k < count; ++k) {
                fw_epiano_note_on(&g_ep, k < 12 ? 36 + 2 * k : 37 + 2 * (k - 12), 110);
                render(&g_ep, at, gap);
                at += gap;
                if (fw_epiano_voices(&g_ep) > max_voices) max_voices = fw_epiano_voices(&g_ep);
            }
            render(&g_ep, at, SR / 4);
            at += SR / 4;
            d2[run] = fmax(max_d2(g_l, at), max_d2(g_r, at));
        }
        CHECK(max_voices == FW_EP_VOICES);
        CHECK(d2[1] < 1.25 * d2[0]);
        printf("    %s stealing: 24 notes into 12 voices, largest 2nd difference %.4f V (12 notes alone: %.4f V)\n",
               model ? "TINE" : "REED", d2[1], d2[0]);
    }
    // A hard cut would show: the same measure on one loud note cut off dead.
    fresh(0);
    fw_epiano_note_on(&g_ep, 36, 127);
    render(&g_ep, 0, SR / 10);
    g_ep.slot[0].active = 0; // what stealing without the fade would do
    render(&g_ep, SR / 10, SR / 10);
    const double cut = max_d2(g_l + SR / 20, SR / 10);
    CHECK(cut > 5.0 * max_d2(g_l + SR / 20, SR / 20));
    // Repeating a key restrikes it without a click either.
    fresh(1);
    fw_epiano_note_on(&g_ep, 48, 120);
    render(&g_ep, 0, SR / 5);
    const double one = max_d2(g_l, SR / 5);
    fw_epiano_note_on(&g_ep, 48, 120);
    render(&g_ep, 0, SR / 5);
    CHECK(max_d2(g_l, SR / 5) < 1.25 * one && fw_epiano_voices(&g_ep) == 1);
}

// ---------------------------------------------------------------- DC

void test_epiano_no_dc(void) {
    for (int model = 0; model < 2; ++model) {
        fresh(model);
        set(&g_ep, FW_EP_P_DRIVE, 1.0f); // the most asymmetric the pickups get
        fw_epiano_sustain(&g_ep, 1);
        static const int chord[] = {36, 48, 55, 60, 64, 67};
        for (int k = 0; k < 6; ++k) fw_epiano_note_on(&g_ep, chord[k], 127);
        render(&g_ep, 0, SR * 3);
        // DC = the Hann-weighted mean over 1-3 s (a plain mean lets the
        // decaying tones themselves leak in at ~0.1-0.3% of their level).
        double mean_l = 0.0, mean_r = 0.0, wsum = 0.0;
        for (int i = SR; i < 3 * SR; ++i) {
            const double w = 0.5 - 0.5 * cos(2.0 * 3.14159265358979323846 * (i - SR) / (2.0 * SR));
            mean_l += w * g_l[i], mean_r += w * g_r[i], wsum += w;
        }
        mean_l /= wsum, mean_r /= wsum;
        const double level = rms(g_l + SR, 2 * SR);
        // (level > 0.2 V: still sounding 1-3 s in; REED rings shorter than TINE)
        CHECK(fabs(mean_l) < 0.002 * level && fabs(mean_r) < 0.002 * level && level > 0.2);
        printf("    %s DC, 6-note chord at full drive: mean %.5f V / %.5f V (rms %.2f V)\n", model ? "TINE" : "REED",
               mean_l, mean_r, level);
    }
}

// ---------------------------------------------------------------- tremolo

void test_epiano_tremolo(void) {
    // TINE: auto-pan (L and R move in opposite directions, total power ~flat).
    fresh(1);
    set(&g_ep, FW_EP_P_TREM_DEPTH, 1.0f);
    set(&g_ep, FW_EP_P_TREM_RATE, 4.0f);
    set(&g_ep, FW_EP_P_DECAY, 1.0f);
    fw_epiano_note_on(&g_ep, 57, 100);
    render(&g_ep, 0, SR);
    const int q = SR / 16; // quarter of a 4 Hz cycle
    double corr = 0.0;
    for (int w = 0; w < 8; ++w) {
        const double l1 = rms(g_l + w * q, q / 4), r1 = rms(g_r + w * q, q / 4);
        corr += (l1 - r1) * (w % 4 == 1 ? 1 : w % 4 == 3 ? -1 : 0);
    }
    CHECK(fabs(corr) > 0.01);
    // REED: the same on both sides.
    fresh(0);
    set(&g_ep, FW_EP_P_TREM_DEPTH, 1.0f);
    fw_epiano_note_on(&g_ep, 57, 100);
    render(&g_ep, 0, SR / 2);
    int same = 1;
    for (int i = 0; i < SR / 2; ++i) same &= g_l[i] == g_r[i];
    CHECK(same);
}

// ---------------------------------------------------------------- CPU

void test_epiano_cpu(void) {
    fresh(1);
    set(&g_ep, FW_EP_P_DECAY, 1.0f);
    fw_epiano_sustain(&g_ep, 1);
    for (int k = 0; k < 12; ++k) fw_epiano_note_on(&g_ep, 36 + 3 * k, 100);
    // Best of 3 runs of 1/2 s each (the laptop's background load only ever adds time).
    const double secs = 0.5;
    double pct = 1e9;
    for (int run = 0; run < 3; ++run) {
        const clock_t t0 = clock();
        for (int i = 0; i < (int)(secs * SR) / FW_BLOCK; ++i) g_ep.m.cls->process(&g_ep.m, FW_BLOCK);
        pct = fmin(pct, 100.0 * (double)(clock() - t0) / CLOCKS_PER_SEC / secs);
    }
    printf("    EPIANO, 12 voices sounding (TINE): %.1f%% of one core in real time (best of 3)\n", pct);
    CHECK(fw_epiano_voices(&g_ep) == 12);
    CHECK(pct < 25.0);
}

// ---------------------------------------------------------------- PLAY

static FwEngine g_e;
static float g_st[FW_BLOCK * 2];

static FwEpiano* add_epiano(FwEngine* e) {
    const int id = fw_graph_add(&e->graph, "EPIANO", NULL, 0, 2, 0, 0);
    fw_engine_pump(e);
    tu_adopt(e);
    FwNode* n = fw_graph_node(&e->graph, id);
    return n ? (FwEpiano*)n->m : NULL;
}

static void blocks(int k) {
    for (int i = 0; i < k; ++i) fw_engine_render(&g_e, g_st, FW_BLOCK);
}

void test_instrument_switching(void) {
    // The list: every instrument in the registry, SYNTH first.
    CHECK(fw_instrument_count() >= 2);
    CHECK(fw_instrument_at(0)->cls == &fw_midi_cv_class && strcmp(fw_instrument_at(0)->cls->instrument, "SYNTH") == 0);
    CHECK(fw_instrument_find("EPIANO") && fw_instrument_find("EPIANO")->cls == &fw_epiano_class);
    CHECK(fw_instrument_index(&fw_epiano_class) >= 1 && fw_instrument_index(&fw_vco_class) == -1);

    tu_engine_classic(&g_e, SR);
    FwEpiano* ep = add_epiano(&g_e);
    CHECK(ep != NULL);
    if (!ep) return;
    FwMidiCv* kb = (FwMidiCv*)tu_mod(&g_e, "KEYBOARD");
    CHECK(fw_midi_router_play(&g_e.router) == &fw_midi_cv_class);

    // PLAY = SYNTH: the synth plays, the piano doesn't.
    tu_route(&g_e, fw_midi_note_on(1, 60, 100));
    blocks(4);
    CHECK(fw_midi_cv_sounding(kb) == 60 && fw_epiano_voices(ep) == 0);
    // Switch with the key held: the synth lets go at the next block ...
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    blocks(1);
    CHECK(fw_midi_cv_sounding(kb) == -1 && kb->m.out[FW_MCV_OUT_GATE][0] == 0.0f);
    // ... and the next notes go to the piano.
    tu_route(&g_e, fw_midi_note_on(1, 64, 100));
    tu_route(&g_e, fw_midi_cc(1, 64, 127)); // pedal down
    blocks(4);
    CHECK(fw_epiano_voices(ep) == 1 && fw_midi_cv_sounding(kb) == -1);
    tu_route(&g_e, fw_midi_note_off(1, 60)); // the old key coming up: harmless
    // Switch back with the piano's key held and the pedal down: it lets go
    // smoothly (damped: no step in its output).
    double before = 0.0, across = 0.0;
    for (int i = 0; i < 20; ++i) {
        blocks(1);
        before = fmax(before, max_d2(ep->m.out[FW_EP_OUT_L], FW_BLOCK));
    }
    fw_midi_router_set_play(&g_e.router, &fw_midi_cv_class);
    for (int i = 0; i < 200; ++i) {
        blocks(1);
        across = fmax(across, max_d2(ep->m.out[FW_EP_OUT_L], FW_BLOCK));
    }
    CHECK(fw_epiano_voices(ep) == 0 && ep->pedal == 0);
    CHECK(across <= before * 1.01 + 1e-6);
    tu_route(&g_e, fw_midi_note_off(1, 64));
    tu_route(&g_e, fw_midi_note_on(1, 62, 100));
    blocks(2);
    CHECK(fw_midi_cv_sounding(kb) == 62 && fw_epiano_voices(ep) == 0);
    tu_route(&g_e, fw_midi_note_off(1, 62));

    // LISTEN = OWN: the piano on channel 2 plays whatever PLAY says (a layer
    // or a split), and switching PLAY doesn't release it.
    tu_set(&ep->m, "CHANNEL", 2);
    tu_set(&ep->m, "LISTEN", 1);
    tu_route(&g_e, fw_midi_note_on(2, 70, 100));
    blocks(2);
    CHECK(fw_epiano_voices(ep) == 1 && fw_midi_cv_sounding(kb) == -1); // the synth is on channel 1
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    blocks(2);
    CHECK(fw_epiano_voices(ep) == 1);
    tu_route(&g_e, fw_midi_note_on(1, 72, 100)); // channel 1 with PLAY = EPIANO: nobody (the piano is on 2 only)
    blocks(2);
    CHECK(fw_epiano_voices(ep) == 1 && fw_midi_cv_sounding(kb) == -1);
    tu_route(&g_e, fw_midi_note_off(2, 70));
    tu_route(&g_e, fw_midi_note_off(1, 72));
    tu_set(&ep->m, "LISTEN", 0);
    tu_set(&ep->m, "CHANNEL", 0);

    // The PLAY buttons, MIDI-learned: a press is the CC going above 63.
    fw_learn_set(&g_e.router.learn, FW_LEARN_ID_PLAY, FW_LEARN_PLAY_NEXT, 1, 20);
    fw_learn_set(&g_e.router.learn, FW_LEARN_ID_PLAY, FW_LEARN_PLAY_PREV, 1, 21);
    tu_route(&g_e, fw_midi_cc(1, 20, 127));
    tu_route(&g_e, fw_midi_cc(1, 20, 100)); // still down
    tu_route(&g_e, fw_midi_cc(1, 20, 0));
    tu_route(&g_e, fw_midi_cc(1, 20, 127));
    tu_route(&g_e, fw_midi_cc(1, 21, 127));
    CHECK(fw_midi_router_take_play_nudge(&g_e.router) == 1); // +1 +1 -1
    CHECK(fw_midi_router_take_play_nudge(&g_e.router) == 0);
    // Learning arms the PLAY button like a knob.
    fw_learn_arm(&g_e.router.learn, FW_LEARN_ID_PLAY, FW_LEARN_PLAY_PREV);
    tu_route(&g_e, fw_midi_cc(3, 22, 127));
    int ch, cc;
    CHECK(fw_learn_get(&g_e.router.learn, FW_LEARN_ID_PLAY, FW_LEARN_PLAY_PREV, &ch, &cc) && ch == 3 && cc == 22);
    CHECK(fw_midi_router_take_play_nudge(&g_e.router) == 0); // learning isn't pressing
    tu_route(&g_e, fw_midi_cc(3, 22, 0));
    tu_route(&g_e, fw_midi_cc(3, 22, 127));
    CHECK(fw_midi_router_take_play_nudge(&g_e.router) == -1);

    // PLAY and the buttons' mappings are part of the patch.
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    char* text = fw_patch_save_text(&g_e);
    CHECK(text && strstr(text, "\nplay EPIANO\n") && strstr(text, "map 1 20 play \"NEXT\"") &&
          strstr(text, "map 3 22 play \"PREV\""));
    fw_midi_router_set_play(&g_e.router, NULL);
    FwPatchLoadInfo info;
    CHECK(text && fw_patch_load_text(&g_e, text, &info) == 0 && info.skipped == 0);
    CHECK(fw_midi_router_play(&g_e.router) == &fw_epiano_class);
    CHECK(fw_learn_get(&g_e.router.learn, FW_LEARN_ID_PLAY, FW_LEARN_PLAY_NEXT, &ch, &cc) && ch == 1 && cc == 20);
    fw_free(text);
    // An older patch (no play line) plays the SYNTH.
    CHECK(fw_patch_load_classic(&g_e) == 0 && fw_midi_router_play(&g_e.router) == &fw_midi_cv_class);
    printf("    PLAY: SYNTH <-> EPIANO with notes held (released at the next block, no step), LISTEN OWN, learned buttons, in the patch\n");
}

// ---------------------------------------------------------------- the two models, by ear

// In-place radix-2 FFT (n a power of two).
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

#define FFT_N 16384
static double g_re[FFT_N], g_im[FFT_N];

// Power spectrum (Hann) of x[at .. at + n), n <= FFT_N (zero-padded); g_re holds |X|^2.
static void power(const float* x, int at, int n) {
    for (int i = 0; i < FFT_N; ++i) {
        g_re[i] = i < n ? x[at + i] * (0.5 - 0.5 * cos(2.0 * 3.14159265358979323846 * i / (n - 1))) : 0.0;
        g_im[i] = 0.0;
    }
    fft(g_re, g_im, FFT_N);
    for (int i = 0; i <= FFT_N / 2; ++i) g_re[i] = g_re[i] * g_re[i] + g_im[i] * g_im[i];
}

// Energy between f1 and f2 Hz in the last power().
static double band(double f1, double f2) {
    double s = 0.0;
    for (int i = (int)ceil(f1 * FFT_N / SR); i <= (int)(f2 * FFT_N / SR) && i <= FFT_N / 2; ++i) s += g_re[i];
    return s;
}

#define N_BANDS 22 // third octaves relative to the pitch: f0 x 0.5 .. x 64 (timbre, not pitch)
// Third-octave levels around multiples of f0, in dB relative to the
// segment's total (loudness matched); bands above 16 kHz count as silent.
static void profile(const float* x, int at, int n, double f0, double* db) {
    power(x, at, n);
    double e[N_BANDS], tot = 1e-30;
    for (int b = 0; b < N_BANDS; ++b) {
        const double fc = f0 * pow(2.0, (b - 3) / 3.0);
        e[b] = fc > 16000.0 ? 0.0 : band(fc * pow(2.0, -1.0 / 6.0), fc * pow(2.0, 1.0 / 6.0));
        tot += e[b];
    }
    for (int b = 0; b < N_BANDS; ++b) db[b] = 10.0 * log10(e[b] / tot + 1e-12);
}

// Mean |dB difference| over the bands that matter (above -50 dB in either).
static double profile_distance(const double* a, const double* b) {
    double s = 0.0;
    int k = 0;
    for (int i = 0; i < N_BANDS; ++i)
        if (a[i] > -50.0 || b[i] > -50.0) s += fabs(fmax(a[i], -60.0) - fmax(b[i], -60.0)), ++k;
    return k ? s / k : 0.0;
}

// One note, default knobs, 2.5 s (0.6 s held); left channel in g_l.
static void play_note(int model, int note, int vel) {
    fresh(model);
    fw_epiano_note_on(&g_ep, note, vel);
    render(&g_ep, 0, SR * 6 / 10);
    fw_epiano_note_off(&g_ep, note);
    render(&g_ep, SR * 6 / 10, SR * 19 / 10);
}

// Harmonic h's energy (+/- a quarter tone) in the last power().
static double harm(double f0, int h) { return band(h * f0 * 0.97, h * f0 * 1.03); }

#define ATTACK_N (SR * 8 / 100) // 0 .. 80 ms: the strike
#define BODY_AT (SR * 15 / 100) // 150 .. 490 ms: the sustain
#define BODY_N 16384

// The same notes on both models: their spectra must differ clearly. The
// distance is the mean difference of loudness-matched third-octave levels
// (dB), attack and sustain each; THRESHOLD: >= 6 dB on average over the
// notes, and no single note/segment under 3 dB. (For scale: the same model
// one semitone apart measures about 1-2 dB; a pure sine vs a square wave of
// the same pitch about 15 dB.)
void test_epiano_models_differ(void) {
    static const int notes[] = {40, 52, 60, 67, 76};
    static const int vels[] = {50, 120};
    double sum = 0.0, worst = 1e9, lvl[2] = {0, 0};
    int k = 0;
    for (size_t ni = 0; ni < sizeof notes / sizeof *notes; ++ni)
        for (size_t vi = 0; vi < 2; ++vi) {
            double pa[2][N_BANDS], pb[2][N_BANDS];
            play_note(FW_EP_MODEL_REED, notes[ni], vels[vi]);
            lvl[0] += rms(g_l, SR);
            const double f0 = note_hz(notes[ni]);
            profile(g_l, 0, ATTACK_N, f0, pa[0]);
            profile(g_l, BODY_AT, BODY_N, f0, pa[1]);
            play_note(FW_EP_MODEL_TINE, notes[ni], vels[vi]);
            lvl[1] += rms(g_l, SR);
            profile(g_l, 0, ATTACK_N, f0, pb[0]);
            profile(g_l, BODY_AT, BODY_N, f0, pb[1]);
            printf("      note %d vel %3d: attack %.1f dB, sustain %.1f dB\n", notes[ni], vels[vi],
                   profile_distance(pa[0], pb[0]), profile_distance(pa[1], pb[1]));
            for (int s = 0; s < 2; ++s) {
                const double d = profile_distance(pa[s], pb[s]);
                sum += d, ++k;
                worst = fmin(worst, d);
            }
        }
    // Calibration: one model a semitone apart must read as close.
    double c1[N_BANDS], c2[N_BANDS];
    play_note(FW_EP_MODEL_TINE, 60, 100);
    profile(g_l, BODY_AT, BODY_N, note_hz(60), c1);
    play_note(FW_EP_MODEL_TINE, 61, 100);
    profile(g_l, BODY_AT, BODY_N, note_hz(61), c2);
    const double same = profile_distance(c1, c2);
    printf("    REED vs TINE spectra: mean %.1f dB, least %.1f dB (need >= 6 / 3); TINE C4 vs C#4: %.1f dB\n",
           sum / k, worst, same);
    // Not just a level difference: the same notes come out about as loud (within 4 dB).
    const double ldb = 20.0 * log10(lvl[0] / lvl[1]);
    printf("    level REED vs TINE over the same notes (first second): %+.1f dB\n", ldb);
    CHECK(fabs(ldb) < 4.0);
    CHECK(sum / k >= 6.0);
    CHECK(worst >= 3.0);
    CHECK(same < 3.0);
}

// Energy of the last power() above f Hz over the total.
static double share_above(double f) { return band(f, SR / 2.0) / (band(20.0, SR / 2.0) + 1e-30); }
static double dbr(double r) { return 10.0 * log10(r + 1e-30); }

// The character each model is meant to have, by ear:
//   REED: odd-harmonic bark when hard, percussive attack, dark-going sustain,
//         thick midrange;
//   TINE: a high ping in the attack (even soft), a pure sustain that growls
//         when hard, a long decay.
void test_epiano_model_character(void) {
    const int note = 52; // E3
    const double f0 = note_hz(note);
    // REED hard: odd harmonics over even in the attack.
    play_note(FW_EP_MODEL_REED, note, 120);
    power(g_l, 0, ATTACK_N);
    const double odd = harm(f0, 3) + harm(f0, 5) + harm(f0, 7), even = harm(f0, 2) + harm(f0, 4) + harm(f0, 6);
    const double odd_even = dbr(odd / even), reed_h3 = dbr(harm(f0, 3) / harm(f0, 1));
    const double reed_top_attack = share_above(2500.0);
    power(g_l, BODY_AT, BODY_N);
    const double reed_top_body = share_above(2500.0);

    // TINE soft: the ping (partials from x5 up) in the attack, a pure body.
    play_note(FW_EP_MODEL_TINE, note, 50);
    power(g_l, 0, ATTACK_N);
    const double tine_ping = share_above(5.0 * f0);
    power(g_l, BODY_AT, BODY_N);
    double tine_soft_h = 0.0;
    for (int h = 2; h <= 8; ++h) tine_soft_h += harm(f0, h);
    tine_soft_h /= harm(f0, 1);

    play_note(FW_EP_MODEL_REED, note, 50);
    power(g_l, 0, ATTACK_N);
    const double reed_ping = share_above(5.0 * f0);
    power(g_l, BODY_AT, BODY_N);
    double reed_soft_h = 0.0;
    for (int h = 2; h <= 8; ++h) reed_soft_h += harm(f0, h);
    reed_soft_h /= harm(f0, 1);
    // TINE hard: the growl (harmonics in the body, hard over soft).
    play_note(FW_EP_MODEL_TINE, note, 127);
    power(g_l, BODY_AT, BODY_N);
    double tine_hard_h = 0.0;
    for (int h = 2; h <= 8; ++h) tine_hard_h += harm(f0, h);
    tine_hard_h /= harm(f0, 1);
    // Midrange: C3's sustain (velocity 100), harmonics 2-6 (260 Hz - 790 Hz) over the fundamental.
    double mid[2];
    for (int model = 0; model < 2; ++model) {
        play_note(model, 48, 100);
        power(g_l, BODY_AT, BODY_N);
        double h26 = 0.0;
        for (int h = 2; h <= 6; ++h) h26 += harm(note_hz(48), h);
        mid[model] = dbr(h26 / harm(note_hz(48), 1));
    }
    // Decay with the key held: level 2.0-2.5 s against 0.1-0.3 s.
    double fall[2];
    for (int model = 0; model < 2; ++model) {
        fresh(model);
        fw_epiano_note_on(&g_ep, 60, 100);
        render(&g_ep, 0, SR * 5 / 2);
        fall[model] = 20.0 * log10(rms(g_l + 2 * SR, SR / 2) / rms(g_l + SR / 10, SR / 5));
    }
    printf("    REED hard: odd/even harmonics %+.1f dB, H3 %+.1f dB re H1; top (>2.5 kHz) %.1f dB attack -> %.1f dB "
           "sustain; C3 sustain H2-H6 re H1 %.1f dB (TINE %.1f dB)\n",
           odd_even, reed_h3, dbr(reed_top_attack), dbr(reed_top_body), mid[0], mid[1]);
    printf("    TINE: ping (x5 and up) in a soft attack %.1f dB (REED %.1f dB); body harmonics soft %.1f%% (REED %.1f%%), "
           "hard %.1f%%\n",
           dbr(tine_ping), dbr(reed_ping), 100.0 * tine_soft_h, 100.0 * reed_soft_h, 100.0 * tine_hard_h);
    printf("    decay, key held, C4: 2 s later REED %.1f dB, TINE %.1f dB\n", fall[0], fall[1]);
    CHECK(odd_even > 6.0 && reed_h3 > -20.0);      // REED barks in odd harmonics
    CHECK(dbr(reed_top_body) < dbr(reed_top_attack) - 10.0); // ... and its sustain goes dark
    CHECK(mid[0] > mid[1] + 4.0);                  // ... with a thicker middle
    CHECK(dbr(tine_ping) > dbr(reed_ping) + 6.0);   // TINE pings, even soft
    CHECK(tine_soft_h < 0.5 * reed_soft_h && tine_soft_h < 0.05); // a pure sustain when soft
    CHECK(tine_hard_h > 5.0 * tine_soft_h);        // ... that growls when hard
    CHECK(fall[1] > fall[0] + 6.0);                // TINE rings longer
}

// ---------------------------------------------------------------- MODEL reaches the audio engine

static float g_cap[SR];

// Play C4 (velocity 100) through the router on the engine, capture 0.34 s
// of the engine's left output after the first 150 ms, then let go and wait
// until it is silent. Returns the model the sounding voice used.
static const FwEpModel* engine_note(FwEpiano* ep) {
    tu_route(&g_e, fw_midi_note_on(1, 60, 100));
    const FwEpModel* used = NULL;
    const int skip = BODY_AT / FW_BLOCK, take = BODY_N / FW_BLOCK;
    for (int b = 0; b < skip + take; ++b) {
        fw_engine_render(&g_e, g_st, FW_BLOCK);
        if (b >= skip) // what is heard: the engine's output (left), EPIANO -> OUTPUT
            for (int i = 0; i < FW_BLOCK; ++i) g_cap[(b - skip) * FW_BLOCK + i] = g_st[2 * i];
        for (int i = 0; i < FW_EP_SLOTS && !used; ++i)
            if (ep->slot[i].active && ep->slot[i].note == 60) used = ep->slot[i].model;
    }
    tu_route(&g_e, fw_midi_note_off(1, 60));
    for (int b = 0; b < 400 && fw_epiano_voices(ep) > 0; ++b) fw_engine_render(&g_e, g_st, FW_BLOCK);
    for (int b = 0; b < 40; ++b) fw_engine_render(&g_e, g_st, FW_BLOCK); // the fades too
    return used;
}

// Which model the captured sound is: distance of its spectrum to each
// model's own (rendered directly); returns REED/TINE or -1 if unclear.
static int sounds_like(void) {
    double cap[N_BANDS], ref[2][N_BANDS];
    profile(g_cap, 0, BODY_N, note_hz(60), cap);
    for (int model = 0; model < 2; ++model) {
        play_note(model, 60, 100);
        profile(g_l, BODY_AT, BODY_N, note_hz(60), ref[model]);
    }
    const double d0 = profile_distance(cap, ref[0]), d1 = profile_distance(cap, ref[1]);
    return d0 + 3.0 < d1 ? FW_EP_MODEL_REED : d1 + 3.0 < d0 ? FW_EP_MODEL_TINE : -1;
}

static FwEpiano* node_epiano(int* id) {
    for (int i = 0; i < g_e.graph.n_nodes; ++i) {
        FwNode* n = g_e.graph.node[i];
        if (n->m && n->m->cls == &fw_epiano_class) {
            if (id) *id = n->id;
            return (FwEpiano*)n->m;
        }
    }
    return NULL;
}

static const char* node_tag(int id) {
    const FwNode* n = fw_graph_node(&g_e.graph, id);
    const FwPanelLayout* lay = n ? rk_panel(n->type) : NULL;
    return lay && lay->tag ? lay->tag(n->m) : "";
}

// The MODEL switch, moved the way the panel moves it (an edit with undo),
// changes what the engine plays and what the panel's header says; and the
// model a patch was saved with is the one it plays after loading.
void test_epiano_model_reaches_engine(void) {
    tu_engine_empty(&g_e, SR);
    int id = fw_graph_add(&g_e.graph, "EPIANO", NULL, 0, 2, 0, 0);
    const int out = fw_graph_add(&g_e.graph, "OUTPUT", NULL, 20, 2, 0, 0);
    CHECK(fw_graph_connect_named(&g_e.graph, id, "l", out, "l") == 0 && fw_graph_connect_named(&g_e.graph, id, "r", out, "r") == 0);
    fw_engine_pump(&g_e);
    tu_adopt(&g_e);
    FwEpiano* ep = node_epiano(&id);
    CHECK(ep != NULL);
    if (!ep) return;
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    static RkEdit ed;
    rk_edit_init(&ed, &g_e.graph, &g_e.router.learn);

    // Default: TINE.
    CHECK(engine_note(ep) == &fw_ep_model_tine && sounds_like() == FW_EP_MODEL_TINE);
    CHECK(strcmp(node_tag(id), "TINE") == 0);
    // Switch to REED as the panel does: the next note is REED, by its sound too.
    rk_edit_param_set(&ed, id, FW_EP_P_MODEL, 0.0f);
    rk_edit_param_end(&ed);
    CHECK(strcmp(node_tag(id), "REED") == 0);
    CHECK(engine_note(ep) == &fw_ep_model_reed && sounds_like() == FW_EP_MODEL_REED);
    // Undo: back to TINE.
    const char* what = NULL;
    CHECK(rk_edit_undo(&ed, &what) == 0);
    CHECK(strcmp(node_tag(id), "TINE") == 0 && engine_note(ep) == &fw_ep_model_tine);
    CHECK(rk_edit_redo(&ed, &what) == 0 && strcmp(node_tag(id), "REED") == 0);

    // Patches, both ways: saved REED loads REED, saved TINE loads TINE.
    for (int want = 0; want < 2; ++want) {
        fw_param_set_value(&ep->m.params[FW_EP_P_MODEL], (float)want);
        char* text = fw_patch_save_text(&g_e);
        CHECK(text != NULL);
        if (!text) break;
        fw_param_set_value(&ep->m.params[FW_EP_P_MODEL], (float)!want); // the live one differs
        FwPatchLoadInfo info;
        CHECK(fw_patch_load_text(&g_e, text, &info) == 0 && info.skipped == 0);
        fw_free(text);
        tu_adopt(&g_e);
        ep = node_epiano(&id);
        CHECK(ep != NULL);
        if (!ep) break;
        fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
        CHECK(lroundf(fw_param_target_value(&ep->m.params[FW_EP_P_MODEL])) == want);
        CHECK(strcmp(node_tag(id), want ? "TINE" : "REED") == 0);
        const FwEpModel* used = engine_note(ep);
        CHECK(used == (want ? &fw_ep_model_tine : &fw_ep_model_reed) && sounds_like() == want);
    }
    rk_edit_free(&ed);
    fw_engine_free(&g_e);
    printf("    MODEL switch -> engine: edit, undo / redo, patch save + load (both models): voice model, sound and header agree\n");
}

// ---------------------------------------------------------------- pitch bend and mod wheel

static double cents_of(float ratio) { return 1200.0 * log2((double)ratio); }

static void msg(FwEpiano* e, FwMidiMsg m) { fw_epiano_midi(&e->m, &m); }

// The pitch a held C4 sounds at (Hz), measured 120-370 ms after the note.
static double bent_pitch(int model, float range, float amount, double expect) {
    fresh(model);
    set(&g_ep, FW_EP_P_BEND, range);
    set(&g_ep, FW_EP_P_DECAY, 1.0f);
    fw_epiano_note_on(&g_ep, 60, 70);
    msg(&g_ep, fw_midi_bend(1, amount));
    render(&g_ep, 0, SR * 37 / 100);
    return peak_near(g_l + SR * 12 / 100, SR / 4, expect);
}

void test_epiano_pitch_bend(void) {
    // Range: full bend up / down = BEND semitones, both models.
    static const float ranges[] = {2.0f, 7.0f, 12.0f};
    double worst = 0.0;
    for (int model = 0; model < 2; ++model)
        for (int r = 0; r < 3; ++r)
            for (int dir = -1; dir <= 1; dir += 2) {
                const double want = note_hz(60) * pow(2.0, dir * ranges[r] / 12.0);
                const double got = bent_pitch(model, ranges[r], (float)dir, want);
                worst = fmax(worst, fabs(1200.0 * log2(got / want)));
            }
    const double half = bent_pitch(FW_EP_MODEL_TINE, 2.0f, 0.5f, note_hz(61)); // half way: one semitone
    const double none = bent_pitch(FW_EP_MODEL_TINE, 0.0f, 1.0f, note_hz(60)); // BEND 0: no bend
    CHECK(worst < 1.0);
    CHECK(fabs(1200.0 * log2(half / note_hz(61))) < 1.0 && fabs(1200.0 * log2(none / note_hz(60))) < 1.0);
    CHECK(fabs(g_ep.m.params[FW_EP_P_BEND].desc->def - 2.0f) < 1e-6f && g_ep.m.params[FW_EP_P_BEND].desc->max == 12.0f);

    // Smoothing: a coarse bend (a 7-bit wheel: 16 steps of 1/16, one every 10 ms)
    // reaches the voices as a glide: the pitch moves at most a fraction of a
    // step per 8-sample chunk (unsmoothed: a whole step, 12.5 cents, at once).
    fresh(FW_EP_MODEL_TINE);
    fw_epiano_note_on(&g_ep, 60, 70);
    double biggest = 0.0, last = 0.0;
    for (int step = 1; step <= 16; ++step) {
        msg(&g_ep, fw_midi_bend(1, step / 16.0f));
        for (int c = 0; c < SR / 100 / FW_EP_CHUNK; ++c) {
            g_ep.m.cls->process(&g_ep.m, FW_EP_CHUNK);
            const double now = cents_of(g_ep.slot[0].v.ratio);
            biggest = fmax(biggest, fabs(now - last));
            last = now;
        }
    }
    for (int c = 0; c < SR / 10 / FW_EP_CHUNK; ++c) g_ep.m.cls->process(&g_ep.m, FW_EP_CHUNK);
    const double settled = cents_of(g_ep.slot[0].v.ratio);
    CHECK(biggest < 0.25 * 12.5);
    CHECK(fabs(settled - 200.0) < 0.1);
    // ... and a full-range jump (one message, 0 -> +12 semitones) has no click:
    // the output's sharpest corner is no worse than the same note played bent.
    double jump = 0.0, steady = 0.0;
    for (int pass = 0; pass < 2; ++pass) {
        fresh(FW_EP_MODEL_TINE);
        set(&g_ep, FW_EP_P_BEND, 12.0f);
        if (pass) msg(&g_ep, fw_midi_bend(1, 1.0f));
        fw_epiano_note_on(&g_ep, 60, 70);
        render(&g_ep, 0, SR / 5);
        if (!pass) msg(&g_ep, fw_midi_bend(1, 1.0f));
        render(&g_ep, 0, SR / 10);
        *(pass ? &steady : &jump) = max_d2(g_l, SR / 10);
    }
    CHECK(jump <= 1.05 * steady);

    // Channel: only the channel EPIANO listens to (CHANNEL 2 here).
    fresh(FW_EP_MODEL_TINE);
    set(&g_ep, FW_EP_P_CHANNEL, 2.0f);
    msg(&g_ep, fw_midi_bend(1, 1.0f));
    CHECK(g_ep.bend == 0.0f);
    msg(&g_ep, fw_midi_bend(2, -1.0f));
    CHECK(g_ep.bend == -1.0f);
    msg(&g_ep, fw_midi_cc(1, 1, 127));
    CHECK(g_ep.mod == 0.0f);
    msg(&g_ep, fw_midi_cc(2, 1, 127));
    CHECK(g_ep.mod == 1.0f);
    msg(&g_ep, fw_midi_cc(2, 121, 0)); // reset all controllers
    CHECK(g_ep.bend == 0.0f && g_ep.mod == 0.0f);
    printf("    bend range (2/7/12 st, up and down, both models): worst %.2f cents; coarse bend glides: at most %.2f "
           "cents per chunk; full jump corner %.4f vs steady %.4f\n",
           worst, biggest, jump, steady);
}

// The wheel, at `wheel` (0..1), for a held note; knobs as set.
static void wheel_note(int model, int dest, int vel, float wheel) {
    fresh(model);
    set(&g_ep, FW_EP_P_MOD_DEST, (float)dest);
    set(&g_ep, FW_EP_P_DECAY, 1.0f);
    msg(&g_ep, fw_midi_cc(1, 1, (int)lroundf(wheel * 127.0f)));
    fw_epiano_note_on(&g_ep, 57, vel);
    render(&g_ep, 0, SR);
}

// TINE's auto-pan swing: the largest |L - R| / (|L| + |R|) over 10 ms windows.
static double pan_swing(void) {
    double m = 0.0;
    for (int w = SR / 5; w + SR / 100 <= SR; w += SR / 100) {
        const double l = rms(g_l + w, SR / 100), r = rms(g_r + w, SR / 100);
        m = fmax(m, fabs(l - r) / (l + r + 1e-12));
    }
    return m;
}

static double harmonics_57(void) { // (H2 + H3) / H1, 200-600 ms
    const float* x = g_l + SR / 5;
    const int n = SR * 4 / 10;
    const double f0 = note_hz(57);
    return hypot(mag_at(x, n, 2.0 * f0), mag_at(x, n, 3.0 * f0)) / mag_at(x, n, f0);
}


void test_epiano_mod_wheel(void) {
    CHECK(g_ep.m.params[FW_EP_P_MOD_DEST].desc->def == (float)FW_EP_MOD_TREM); // TREM DEPTH by default
    // TREM DEPTH (TINE: auto-pan): none without the wheel; the wheel adds to the knob.
    wheel_note(FW_EP_MODEL_TINE, FW_EP_MOD_TREM, 90, 0.0f);
    const double pan0 = pan_swing();
    wheel_note(FW_EP_MODEL_TINE, FW_EP_MOD_TREM, 90, 1.0f);
    const double pan1 = pan_swing();
    fresh(FW_EP_MODEL_TINE); // knob 0.3 + wheel 0.4 = knob 0.7
    set(&g_ep, FW_EP_P_TREM_DEPTH, 0.3f), set(&g_ep, FW_EP_P_DECAY, 1.0f);
    msg(&g_ep, fw_midi_cc(1, 1, 51)); // 51/127 = 0.40
    fw_epiano_note_on(&g_ep, 57, 90);
    render(&g_ep, 0, SR);
    const double pan_sum = pan_swing();
    fresh(FW_EP_MODEL_TINE);
    set(&g_ep, FW_EP_P_TREM_DEPTH, 0.3f + 51.0f / 127.0f), set(&g_ep, FW_EP_P_DECAY, 1.0f);
    fw_epiano_note_on(&g_ep, 57, 90);
    render(&g_ep, 0, SR);
    const double pan_knob = pan_swing();
    CHECK(pan0 < 1e-6 && pan1 > 0.5);
    CHECK(fabs(pan_sum - pan_knob) < 0.02 * pan_knob);

    // DRIVE: more pickup harmonics with the wheel, both models; knob + wheel = the knob there.
    double dr[2][2];
    for (int model = 0; model < 2; ++model) {
        for (int w = 0; w < 2; ++w) {
            wheel_note(model, FW_EP_MOD_DRIVE, 90, w ? 0.6f : 0.0f);
            dr[model][w] = harmonics_57();
        }
        fresh(model);
        set(&g_ep, FW_EP_P_MOD_DEST, (float)FW_EP_MOD_DRIVE), set(&g_ep, FW_EP_P_DECAY, 1.0f);
        set(&g_ep, FW_EP_P_DRIVE, 0.3f + 76.0f / 127.0f);
        fw_epiano_note_on(&g_ep, 57, 90);
        render(&g_ep, 0, SR);
        const double by_knob = harmonics_57();
        wheel_note(model, FW_EP_MOD_DRIVE, 90, 76.0f / 127.0f); // DRIVE knob 0.3 (default) + wheel
        CHECK(dr[model][1] > 1.5 * dr[model][0]);
        CHECK(fabs(harmonics_57() - by_knob) < 0.02 * by_knob);
    }

    // TONE: brighter with the wheel; knob + wheel = the knob there.
    double tone_b[3]; // TINE played hard: content up high for TONE to pass or cut
    for (int k = 0; k < 3; ++k) {
        fresh(FW_EP_MODEL_TINE);
        set(&g_ep, FW_EP_P_MOD_DEST, (float)FW_EP_MOD_TONE), set(&g_ep, FW_EP_P_DECAY, 1.0f);
        set(&g_ep, FW_EP_P_TONE, k == 2 ? 0.2f + 64.0f / 127.0f : 0.2f);
        if (k == 1) msg(&g_ep, fw_midi_cc(1, 1, 64));
        fw_epiano_note_on(&g_ep, 57, 127);
        render(&g_ep, 0, SR);
        power(g_l, 0, ATTACK_N); // the attack's share above 2 kHz (the ping), dB
        tone_b[k] = dbr(share_above(2000.0));
    }
    CHECK(tone_b[1] > tone_b[0] + 3.0); // (a one-pole lowpass: the share above 2 kHz moves a few dB)
    CHECK(fabs(tone_b[1] - tone_b[2]) < 0.5);

    // VIBRATO: +/- FW_EP_VIBRATO_ST at full wheel, at TREM RATE; none without.
    double vib[2] = {0, 0};
    for (int w = 0; w < 2; ++w) {
        fresh(FW_EP_MODEL_TINE);
        set(&g_ep, FW_EP_P_MOD_DEST, (float)FW_EP_MOD_VIBRATO);
        msg(&g_ep, fw_midi_cc(1, 1, w ? 127 : 0));
        fw_epiano_note_on(&g_ep, 60, 90);
        for (int c = 0; c < SR / FW_EP_CHUNK; ++c) {
            g_ep.m.cls->process(&g_ep.m, FW_EP_CHUNK);
            if (c > SR / 10 / FW_EP_CHUNK) vib[w] = fmax(vib[w], fabs(cents_of(g_ep.slot[0].v.ratio)));
        }
    }
    CHECK(vib[0] == 0.0 && fabs(vib[1] - 100.0 * FW_EP_VIBRATO_ST) < 2.0);

    // Smoothing: the wheel moves as a glide (10 ms), not a step.
    fresh(FW_EP_MODEL_TINE);
    msg(&g_ep, fw_midi_cc(1, 1, 127));
    g_ep.m.cls->process(&g_ep.m, SR / 1000); // 1 ms
    const float after_1ms = g_ep.mod_now;
    for (int i = 0; i < 10; ++i) g_ep.m.cls->process(&g_ep.m, FW_BLOCK);
    for (int i = 0; i < 20; ++i) g_ep.m.cls->process(&g_ep.m, FW_BLOCK); // ~40 ms in
    CHECK(after_1ms > 0.0f && after_1ms < 0.2f && g_ep.mod_now > 0.95f);
    printf("    mod wheel: TREM pan swing %.2f -> %.2f (knob+wheel %.3f = knob %.3f); DRIVE harmonics REED %.1f%% -> "
           "%.1f%%, TINE %.1f%% -> %.1f%%; TONE: attack above 2 kHz %.1f -> %.1f dB; VIBRATO +/-%.1f cents; 1 ms after a jump %.2f\n",
           pan0, pan1, pan_sum, pan_knob, 100 * dr[0][0], 100 * dr[0][1], 100 * dr[1][0], 100 * dr[1][1], tone_b[0],
           tone_b[1], vib[1], after_1ms);
}

// Bend and the wheel on both instruments through the router, and switching
// PLAY lets go of them: nothing stays bent.
void test_bend_mod_switching(void) {
    tu_engine_classic(&g_e, SR);
    FwEpiano* ep = add_epiano(&g_e);
    FwMidiCv* kb = (FwMidiCv*)tu_mod(&g_e, "KEYBOARD");
    CHECK(ep && kb);
    if (!ep || !kb) return;
    // SYNTH: bend and the wheel reach MIDI-CV (pitch +2 st = 2/12 V, mod 10 V); not EPIANO.
    tu_route(&g_e, fw_midi_note_on(1, 60, 100));
    blocks(4);
    const float pitch0 = kb->m.out[FW_MCV_OUT_PITCH][0];
    tu_route(&g_e, fw_midi_bend(1, 1.0f));
    tu_route(&g_e, fw_midi_cc(1, 1, 127));
    blocks(60);
    CHECK(fabsf(kb->m.out[FW_MCV_OUT_PITCH][0] - pitch0 - 2.0f / 12.0f) < 1e-3f);
    CHECK(fabsf(kb->m.out[FW_MCV_OUT_MOD][0] - 10.0f) < 0.01f);
    CHECK(ep->bend == 0.0f && ep->mod == 0.0f);
    // Switch to EPIANO with the synth bent: MIDI-CV glides back to rest.
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    blocks(60);
    CHECK(kb->bend == 0.0f && fabsf(kb->bend_now) < 1e-3f && kb->m.out[FW_MCV_OUT_MOD][0] < 0.01f);
    // EPIANO: bend the piano, wheel up; its voice is bent.
    tu_route(&g_e, fw_midi_note_on(1, 64, 100));
    tu_route(&g_e, fw_midi_bend(1, -1.0f));
    tu_route(&g_e, fw_midi_cc(1, 1, 100));
    blocks(60);
    CHECK(ep->bend == -1.0f && fabs(cents_of(ep->slot[0].v.ratio) + 200.0) < 0.5 && kb->bend == 0.0f);
    // Back to SYNTH with the piano bent: it lets go, bend and wheel glide home.
    fw_midi_router_set_play(&g_e.router, &fw_midi_cv_class);
    blocks(300); // (and the damped notes die away)
    CHECK(ep->bend == 0.0f && fabsf(ep->bend_now) < 1e-3f && ep->mod == 0.0f && fw_epiano_voices(ep) == 0);
    // ... and the next EPIANO note starts unbent.
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    blocks(2);
    tu_route(&g_e, fw_midi_note_on(1, 67, 100));
    blocks(4);
    int found = 0;
    for (int i = 0; i < FW_EP_SLOTS; ++i)
        if (ep->slot[i].active && ep->slot[i].note == 67) {
            found = 1;
            CHECK(ep->slot[i].v.ratio == 1.0f);
        }
    CHECK(found);
    tu_route(&g_e, fw_midi_note_off(1, 67));
    // LISTEN OWN on channel 2: bend there whatever PLAY says, and switching doesn't reset it.
    tu_set(&ep->m, "LISTEN", 1);
    tu_set(&ep->m, "CHANNEL", 2);
    fw_midi_router_set_play(&g_e.router, &fw_midi_cv_class);
    blocks(2);
    tu_route(&g_e, fw_midi_bend(2, 0.5f));
    tu_route(&g_e, fw_midi_bend(1, 0.0f));
    blocks(2);
    CHECK(fabsf(ep->bend - 0.5f) < 1e-3f && kb->bend == 0.0f); // (14-bit MIDI: 0.5 is 0.49994)
    tu_route(&g_e, fw_midi_bend(1, -0.5f)); // the synth's channel: not the piano's
    blocks(2);
    CHECK(fabsf(ep->bend - 0.5f) < 1e-3f && fabsf(kb->bend + 0.5f) < 1e-3f);
    fw_midi_router_set_play(&g_e.router, &fw_epiano_class);
    blocks(4);
    CHECK(fabsf(ep->bend - 0.5f) < 1e-3f);
    printf("    bend / wheel: SYNTH +2 st and 10 V, EPIANO -200 cents; PLAY switches let go both ways; LISTEN OWN kept\n");
}
