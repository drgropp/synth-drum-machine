// ANALOG by ear (6a follow-up): the knob reaches the engine the way the
// panel moves it (and through patch files), and 0 / 15 / 50 / 100% of it
// sound clearly different on the synth voice.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/analog.h"
#include "engine/alloc.h"
#include "engine/patch_file.h"
#include "engine/registry.h"
#include "midi/midi.h"
#include "rack/edit.h"
#include "test.h"
#include "test_util.h"
#include "tu_engine.h"

#define ESR 48000
#define PI_D 3.14159265358979323846
#define NH 24 // harmonics compared
static FwEngine g_ae, g_be;
static RkEdit g_aed;

// The ANALOG param index of a node, or -1.
static int analog_param(const FwNode* n) {
    for (int k = 0; n && k < n->m->cls->n_params; ++k)
        if (strcmp(n->m->cls->params[k].name, "ANALOG") == 0) return k;
    return -1;
}

// Every ANALOG knob of the patch to v: the way the panel turns it (ed), or
// directly (ed NULL). Returns how many.
static int set_all_analog(FwEngine* e, RkEdit* ed, float v) {
    int count = 0;
    for (int i = 0; i < e->graph.n_nodes; ++i) {
        FwNode* n = e->graph.node[i];
        const int p = analog_param(n);
        if (p < 0) continue;
        if (ed) {
            rk_edit_param_set(ed, n->id, p, fw_param_unmap(&n->m->cls->params[p], v));
            rk_edit_param_end(ed);
        } else {
            fw_param_set_value(&n->m->params[p], v);
        }
        ++count;
    }
    return count;
}

// How many ANALOG params the audio thread now runs at exactly v.
static int count_at(const FwEngine* e, float v) {
    int c = 0;
    for (int i = 0; i < e->graph.n_nodes; ++i) {
        const FwNode* n = e->graph.node[i];
        const int p = analog_param(n);
        if (p >= 0) c += n->m->params[p].value == v;
    }
    return c;
}

static float g_st[2 * 480];
static void render(FwEngine* e, float* out, int n) { // n a multiple of 480 (out may be NULL)
    for (int at = 0; at < n; at += 480) {
        fw_engine_render(e, g_st, 480);
        if (out)
            for (int i = 0; i < 480; ++i) out[at + i] = g_st[2 * i];
    }
}

// The same notes every time: 8 notes, 0.45 s each with 0.05 s gaps, then
// one note held for 3 s; through the router like a MIDI keyboard.
static const int k_notes[8] = {45, 52, 57, 48, 55, 60, 43, 50};
#define HELD_NOTE 57
#define NOTE_N (ESR * 45 / 100)
#define GAP_N (ESR * 5 / 100)
#define HELD_N (ESR * 3)
#define SEQ_N (8 * (NOTE_N + GAP_N) + HELD_N + GAP_N)
static int note_at(int k) { return k * (NOTE_N + GAP_N); }
#define HELD_AT (8 * (NOTE_N + GAP_N))

static void play_seq(FwEngine* e, float* out) {
    for (int k = 0; k < 9; ++k) {
        const int note = k < 8 ? k_notes[k] : HELD_NOTE;
        tu_route(e, fw_midi_note_on(1, note, 100));
        render(e, out + (k < 8 ? note_at(k) : HELD_AT), k < 8 ? NOTE_N : HELD_N);
        tu_route(e, fw_midi_note_off(1, note));
        render(e, out + (k < 8 ? note_at(k) + NOTE_N : HELD_AT + HELD_N), GAP_N);
    }
}

static double rms_diff(const float* a, const float* b, int n) {
    double d = 0.0, s = 0.0;
    for (int i = 0; i < n; ++i) d += (a[i] - b[i]) * (double)(a[i] - b[i]), s += a[i] * (double)a[i];
    return sqrt(d / (s + 1e-30));
}

static float g_r0[SEQ_N], g_r1[SEQ_N], g_r2[SEQ_N];

