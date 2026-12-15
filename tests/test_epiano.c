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
        double mean_l = 0.0, mean_r = 0.0;
        for (int i = SR; i < 3 * SR; ++i) mean_l += g_l[i], mean_r += g_r[i];
        mean_l /= 2 * SR, mean_r /= 2 * SR;
        const double level = rms(g_l + SR, 2 * SR);
        CHECK(fabs(mean_l) < 0.002 * level && fabs(mean_r) < 0.002 * level && level > 0.5);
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
    const double secs = 1.0;
    const clock_t t0 = clock();
    for (int i = 0; i < (int)(secs * SR) / FW_BLOCK; ++i) g_ep.m.cls->process(&g_ep.m, FW_BLOCK);
    const double pct = 100.0 * (double)(clock() - t0) / CLOCKS_PER_SEC / secs;
    CHECK(fw_epiano_voices(&g_ep) == 12);
    CHECK(pct < 25.0);
    printf("    EPIANO, 12 voices sounding (TINE): %.1f%% of one core in real time\n", pct);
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