// The knob, from the panel, reaches the audio thread: for a patch made
// here, after a patch file round trip, and for a pre-6a file.
void test_analog_reaches_engine(void) {
    // Two identical engines from one patch text (the classic voice).
    tu_engine_classic(&g_ae, ESR);
    char* text = fw_patch_save_text(&g_ae);
    CHECK(text != NULL);
    if (!text) return;
    FwPatchLoadInfo info;
    tu_engine_empty(&g_ae, ESR);
    tu_engine_empty(&g_be, ESR);
    CHECK(fw_patch_load_text(&g_ae, text, &info) == 0 && fw_patch_load_text(&g_be, text, &info) == 0);
    fw_free(text);
    tu_adopt(&g_ae);
    tu_adopt(&g_be);
    // The classic patch is a pre-6a (v2) file: it loads with ANALOG at 0.
    const int knobs = count_at(&g_be, 0.0f);
    CHECK(knobs >= 3);
    // Control: untouched, the two play the same, sample for sample.
    play_seq(&g_ae, g_r0);
    play_seq(&g_be, g_r1);
    CHECK(rms_diff(g_r0, g_r1, SEQ_N) == 0.0);
    // Turn B's knobs to 100% as the panel does; let the 30 ms smoothing land.
    rk_edit_init(&g_aed, &g_be.graph, &g_be.router.learn);
    CHECK(set_all_analog(&g_be, &g_aed, 1.0f) == knobs);
    render(&g_ae, NULL, ESR);
    render(&g_be, NULL, ESR);
    CHECK(count_at(&g_be, 1.0f) == knobs);
    play_seq(&g_ae, g_r0);
    play_seq(&g_be, g_r1);
    const double d_knob = rms_diff(g_r0, g_r1, SEQ_N);
    // Undo puts it back: the same as the untouched engine again.
    const char* what = NULL;
    for (int i = 0; i < knobs; ++i) rk_edit_undo(&g_aed, &what);
    render(&g_be, NULL, ESR);
    CHECK(count_at(&g_be, 0.0f) == knobs);
    rk_edit_free(&g_aed);
    // Saved at 100% and loaded: the file brings the knobs back at 100%.
    set_all_analog(&g_be, NULL, 1.0f);
    render(&g_be, NULL, ESR);
    text = fw_patch_save_text(&g_be);
    CHECK(text && strstr(text, "ANALOG") != NULL);
    tu_engine_empty(&g_be, ESR);
    CHECK(text && fw_patch_load_text(&g_be, text, &info) == 0 && info.skipped == 0 && info.version == FW_PATCH_VERSION);
    fw_free(text);
    tu_adopt(&g_be);
    render(&g_be, NULL, ESR);
    CHECK(count_at(&g_be, 1.0f) == knobs);
    play_seq(&g_be, g_r2);
    const double d_file = rms_diff(g_r0, g_r2, SEQ_N);
    printf("    ANALOG reaches the engine: %d knobs (pre-6a file: 0); turned to 100%% from the panel: all at 1.0 on the "
           "audio thread, output %.0f%% rms away from the untouched twin (which matches the twin exactly at 0); undo: "
           "back at 0; saved + loaded at 100%%: all at 1.0, %.0f%% away\n",
           knobs, 100.0 * d_knob, 100.0 * d_file);
    CHECK(d_knob > 0.1 && d_file > 0.1);
    fw_engine_free(&g_ae);
    fw_engine_free(&g_be);
}

// ---------------------------------------------------------------- by ear

// The strongest frequency within +/-80 cents of f0 (0.5-cent steps,
// Hann-windowed), in cents from f0.
static double pitch_cents(const float* x, int n, double f0) {
    double best = -1.0, best_c = 0.0;
    for (double c = -80.0; c <= 80.0; c += 0.5) {
        const double f = f0 * pow(2.0, c / 1200.0), w = 2.0 * PI_D * f / ESR;
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i) {
            const double h = 0.5 - 0.5 * cos(2.0 * PI_D * i / n);
            re += h * x[i] * cos(w * i);
            im += h * x[i] * sin(w * i);
        }
        const double m = re * re + im * im;
        if (m > best) best = m, best_c = c;
    }
    return best_c;
}

// Harmonics 1..24 of a note in dB (Hann-windowed, at the measured pitch).
static void harmonics_db(const float* x, int n, double f, double* db) {
    for (int k = 1; k <= NH; ++k) {
        const double w = 2.0 * PI_D * k * f / ESR;
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i) {
            const double h = 0.5 - 0.5 * cos(2.0 * PI_D * i / n);
            re += h * x[i] * cos(w * i);
            im += h * x[i] * sin(w * i);
        }
        db[k - 1] = 10.0 * log10((re * re + im * im) / ((double)n * n) + 1e-14);
    }
}

typedef struct {
    double note_ct[8]; // each note's pitch, cents from equal temperament
    double held[12];   // the held note, 0.25 s windows
    double harm[8][NH];
} Measure;

static double hz_of(int note) { return 440.0 * pow(2.0, (note - 69) / 12.0); }

static void measure(const float* y, Measure* m) {
    const int body = ESR * 30 / 100, from = ESR * 10 / 100; // 0.1 .. 0.4 s of each note
    for (int k = 0; k < 8; ++k) {
        const float* x = y + note_at(k) + from;
        m->note_ct[k] = pitch_cents(x, body, hz_of(k_notes[k]));
        harmonics_db(x, body, hz_of(k_notes[k]) * pow(2.0, m->note_ct[k] / 1200.0), m->harm[k]);
    }
    for (int w = 0; w < 12; ++w) m->held[w] = pitch_cents(y + HELD_AT + w * ESR / 4, ESR / 4, hz_of(HELD_NOTE));
}

// The classic voice (MIDI-CV -> VCO -> MIXER -> VCF -> VCA) with every
// ANALOG knob at `an`, the same seeds every time.
static void render_voice(float an, float* y) {
    tu_engine_classic(&g_ae, ESR);
    set_all_analog(&g_ae, NULL, an);
    render(&g_ae, NULL, ESR); // the knobs land (and the wander gets going)
    play_seq(&g_ae, y);
    fw_engine_free(&g_ae);
}

void test_analog_by_ear(void) {
    static Measure m[4];
    static float y[SEQ_N];
    const float levels[4] = {0.0f, 0.15f, 0.5f, 1.0f};
    for (int l = 0; l < 4; ++l) {
        render_voice(levels[l], y);
        measure(y, &m[l]);
    }
    // Against the clean voice (ANALOG 0, whose own DRIFT knob is in both).
    // Brightness: the change of the upper harmonics (8-24, above the
    // filter's 1 kHz) against the fundamental, per note, in dB.
    double scatter[4], wander[4], bright[4], bspread[4];
    for (int l = 0; l < 4; ++l) {
        double lo = 1e9, hi = -1e9, hlo = 1e9, hhi = -1e9, d = 0.0, blo = 1e9, bhi = -1e9;
        for (int k = 0; k < 8; ++k) {
            const double dev = m[l].note_ct[k] - m[0].note_ct[k];
            lo = fmin(lo, dev), hi = fmax(hi, dev);
            double up = 0.0;
            for (int h = 7; h < NH; ++h)
                up += (m[l].harm[k][h] - m[l].harm[k][0]) - (m[0].harm[k][h] - m[0].harm[k][0]);
            up /= NH - 7;
            d += fabs(up);
            blo = fmin(blo, up), bhi = fmax(bhi, up);
        }
        bspread[l] = bhi - blo;
        for (int w = 0; w < 12; ++w) {
            const double dev = m[l].held[w] - m[0].held[w];
            hlo = fmin(hlo, dev), hhi = fmax(hhi, dev);
        }
        scatter[l] = hi - lo, wander[l] = hhi - hlo, bright[l] = d / 8;
    }
    printf("    ANALOG by ear, classic voice, 8 notes + a 3 s held note, vs ANALOG 0:\n"
           "      knob    note-to-note tuning spread   held-note wander   brightness moved (mean / spread over notes)\n");
    for (int l = 1; l < 4; ++l)
        printf("      %3.0f%%    %6.1f cents                %6.1f cents       %5.2f dB / %5.2f dB\n", 100.0 * levels[l],
               scatter[l], wander[l], bright[l], bspread[l]);
    // Thresholds (the seeds are fixed, so these renders are the same every
    // run). A few cents between notes or over a held note is audible; a
    // 1 dB change of the upper harmonics is about the smallest timbre
    // change heard, 3 dB a clear one.
    // 15%: subtle, a well-kept vintage synth.
    CHECK(scatter[1] < 4.0 && wander[1] < 2.0 && bright[1] < 1.0);
    // 50%: warm and alive: notes >= 6 cents apart, a held note wandering
    // >= 2.5 cents, brightness moving >= 0.8 dB on average and >= 2.5 dB
    // from note to note.
    CHECK(scatter[2] >= 6.0 && wander[2] >= 2.5 && bright[2] >= 0.8 && bspread[2] >= 2.5);
    // 100%: worn out: >= 15 cents between notes, >= 8 cents of wander,
    // brightness >= 2 dB on average and >= 5 dB from note to note ...
    CHECK(scatter[3] >= 15.0 && wander[3] >= 8.0 && bright[3] >= 2.0 && bspread[3] >= 5.0);
    // ... and clearly more than 50%, which is clearly more than 15%.
    CHECK(scatter[3] > 1.5 * scatter[2] && wander[3] > 1.5 * wander[2] && bright[3] > 1.5 * bright[2]);
    CHECK(scatter[2] > 2.0 * scatter[1] && wander[2] > 2.0 * wander[1] && bright[2] > 2.0 * bright[1]);
}
