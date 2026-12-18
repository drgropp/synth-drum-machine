// Milestone 7a: polyphony. Channel propagation through every poly-aware
// module (each channel processed on its own: channel c of a poly module
// equals a mono module fed channel c), the mono-module rule (channel 1),
// summing, MIDI-CV's voice allocation, click-free stealing, unison, the
// sustain pedal, the new modules and built-in patches, poly cables through
// the engine (feedback, live edits), and no allocation with 16 voices.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dsp/dsp_math.h"
#include "dsp/ladder.h"
#include "dsp/lfo.h"
#include "dsp/mixer.h"
#include "dsp/noise.h"
#include "dsp/output.h"
#include "dsp/poly_utils.h"
#include "dsp/quality.h"
#include "dsp/saturator.h"
#include "dsp/simd.h"
#include "dsp/simd_math.h"
#include "dsp/vca.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "engine/registry.h"
#include "midi/midi.h"
#include "midi/midi_cv.h"
#include "test.h"
#include "tu_engine.h"

#define PSR 48000.0f
#define PCH 4      // channels in the module tests
#define PBLOCKS 60 // 80 ms

static FwModule* mk(const char* type) {
    const FwModuleType* t = fw_registry_find(type);
    if (!t) return NULL;
    FwModule* m = calloc(1, (size_t)t->size);
    t->init(m, type, PSR, t->default_seed);
    return m;
}

static void set_param(FwModule* m, const char* name, float v) {
    const int i = fw_find_param(m, name);
    if (i < 0) {
        printf("    (no param %s on %s)\n", name, m->cls->name);
        return;
    }
    fw_param_set_value(&m->params[i], v);
    fw_param_snap(&m->params[i]);
}

// ------------------------------------------------------------------ channel propagation

typedef float (*SigFn)(int ch, long t); // channel ch's value at sample t

static float sig_gate(int ch, long t) { return ((t / 2400 + ch) % 3) != 0 ? 10.0f : 0.0f; } // gates, per channel phase
static float sig_trig(int ch, long t) { return (t % (900 + 150 * ch)) < 40 ? 10.0f : 0.0f; }
static float sig_audio(int ch, long t) { return 5.0f * sinf(2.0f * FW_PI * (110.0f * (float)(ch + 1)) * (float)t / PSR); }
static float sig_cv(int ch, long t) { return 2.0f + 2.0f * (float)ch + sinf((float)t * 0.0007f * (float)(ch + 1)); }
static float sig_pitch(int ch, long t) { return (float)ch * 0.31f + 0.2f * sinf((float)t * 0.0003f); }

typedef struct {
    int port;
    SigFn fn;
} Feed;

typedef struct {
    const char* type;
    const char* p1;
    float v1; // a param to set (or NULL)
    const char* p2;
    float v2;
    Feed feed[3];
    int n_feed;
    int exact; // channel c must equal a mono module fed channel c bit for bit
} PropCase;

// Run a poly module fed PCH channels (through MERGE) next to PCH mono ones
// fed one channel each. Returns the worst |poly ch c - mono c| over the
// channels from `from` on, over every output; *nch = the output channels;
// *ch0 = channel 0's own worst difference.
static float prop_run(const PropCase* pc, int* nch, float* ch0, float* spread) {
    FwModule* poly = mk(pc->type);
    FwModule* mono[PCH];
    FwModule* merge[3];
    static float bufs[3][PCH][FW_BLOCK];
    for (int c = 0; c < PCH; ++c) mono[c] = mk(pc->type);
    FwModule* all[PCH + 1] = {poly, mono[0], mono[1], mono[2], mono[3]};
    for (int k = 0; k <= PCH; ++k) {
        if (pc->p1) set_param(all[k], pc->p1, pc->v1);
        if (pc->p2) set_param(all[k], pc->p2, pc->v2);
    }
    for (int f = 0; f < pc->n_feed; ++f) {
        merge[f] = mk("MERGE");
        set_param(merge[f], "CHANNELS", PCH);
        for (int c = 0; c < PCH; ++c) {
            fw_set_input(merge[f], c, bufs[f][c]);
            fw_set_input(mono[c], pc->feed[f].port, bufs[f][c]);
        }
        fw_connect_poly(merge[f], FW_MERGE_OUT, poly, pc->feed[f].port);
    }
    float worst = 0.0f, worst0 = 0.0f, diff_ch = 0.0f;
    long t = 0;
    for (int b = 0; b < PBLOCKS; ++b, t += FW_BLOCK) {
        for (int f = 0; f < pc->n_feed; ++f) {
            for (int c = 0; c < PCH; ++c)
                for (int s = 0; s < FW_BLOCK; ++s) bufs[f][c][s] = pc->feed[f].fn(c, t + s);
            fw_module_process(merge[f], FW_BLOCK);
        }
        fw_poly_refresh(poly);
        fw_module_process(poly, FW_BLOCK);
        for (int c = 0; c < PCH; ++c) fw_module_process(mono[c], FW_BLOCK);
        for (int j = 0; j < poly->cls->n_out; ++j)
            for (int c = 0; c < PCH; ++c) {
                const float* pv = fw_out_c(poly, j, c);
                const float* mv = mono[c]->out[j];
                for (int s = 0; s < FW_BLOCK; ++s) {
                    const float d = fabsf(pv[s] - mv[s]);
                    if (d > worst || d != d) worst = d != d ? INFINITY : d;
                    if (c == 0 && d > worst0) worst0 = d;
                    if (c > 0) diff_ch = fmaxf(diff_ch, fabsf(pv[s] - fw_out_c(poly, j, 0)[s]));
                }
            }
    }
    *nch = fw_out_channels(poly, 0);
    *ch0 = worst0;
    *spread = diff_ch;
    free(poly);
    for (int c = 0; c < PCH; ++c) free(mono[c]);
    for (int f = 0; f < pc->n_feed; ++f) free(merge[f]);
    return worst;
}

void test_poly_channel_propagation(void) {
    const PropCase cases[] = {
        {"ADSR", NULL, 0, NULL, 0, {{0, sig_gate}, {1, sig_trig}}, 2, 1},
        {"VCA", "ANALOG", 0.6f, NULL, 0, {{0, sig_audio}, {1, sig_cv}}, 2, 0},
        {"VCA", "ANALOG", 0.0f, NULL, 0, {{0, sig_audio}, {1, sig_cv}}, 2, 1},
        {"QUANTIZER", NULL, 0, NULL, 0, {{0, sig_pitch}}, 1, 1},
        {"S&H", NULL, 0, NULL, 0, {{0, sig_cv}, {1, sig_trig}}, 2, 1},
        {"DRIVE", "DRIVE", 0.7f, NULL, 0, {{0, sig_audio}}, 1, 1},
        {"MIXER", "MODE", 1.0f, "ANALOG", 0.0f, {{0, sig_audio}, {1, sig_cv}}, 2, 1},
        {"MIXER", "MODE", 1.0f, NULL, 0, {{0, sig_audio}, {1, sig_cv}}, 2, 0},
        {"VCF", "ANALOG", 0.0f, NULL, 0, {{0, sig_audio}, {1, sig_cv}, {2, sig_pitch}}, 3, 1},
        {"VCF", "ANALOG", 0.6f, NULL, 0, {{0, sig_audio}, {1, sig_cv}}, 2, 0},
        {"LADDER", "RES", 0.5f, NULL, 0, {{0, sig_audio}, {1, sig_cv}, {2, sig_pitch}}, 3, 0},
        {"LFO", NULL, 0, NULL, 0, {{FW_LFO_IN_RATE, sig_cv}}, 1, 0},
        {"VCO", NULL, 0, NULL, 0, {{0, sig_pitch}}, 1, 0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        int nch = 0;
        float ch0 = 0, spread = 0;
        const float worst = prop_run(&cases[i], &nch, &ch0, &spread);
        char what[48];
        if (cases[i].p2) snprintf(what, sizeof what, "%s %.2g, %s %.2g", cases[i].p1, cases[i].v1, cases[i].p2, cases[i].v2);
        else if (cases[i].p1) snprintf(what, sizeof what, "%s %.2g", cases[i].p1, cases[i].v1);
        printf("    %-9s %-18s: %d channels out; ch 1 vs mono %.3g; worst ch vs mono %.3g; channels differ by up to %.3g\n",
               cases[i].type, cases[i].p1 ? what : "(defaults)", nch, ch0, worst, spread);
        CHECK(nch == PCH);
        CHECK(ch0 == 0.0f);         // channel 1 is the mono module, exactly
        CHECK(spread > 1e-3f);      // each channel follows its own input
        if (cases[i].exact) CHECK(worst == 0.0f);
    }
}

// Modules whose channels come from their own CHANNELS knob.
void test_poly_noise_lfo_channels(void) {
    FwModule* nz = mk("NOISE");
    set_param(nz, "CHANNELS", 6);
    double corr = 0, e0 = 0, e1 = 0;
    for (int b = 0; b < 40; ++b) {
        fw_module_process(nz, FW_BLOCK);
        const float* a = fw_out_c(nz, FW_NOISE_OUT_WHITE, 0);
        const float* c = fw_out_c(nz, FW_NOISE_OUT_WHITE, 5);
        for (int s = 0; s < FW_BLOCK; ++s) corr += (double)a[s] * c[s], e0 += (double)a[s] * a[s], e1 += (double)c[s] * c[s];
    }
    const double r = corr / sqrt(e0 * e1 + 1e-30);
    printf("    NOISE CHANNELS 6: %d channels, correlation of channels 1 and 6 %.3f\n",
           fw_out_channels(nz, FW_NOISE_OUT_WHITE), r);
    CHECK(fw_out_channels(nz, FW_NOISE_OUT_WHITE) == 6 && fw_out_channels(nz, FW_NOISE_OUT_PINK) == 6);
    CHECK(fabs(r) < 0.05 && e1 > 0.0);
    free(nz);

    // LFO: POLY PHASE same / spread / random.
    float d_same = 0, d_spread = 0, d_rand = 0;
    for (int mode = 0; mode < 3; ++mode) {
        FwModule* l = mk("LFO");
        set_param(l, "CHANNELS", 4);
        set_param(l, "POLY PHASE", (float)mode);
        set_param(l, "RATE", 5.0f);
        float d = 0;
        for (int b = 0; b < 60; ++b) {
            fw_module_process(l, FW_BLOCK);
            for (int s = 0; s < FW_BLOCK; ++s) d = fmaxf(d, fabsf(fw_out_c(l, 0, 2)[s] - fw_out_c(l, 0, 0)[s]));
        }
        CHECK(fw_out_channels(l, 0) == 4);
        if (mode == 0) d_same = d;
        else if (mode == 1) d_spread = d;
        else d_rand = d;
        free(l);
    }
    printf("    LFO 4 channels, ch 3 - ch 1 peak: same %.3g V, spread %.3g V, random %.3g V\n", d_same, d_spread, d_rand);
    CHECK(d_same == 0.0f && d_spread > 1.0f && d_rand > 0.1f);
}

// VCO: each channel's own pitch (frequency from zero crossings of the sine).
void test_poly_vco_voices(void) {
    FwModule* merge = mk("MERGE");
    FwModule* vco = mk("VCO");
    static float pitch[PCH][FW_BLOCK];
    const float volts[PCH] = {-1.0f, 0.0f, 7.0f / 12.0f, 1.0f};
    for (int c = 0; c < PCH; ++c) {
        for (int s = 0; s < FW_BLOCK; ++s) pitch[c][s] = volts[c];
        fw_set_input(merge, c, pitch[c]);
    }
    fw_connect_poly(merge, FW_MERGE_OUT, vco, FW_VCO_IN_PITCH);
    int cross[PCH] = {0};
    float prev[PCH] = {0};
    const int blocks = 750; // 1 s
    for (int b = 0; b < blocks; ++b) {
        fw_module_process(merge, FW_BLOCK);
        fw_poly_refresh(vco);
        fw_module_process(vco, FW_BLOCK);
        for (int c = 0; c < PCH; ++c) {
            const float* o = fw_out_c(vco, FW_VCO_OUT_SINE, c);
            for (int s = 0; s < FW_BLOCK; ++s) {
                if (b > 0 && prev[c] < 0.0f && o[s] >= 0.0f) ++cross[c];
                prev[c] = o[s];
            }
        }
    }
    const float secs = (float)(blocks * FW_BLOCK) / PSR;
    printf("    VCO 4 voices, Hz:");
    for (int c = 0; c < PCH; ++c) printf(" %.1f", (float)cross[c] / secs);
    printf(" (expected 130.8 261.6 392.0 523.3, drift aside)\n");
    for (int c = 0; c < PCH; ++c) {
        const float want = 261.63f * powf(2.0f, volts[c]);
        CHECK(fabsf((float)cross[c] / secs - want) < want * 0.01f + 1.5f);
    }
    CHECK(fw_out_channels(vco, FW_VCO_OUT_SAW) == PCH);
    free(merge);
    free(vco);
}

// Per-voice ANALOG: each channel its own part (tuning), so a unison of
// identical pitches beats.
void test_poly_analog_per_voice(void) {
    FwModule* merge = mk("MERGE");
    FwModule* vco = mk("VCO");
    set_param(vco, "ANALOG", 1.0f);
    static float pitch[FW_BLOCK];
    for (int c = 0; c < PCH; ++c) fw_set_input(merge, c, pitch);
    fw_connect_poly(merge, FW_MERGE_OUT, vco, FW_VCO_IN_PITCH);
    const FwVco* v = (const FwVco*)vco;
    printf("    VCO ANALOG 100%%, each voice's part (tuning tolerance):");
    int distinct = 1;
    for (int c = 0; c < PCH; ++c) {
        printf(" %+.3f", v->v[c].analog.tol[0]);
        for (int d = 0; d < c; ++d)
            if (v->v[c].analog.tol[0] == v->v[d].analog.tol[0]) distinct = 0;
    }
    printf("\n");
    CHECK(distinct);
    // ... and voice 0 is the mono VCO's own part (old patches unchanged).
    FwModule* mono = mk("VCO");
    CHECK(((const FwVco*)mono)->v[0].analog.tol[0] == v->v[0].analog.tol[0]);
    free(mono);
    free(merge);
    free(vco);
}

// ------------------------------------------------------------------ summing, mono rule

void test_poly_summing(void) {
    static float in[3][FW_BLOCK], sum[FW_BLOCK];
    for (int s = 0; s < FW_BLOCK; ++s) {
        in[0][s] = 0.25f * sinf((float)s * 0.1f), in[1][s] = 0.5f, in[2][s] = -0.125f * (float)s / FW_BLOCK;
        sum[s] = in[0][s] + in[1][s] + in[2][s];
    }
    const char* types[] = {"OUTPUT", "MIXER"};
    for (int k = 0; k < 2; ++k) {
        FwModule* merge = mk("MERGE");
        for (int c = 0; c < 3; ++c) fw_set_input(merge, c, in[c]);
        FwModule* poly = mk(types[k]);
        FwModule* mono = mk(types[k]);
        fw_connect_poly(merge, FW_MERGE_OUT, poly, 0);
        fw_set_input(mono, 0, sum);
        float worst = 0;
        for (int b = 0; b < 4; ++b) {
            fw_module_process(merge, FW_BLOCK);
            fw_poly_refresh(poly);
            fw_module_process(poly, FW_BLOCK);
            fw_module_process(mono, FW_BLOCK);
            for (int s = 0; s < FW_BLOCK; ++s) worst = fmaxf(worst, fabsf(poly->out[0][s] - mono->out[0][s]));
        }
        printf("    %s given 3 channels = the same %s given their sum: worst %.3g; out channels %d\n", types[k],
               types[k], worst, fw_out_channels(poly, 0));
        CHECK(worst < 1e-6f && fw_out_channels(poly, 0) == 1);
        free(merge);
        free(poly);
        free(mono);
    }
    // POLY SUM: mono = the sum; centred channels: L = R = the mono level.
    FwModule* merge = mk("MERGE");
    for (int c = 0; c < 3; ++c) fw_set_input(merge, c, in[c]);
    FwModule* ps = mk("POLY SUM");
    set_param(ps, "LEVEL", 1.0f);
    set_param(ps, "SPREAD", 0.0f);
    fw_connect_poly(merge, FW_MERGE_OUT, ps, FW_PSUM_IN);
    fw_module_process(merge, FW_BLOCK);
    fw_poly_refresh(ps);
    fw_module_process(ps, FW_BLOCK);
    float w_mono = 0, w_lr = 0;
    for (int s = 0; s < FW_BLOCK; ++s) {
        w_mono = fmaxf(w_mono, fabsf(ps->out[FW_PSUM_OUT_MONO][s] - sum[s]));
        w_lr = fmaxf(w_lr, fabsf(ps->out[FW_PSUM_OUT_L][s] - sum[s]) + fabsf(ps->out[FW_PSUM_OUT_R][s] - sum[s]));
    }
    // SPREAD 1: channel 1 hard left, the last hard right.
    set_param(ps, "SPREAD", 1.0f);
    fw_module_process(ps, FW_BLOCK);
    float l_has_last = 0, r_has_first = 0;
    for (int s = 0; s < FW_BLOCK; ++s) {
        float gl, gr;
        fw_poly_pan(-1.0f, &gl, &gr);
        r_has_first = fmaxf(r_has_first, gr);
        fw_poly_pan(1.0f, &gl, &gr);
        l_has_last = fmaxf(l_has_last, gl);
    }
    printf("    POLY SUM: mono = sum (worst %.3g), centred L = R = sum (worst %.3g); hard pans leak %.2g\n", w_mono,
           w_lr, fmaxf(l_has_last, r_has_first));
    CHECK(w_mono < 1e-6f && w_lr < 1e-5f && l_has_last < 1e-6f && r_has_first < 1e-6f);
    CHECK(fw_poly_sum_channels((const FwPolySum*)ps) == 3);
    free(merge);
    free(ps);
}

void test_poly_split_merge(void) {
    static float in[5][FW_BLOCK];
    FwModule* merge = mk("MERGE");
    for (int c = 0; c < 5; ++c) {
        for (int s = 0; s < FW_BLOCK; ++s) in[c][s] = (float)(c + 1) + 0.001f * (float)s;
        fw_set_input(merge, c * 2, in[c]); // inputs 1, 3, 5, 7, 9
    }
    FwModule* split = mk("SPLIT");
    fw_connect_poly(merge, FW_MERGE_OUT, split, FW_SPLIT_IN);
    fw_module_process(merge, FW_BLOCK);
    fw_poly_refresh(split);
    fw_module_process(split, FW_BLOCK);
    // auto: 9 channels (up to the highest patched input); the gaps are 0 V.
    int ok = fw_out_channels(merge, FW_MERGE_OUT) == 9 && fw_split_channels((const FwSplit*)split) == 9;
    for (int c = 0; c < 16; ++c)
        for (int s = 0; s < FW_BLOCK; ++s) {
            const float want = c < 9 && c % 2 == 0 ? in[c / 2][s] : 0.0f;
            if (split->out[c][s] != want) ok = 0;
        }
    set_param(merge, "CHANNELS", 16);
    fw_module_process(merge, FW_BLOCK);
    fw_poly_refresh(split);
    fw_module_process(split, FW_BLOCK);
    printf("    MERGE (inputs 1 3 5 7 9) -> SPLIT: auto = 9 channels, each back on its output; CHANNELS 16: %d\n",
           fw_split_channels((const FwSplit*)split));
    CHECK(ok && fw_split_channels((const FwSplit*)split) == 16);
    free(merge);
    free(split);
}

// ------------------------------------------------------------------ MIDI-CV

static FwMidiCv* mcv_new(int channels, int unison, int alloc) {
    FwMidiCv* k = (FwMidiCv*)mk("MIDI-CV");
    set_param(&k->m, "CHANNELS", (float)channels);
    set_param(&k->m, "UNISON", (float)unison);
    set_param(&k->m, "ALLOC", (float)alloc);
    fw_module_process(&k->m, FW_BLOCK);
    return k;
}

static float mcv_at(FwMidiCv* k, int out, int ch) { return fw_out_c(&k->m, out, ch)[FW_BLOCK - 1]; }
static int gate_of(FwMidiCv* k, int ch) { return mcv_at(k, FW_MCV_OUT_GATE, ch) > 5.0f; }
static int note_of(FwMidiCv* k, int ch) { return (int)lroundf(mcv_at(k, FW_MCV_OUT_PITCH, ch) * 12.0f) + 60; }
static void mcv_run(FwMidiCv* k, int blocks) {
    for (int b = 0; b < blocks; ++b) fw_module_process(&k->m, FW_BLOCK);
}
static void on(FwMidiCv* k, int note) {
    fw_midi_cv_note_on(k, note, 0.8f);
    mcv_run(k, 2);
}
static void off(FwMidiCv* k, int note) {
    fw_midi_cv_note_off(k, note);
    mcv_run(k, 2);
}

void test_poly_midi_cv_alloc(void) {
    // ROTATE: round the ring.
    FwMidiCv* k = mcv_new(4, 1, FW_MCV_ALLOC_ROTATE);
    on(k, 60), on(k, 62), on(k, 64);
    CHECK(note_of(k, 0) == 60 && note_of(k, 1) == 62 && note_of(k, 2) == 64 && gate_of(k, 2) && !gate_of(k, 3));
    off(k, 62);
    on(k, 65);
    const int rot_a = note_of(k, 3) == 65 && gate_of(k, 3) && !gate_of(k, 1);
    on(k, 67);
    const int rot_b = note_of(k, 1) == 67 && gate_of(k, 1);
    printf("    ROTATE: 60 62 64 on ch 1 2 3; 62 off, 65 -> ch %s; 67 -> ch %s\n", rot_a ? "4" : "?", rot_b ? "2" : "?");
    CHECK(rot_a && rot_b);
    CHECK(fw_out_channels(&k->m, FW_MCV_OUT_PITCH) == 4 && fw_out_channels(&k->m, FW_MCV_OUT_MOD) == 1);
    free(k);

    // LOWEST: the lowest free voice.
    k = mcv_new(4, 1, FW_MCV_ALLOC_LOWEST);
    on(k, 60), on(k, 62), on(k, 64);
    off(k, 62);
    on(k, 65);
    printf("    LOWEST: 62 (ch 2) off, 65 -> ch 2: %s\n", note_of(k, 1) == 65 && gate_of(k, 1) ? "yes" : "no");
    CHECK(note_of(k, 1) == 65 && gate_of(k, 1) && !gate_of(k, 3));
    free(k);

    // REUSE: the voice that last played this note, else the longest released.
    k = mcv_new(4, 1, FW_MCV_ALLOC_REUSE);
    on(k, 60);
    off(k, 60);
    on(k, 62); // ch 1 had 60: a never-used voice is older
    const int ru_a = note_of(k, 1) == 62 && gate_of(k, 1);
    off(k, 62);
    on(k, 60); // back on its own voice
    const int ru_b = note_of(k, 0) == 60 && gate_of(k, 0) && !gate_of(k, 1);
    printf("    REUSE: 60 on ch 1, off; 62 -> ch 2 (%s), off; 60 again -> ch 1 (%s)\n", ru_a ? "yes" : "no",
           ru_b ? "yes" : "no");
    CHECK(ru_a && ru_b);
    free(k);

    // All busy: the oldest note is stolen; the same key again restarts its own voice.
    k = mcv_new(4, 1, FW_MCV_ALLOC_ROTATE);
    on(k, 60), on(k, 62), on(k, 64), on(k, 65);
    on(k, 67);
    const int steal = note_of(k, 0) == 67 && gate_of(k, 0) && note_of(k, 1) == 62;
    on(k, 64);
    const int again = note_of(k, 2) == 64 && gate_of(k, 2) && note_of(k, 3) == 65;
    printf("    4 voices held, 67 steals the oldest (60, ch 1): %s; 64 again restarts ch 3: %s\n", steal ? "yes" : "no",
           again ? "yes" : "no");
    CHECK(steal && again);
    free(k);
}

// Stealing a sounding voice: the gate gaps for FW_MCV_GAP_MS at the old
// pitch, then pitch and retrig move together. Downstream (VCO sine ->
// VCA by an ADSR) nothing jumps.
static float steal_run(float* gap_ms) {
    FwMidiCv* k = mcv_new(2, 1, FW_MCV_ALLOC_ROTATE);
    FwModule* vco = mk("VCO");
    FwModule* env = mk("ADSR");
    FwModule* vca = mk("VCA");
    set_param(env, "ATTACK", 0.003f);
    set_param(env, "RELEASE", 0.2f);
    set_param(vca, "GAIN", 0.0f);
    fw_connect_poly(&k->m, FW_MCV_OUT_PITCH, vco, FW_VCO_IN_PITCH);
    fw_connect_poly(&k->m, FW_MCV_OUT_GATE, env, 0);
    fw_connect_poly(&k->m, FW_MCV_OUT_TRIG, env, 1);
    fw_connect_poly(vco, FW_VCO_OUT_SINE, vca, 0);
    fw_connect_poly(env, 0, vca, 1);
    float worst_before = 0, worst_steal = 0;
    float prev = 0;
    int gap = 0;
    for (int b = 0; b < 200; ++b) {
        if (b == 10) fw_midi_cv_note_on(k, 60, 1.0f);
        if (b == 20) fw_midi_cv_note_on(k, 64, 1.0f);
        if (b == 120) fw_midi_cv_note_on(k, 67, 1.0f); // steals 60 on ch 1
        fw_module_process(&k->m, FW_BLOCK);
        fw_poly_refresh(vco);
        fw_poly_refresh(env);
        fw_module_process(vco, FW_BLOCK);
        fw_module_process(env, FW_BLOCK);
        fw_poly_refresh(vca);
        fw_module_process(vca, FW_BLOCK);
        const float* y = fw_out_c(vca, 0, 0);
        for (int s = 0; s < FW_BLOCK; ++s) {
            if (b >= 120 && fw_out_c(&k->m, FW_MCV_OUT_GATE, 0)[s] < 5.0f) ++gap;
            if (b > 1) {
                const float d = fabsf(y[s] - prev);
                if (b >= 60 && b < 120) worst_before = fmaxf(worst_before, d);
                if (b >= 120 && b < 140) worst_steal = fmaxf(worst_steal, d);
            }
            prev = y[s];
        }
    }
    *gap_ms = (float)gap * 1000.0f / PSR;
    free(k), free(vco), free(env), free(vca);
    // A sine at 392 Hz moves at most 2 pi f A / sr per sample (the stolen
    // voice's new note): the scale for "no jump".
    const float slope_67 = 2.0f * FW_PI * 392.0f * 5.0f / PSR;
    printf("    steal 60 -> 67: largest step %.3f V (note 60 held: %.3f; a 392 Hz sine's own: %.3f), gate gap %.2f ms\n",
           worst_steal, worst_before, slope_67, *gap_ms);
    return worst_steal / slope_67;
}

void test_poly_steal_no_click(void) {
    float gap_ms = 0;
    const float soft = steal_run(&gap_ms);
    // With the gap: never more than the new note's own sine slope (the
    // envelope stays up, the phase is continuous: no step).
    CHECK(soft <= 1.05f);
    CHECK(gap_ms > 0.9f && gap_ms < 1.5f);
}

void test_poly_unison(void) {
    FwMidiCv* k = mcv_new(4, 4, FW_MCV_ALLOC_ROTATE);
    set_param(&k->m, "DETUNE", 20.0f);
    set_param(&k->m, "SPREAD", 1.0f);
    on(k, 69);
    float ct[4], pan[4];
    for (int c = 0; c < 4; ++c) {
        ct[c] = (mcv_at(k, FW_MCV_OUT_PITCH, c) - 0.75f) * 1200.0f;
        pan[c] = mcv_at(k, FW_MCV_OUT_PAN, c);
    }
    printf("    UNISON 4 on A4, DETUNE 20, SPREAD 100%%: cents %+.1f %+.1f %+.1f %+.1f; pan %+.2f %+.2f %+.2f %+.2f V\n", ct[0],
           ct[1], ct[2], ct[3], pan[0], pan[1], pan[2], pan[3]);
    CHECK(fabsf(ct[0] + 20.0f) < 0.01f && fabsf(ct[3] - 20.0f) < 0.01f && fabsf(ct[1] + ct[2]) < 0.01f);
    CHECK(fabsf(pan[0] + 5.0f) < 1e-5f && fabsf(pan[3] - 5.0f) < 1e-5f);
    CHECK(gate_of(k, 0) && gate_of(k, 3));
    // One note's worth of voices: legato, last-note priority (a lead).
    on(k, 72);
    const int legato = note_of(k, 1) == 72 || note_of(k, 2) == 72;
    off(k, 72);
    const int back = fabsf(mcv_at(k, FW_MCV_OUT_PITCH, 0) * 1200.0f - 900.0f + 20.0f) < 1.0f;
    off(k, 69);
    printf("    unison lead: 72 over 69 -> all voices to 72 (%s); 72 up -> back to 69 (%s); 69 up -> gates %s\n",
           legato ? "yes" : "no", back ? "yes" : "no", gate_of(k, 0) ? "still high" : "low");
    CHECK(legato && back && !gate_of(k, 0) && !gate_of(k, 3));
    free(k);

    // CHANNELS 8, UNISON 2: four notes of two voices each.
    k = mcv_new(8, 2, FW_MCV_ALLOC_ROTATE);
    on(k, 60), on(k, 64), on(k, 67), on(k, 71);
    const int pairs = gate_of(k, 7) && fabsf(mcv_at(k, FW_MCV_OUT_PITCH, 6) - mcv_at(k, FW_MCV_OUT_PITCH, 7)) > 0.001f &&
                      fabsf((mcv_at(k, FW_MCV_OUT_PITCH, 6) + mcv_at(k, FW_MCV_OUT_PITCH, 7)) * 0.5f - 11.0f / 12.0f) < 1e-5f;
    printf("    CHANNELS 8 UNISON 2: 4 notes, a detuned pair each (4th note's pair centred on B4: %s)\n", pairs ? "yes" : "no");
    CHECK(pairs && fw_midi_cv_slots(k) == 4);
    free(k);
}

void test_poly_sustain_bend_mod(void) {
    FwMidiCv* k = mcv_new(4, 1, FW_MCV_ALLOC_ROTATE);
    on(k, 60);
    FwMidiMsg ped = fw_midi_cc(1, 64, 127);
    fw_midi_cv_midi(&k->m, &ped);
    off(k, 60);
    const int held = gate_of(k, 0);
    on(k, 62);
    const int second = gate_of(k, 1) && note_of(k, 1) == 62;
    // The pedal-held note is stolen before the held key when the voices run out.
    on(k, 64), on(k, 65);
    ped = fw_midi_cc(1, 64, 0);
    on(k, 67); // all 4 busy: 60 (pedal only) goes
    const int pedal_first = note_of(k, 0) == 67 && note_of(k, 1) == 62;
    fw_midi_cv_midi(&k->m, &ped);
    mcv_run(k, 2);
    const int up_keeps = gate_of(k, 1) && gate_of(k, 0);
    off(k, 62);
    printf("    sustain: released 60 held by the pedal (%s); 62 on its own voice (%s); stealing takes the pedal-held "
           "note first (%s); pedal up keeps held keys (%s); 62 up -> %s\n",
           held ? "yes" : "no", second ? "yes" : "no", pedal_first ? "yes" : "no", up_keeps ? "yes" : "no",
           gate_of(k, 1) ? "still high" : "released");
    CHECK(held && second && pedal_first && up_keeps && !gate_of(k, 1));

    // A note released with the pedal down goes when the pedal comes up.
    ped = fw_midi_cc(1, 64, 127);
    fw_midi_cv_midi(&k->m, &ped);
    off(k, 64);
    const int still = gate_of(k, 2);
    ped = fw_midi_cc(1, 64, 0);
    fw_midi_cv_midi(&k->m, &ped);
    mcv_run(k, 2);
    CHECK(still && !gate_of(k, 2));

    // Bend and the wheel: every voice.
    fw_midi_cv_bend(k, 1.0f);
    fw_midi_cv_mod(k, 1.0f);
    mcv_run(k, 60);
    float worst = 0;
    const int notes[4] = {67, 62, 64, 65};
    for (int c = 0; c < 4; ++c) worst = fmaxf(worst, fabsf(mcv_at(k, FW_MCV_OUT_PITCH, c) - ((float)(notes[c] - 60) + 2.0f) / 12.0f));
    printf("    bend +2 st on all 4 voices: worst %.2g V; mod %.2f V (one channel)\n", worst, mcv_at(k, FW_MCV_OUT_MOD, 0));
    CHECK(worst < 1e-4f && fabsf(mcv_at(k, FW_MCV_OUT_MOD, 0) - 10.0f) < 1e-3f);
    free(k);

    // CHANNELS 1 stays the mono module: one channel out, pan 0, no pedal hold.
    k = mcv_new(1, 1, 0);
    on(k, 60);
    ped = fw_midi_cc(1, 64, 127);
    fw_midi_cv_midi(&k->m, &ped);
    off(k, 60);
    CHECK(!gate_of(k, 0) && fw_out_channels(&k->m, FW_MCV_OUT_PITCH) == 1 && mcv_at(k, FW_MCV_OUT_PAN, 0) == 0.0f);
    free(k);
}

// ------------------------------------------------------------------ engine

static FwEngine g_pe;

static double render_peak(FwEngine* e, int frames, double* rms_l, double* lr_diff) {
    static float st[2 * 256];
    double peak = 0, sl = 0, sd = 0;
    for (int done = 0; done < frames; done += 256) {
        fw_engine_pump(e);
        fw_engine_render(e, st, 256);
        for (int s = 0; s < 256; ++s) {
            peak = fmax(peak, fmax(fabs(st[2 * s]), fabs(st[2 * s + 1])));
            sl += (double)st[2 * s] * st[2 * s];
            sd += (double)(st[2 * s] - st[2 * s + 1]) * (st[2 * s] - st[2 * s + 1]);
        }
    }
    *rms_l = sqrt(sl / frames);
    *lr_diff = sqrt(sd / frames);
    return peak;
}

static int find_builtin(const char* name) {
    for (int i = 0; i < fw_patch_builtin_count(); ++i)
        if (strcmp(fw_patch_builtin_name(i), name) == 0) return i;
    return -1;
}

void test_poly_builtin_patches(void) {
    const FwQuality q0 = fw_quality();
    const long viol0 = fw_alloc_audio_violations();
    for (int qi = 0; qi < 2; ++qi) {
        fw_quality_set(qi ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        // POLY PAD: a four-note chord.
        FwPatchLoadInfo info;
        tu_engine_empty(&g_pe, 48000);
        const int pp = find_builtin("poly pad");
        CHECK(pp >= 0 && fw_patch_load_text(&g_pe, fw_patch_builtin_text(pp), &info) == 0 && info.skipped == 0);
        tu_adopt(&g_pe);
        const int chord[4] = {57, 60, 64, 67};
        for (int i = 0; i < 4; ++i) tu_route(&g_pe, fw_midi_note_on(1, chord[i], 100));
        double rms = 0, lr = 0;
        const double peak = render_peak(&g_pe, 48000 * 2, &rms, &lr);
        FwModule* vca = tu_mod(&g_pe, "VCA");
        FwModule* kb = tu_mod(&g_pe, "KEYBOARD");
        FwModule* ps = tu_mod(&g_pe, "POLY SUM");
        printf("    %s poly pad, 4-note chord: KEYBOARD %d ch, VCA %d ch, POLY SUM %d ch; peak %.2f rms %.3f, L-R %.3f\n",
               qi ? "HIGH" : "ECO ", fw_out_channels(kb, FW_MCV_OUT_PITCH), fw_out_channels(vca, 0),
               fw_poly_sum_channels((const FwPolySum*)ps), peak, rms, lr);
        CHECK(fw_out_channels(kb, FW_MCV_OUT_PITCH) == 8 && fw_out_channels(vca, 0) == 8);
        CHECK(fw_poly_sum_channels((const FwPolySum*)ps) == 8);
        CHECK(peak < 1.0 && rms > 0.02 && lr > 0.005);
        // Each voice is its own note: channels 1-4 sound, 5-8 are silent.
        float lv[8] = {0};
        for (int c = 0; c < 8; ++c)
            for (int s = 0; s < FW_BLOCK; ++s) lv[c] = fmaxf(lv[c], fabsf(fw_out_c(vca, 0, c)[s]));
        CHECK(lv[0] > 0.1f && lv[3] > 0.1f && lv[4] == 0.0f && lv[7] == 0.0f);

        // UNISON LEAD: one note, 7 voices.
        tu_engine_empty(&g_pe, 48000);
        const int ul = find_builtin("unison lead");
        CHECK(ul >= 0 && fw_patch_load_text(&g_pe, fw_patch_builtin_text(ul), &info) == 0 && info.skipped == 0);
        tu_adopt(&g_pe);
        tu_route(&g_pe, fw_midi_note_on(1, 64, 110));
        const double peak2 = render_peak(&g_pe, 48000, &rms, &lr);
        FwModule* lad = tu_mod(&g_pe, "LADDER");
        printf("    %s unison lead, one note: LADDER %d ch; peak %.2f rms %.3f, L-R %.3f\n", qi ? "HIGH" : "ECO ",
               fw_out_channels(lad, 0), peak2, rms, lr);
        CHECK(fw_out_channels(lad, 0) == 7 && peak2 < 1.0 && rms > 0.02 && lr > 0.01);
    }
    CHECK(fw_alloc_audio_violations() == viol0);
    fw_quality_set(q0);
    fw_engine_free(&g_pe);
}

// The mono-module rule through the engine: CHORUS (mono-only) fed a poly
// cable reads channel 1; feedback cables carry every channel.
void test_poly_engine_rules(void) {
    tu_engine_empty(&g_pe, 48000);
    const char* text = "fernwire-patch 3\n"
                       "module 1 MIDI-CV 0 0 \"KB\"\n"
                       "module 2 VCO 8 0 \"VCO\" seed=0x11\n"
                       "module 3 MIXER 18 0 \"MIX\" seed=0x12\n"
                       "module 4 VCA 26 0 \"VCA\" seed=0x13\n"
                       "module 5 CHORUS 32 0 \"CHORUS\" seed=0x14\n"
                       "module 6 OUTPUT 40 0 \"OUTPUT\"\n"
                       "param 1 CHANNELS 4\n"
                       "param 3 MODE 1\n"
                       "param 3 \"LEVEL 2\" 0.3\n"
                       "param 4 GAIN 1\n"
                       "cable 1 pitch 2 pitch\n"
                       "cable 2 saw 3 in1\n"
                       "cable 3 out 4 in\n"
                       "cable 4 out 3 in2\n" // feedback, poly
                       "cable 1 pitch 5 l\n" // poly into a mono-only module
                       "cable 4 out 6 l\n";
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_text(&g_pe, text, &info) == 0 && info.skipped == 0);
    tu_adopt(&g_pe);
    tu_route(&g_pe, fw_midi_note_on(1, 60, 100));
    tu_route(&g_pe, fw_midi_note_on(1, 72, 100));
    tu_route(&g_pe, fw_midi_note_on(1, 79, 100));
    double rms, lr;
    render_peak(&g_pe, 4800, &rms, &lr);
    FwModule* mix = tu_mod(&g_pe, "MIX");
    FwModule* cho = tu_mod(&g_pe, "CHORUS");
    FwModule* kb = tu_mod(&g_pe, "KB");
    const int fb_ch = fw_in_channels(mix, 1);
    float d = 0;
    for (int s = 0; s < FW_BLOCK; ++s) d = fmaxf(d, fabsf(cho->in[0][s] - kb->out[FW_MCV_OUT_PITCH][s]));
    printf("    feedback cable VCA -> MIXER in2: %d channels; CHORUS given the 4-channel pitch reads channel 1 "
           "(worst %.2g), out %d ch\n",
           fb_ch, d, fw_out_channels(cho, 0));
    CHECK(fb_ch == 4 && fw_in_channels(mix, 0) == 4 && d == 0.0f && fw_out_channels(cho, 0) == 1);
    CHECK(rms > 0.001);
    fw_engine_free(&g_pe);
}

// A live edit of a poly cable while a chord plays: the crossfade covers
// every channel (no click), as for mono cables.
void test_poly_engine_live_edit(void) {
    const long viol0 = fw_alloc_audio_violations();
    tu_engine_empty(&g_pe, 48000);
    const int pp = find_builtin("poly pad");
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_text(&g_pe, fw_patch_builtin_text(pp), &info) == 0);
    tu_adopt(&g_pe);
    const int chord[3] = {60, 64, 67};
    for (int i = 0; i < 3; ++i) tu_route(&g_pe, fw_midi_note_on(1, chord[i], 100));
    static float st[2 * 256];
    float prev = 0, steady = 0, edit = 0;
    const int vca = tu_id(&g_pe, "VCA"), ps = tu_id(&g_pe, "POLY SUM");
    for (int b = 0; b < 400; ++b) {
        if (b == 200) fw_graph_disconnect(&g_pe.graph, ps, FW_PSUM_IN);
        if (b == 280) fw_graph_connect(&g_pe.graph, vca, 0, ps, FW_PSUM_IN);
        fw_engine_pump(&g_pe);
        fw_engine_render(&g_pe, st, 256);
        for (int s = 0; s < 256; ++s) {
            const float d = fabsf(st[2 * s] - prev);
            prev = st[2 * s];
            if (b >= 120 && b < 200) steady = fmaxf(steady, d);
            if ((b >= 200 && b < 215) || (b >= 280 && b < 295)) edit = fmaxf(edit, d);
        }
    }
    printf("    poly cable out and back in while a chord plays: largest step %.4f (playing: %.4f)\n", edit, steady);
    CHECK(edit < 1.5f * steady + 1e-3f);
    CHECK(fw_out_channels(tu_mod(&g_pe, "VCA"), 0) == 8);
    CHECK(fw_alloc_audio_violations() == viol0);
    fw_engine_free(&g_pe);
}

// 16 voices through the engine: no allocation on the audio thread.
void test_poly_16_voices_no_alloc(void) {
    const long viol0 = fw_alloc_audio_violations();
    tu_engine_empty(&g_pe, 48000);
    const int pp = find_builtin("poly pad");
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_text(&g_pe, fw_patch_builtin_text(pp), &info) == 0);
    tu_set(tu_mod(&g_pe, "KEYBOARD"), "CHANNELS", 16);
    tu_adopt(&g_pe);
    for (int i = 0; i < 16; ++i) tu_route(&g_pe, fw_midi_note_on(1, 40 + 3 * i, 90));
    double rms, lr;
    const double peak = render_peak(&g_pe, 48000, &rms, &lr);
    for (int i = 0; i < 16; ++i) tu_route(&g_pe, fw_midi_note_off(1, 40 + 3 * i));
    tu_route(&g_pe, fw_midi_note_on(1, 50, 90)); // and allocation / stealing on the audio thread
    render_peak(&g_pe, 4800, &rms, &lr);
    printf("    16 voices: VCA %d channels, peak %.2f; audio-thread allocations %ld\n",
           fw_out_channels(tu_mod(&g_pe, "VCA"), 0), peak, fw_alloc_audio_violations() - viol0);
    CHECK(fw_out_channels(tu_mod(&g_pe, "VCA"), 0) == 16);
    CHECK(fw_alloc_audio_violations() == viol0);
    fw_engine_free(&g_pe);
}

// ------------------------------------------------------------------ SIMD

// LADDER's SIMD path (four voices per lane group) against its plain C path:
// the same filter, operation for operation. Stated tolerance: 1e-6 V (a
// part in 5 million of 5 V); on SSE2 it is exact.
void test_poly_ladder_simd(void) {
    static float pitch[16][FW_BLOCK], audio[16][FW_BLOCK], cv[16][FW_BLOCK];
    const int chans[] = {2, 5, 8, 16};
    const int factors[] = {1, 2, 4};
    float worst_all = 0;
    for (size_t ci = 0; ci < sizeof chans / sizeof *chans; ++ci)
        for (size_t fi = 0; fi < 3; ++fi) {
            const int nch = chans[ci];
            FwModule* mg[3] = {mk("MERGE"), mk("MERGE"), mk("MERGE")};
            FwLadder* a = (FwLadder*)mk("LADDER");
            FwLadder* b = (FwLadder*)mk("LADDER");
            b->force_scalar = 1;
            a->force_factor = b->force_factor = factors[fi];
            FwModule* ab[2] = {&a->m, &b->m};
            for (int k = 0; k < 2; ++k) {
                set_param(ab[k], "RES", 0.85f), set_param(ab[k], "DRIVE", 0.6f), set_param(ab[k], "ANALOG", 0.5f);
                set_param(ab[k], "KEYTRK", 0.5f);
            }
            for (int c = 0; c < nch; ++c) {
                fw_set_input(mg[0], c, audio[c]), fw_set_input(mg[1], c, cv[c]), fw_set_input(mg[2], c, pitch[c]);
            }
            for (int k = 0; k < 3; ++k) set_param(mg[k], "CHANNELS", (float)nch);
            for (int k = 0; k < 2; ++k)
                for (int i = 0; i < 3; ++i) fw_connect_poly(mg[i], 0, ab[k], i);
            float worst = 0;
            long t = 0;
            for (int blk = 0; blk < 200; ++blk, t += FW_BLOCK) {
                for (int c = 0; c < nch; ++c)
                    for (int s = 0; s < FW_BLOCK; ++s) {
                        audio[c][s] = 5.0f * sinf(2.0f * FW_PI * (90.0f + 37.0f * (float)c) * (float)(t + s) / PSR);
                        cv[c][s] = 3.0f * sinf((float)(t + s) * 0.0004f * (float)(c + 1));
                        pitch[c][s] = (float)(c % 5) * 0.25f - 0.5f;
                    }
                for (int k = 0; k < 3; ++k) fw_module_process(mg[k], FW_BLOCK);
                for (int k = 0; k < 2; ++k) {
                    fw_poly_refresh(ab[k]);
                    fw_module_process(ab[k], FW_BLOCK);
                }
                for (int c = 0; c < nch; ++c)
                    for (int s = 0; s < FW_BLOCK; ++s) {
                        const float d = fabsf(fw_out_c(&a->m, 0, c)[s] - fw_out_c(&b->m, 0, c)[s]);
                        worst = d != d ? INFINITY : fmaxf(worst, d);
                    }
            }
            worst_all = fmaxf(worst_all, worst);
            for (int k = 0; k < 3; ++k) free(mg[k]);
            free(a), free(b);
        }
    printf("    LADDER %s vs plain C, 2 / 5 / 8 / 16 voices at 1x 2x 4x, RES 85%% DRIVE 60%% ANALOG 50%%: worst %.3g V "
           "(tolerance 1e-6)\n", FW_SIMD_NAME, worst_all);
    CHECK(worst_all <= 1e-6f);
}

// The simd.h operations against plain C on awkward values.
void test_poly_simd_ops(void) {
    const float xs[8] = {0.0f, 1e-30f, 0.3f, 1.0f, 7.9f, 123.0f, 1e6f, 3.5e18f};
    int same = 1;
    for (int i = 0; i < 8; i += 4) {
        float r[4];
        fw_v4_store(r, fw_v4_rsqrt1p(fw_v4_load(xs + i)));
        for (int l = 0; l < 4; ++l) same &= r[l] == fw_rsqrt1p(xs[i + l]);
    }
    printf("    simd.h (%s): rsqrt1p bit-identical to dsp_math's on 8 values: %s\n", FW_SIMD_NAME, same ? "yes" : "no");
    CHECK(same);

    // The saturator, 7 voices four at a time against one at a time: ECO and HIGH, fading in.
    const FwQuality q0 = fw_quality();
    float worst = 0;
    for (int q = 0; q < 2; ++q) {
        fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        static FwSat sa[7], sb[7];
        static float xa[7][FW_BLOCK], xb[7][FW_BLOCK];
        FwSat* pa[7];
        float* px[7];
        for (int c = 0; c < 7; ++c) fw_sat_init(&sa[c]), fw_sat_init(&sb[c]), pa[c] = &sa[c], px[c] = xa[c];
        for (int b = 0; b < 40; ++b) {
            for (int c = 0; c < 7; ++c)
                for (int s = 0; s < FW_BLOCK; ++s)
                    xa[c][s] = xb[c][s] = 14.0f * sinf((float)(b * FW_BLOCK + s) * (0.03f + 0.011f * (float)c));
            fw_sat_block_poly(pa, px, 7, FW_BLOCK, 0.8f, 9.0f, PSR);
            for (int c = 0; c < 7; ++c) fw_sat_block(&sb[c], xb[c], FW_BLOCK, 0.8f, 9.0f, PSR);
            for (int c = 0; c < 7; ++c)
                for (int s = 0; s < FW_BLOCK; ++s) worst = fmaxf(worst, fabsf(xa[c][s] - xb[c][s]));
        }
    }
    fw_quality_set(q0);
    printf("    saturator %s, 7 voices (ECO, HIGH, fading in) vs one at a time: worst %.3g V (tolerance 1e-6)\n",
           FW_SIMD_NAME, worst);
    CHECK(worst <= 1e-6f);
}

// ------------------------------------------------------------------ CPU

// The poly pad (2 VCOs, MIXER POLY, LADDER, 2 ADSRs, VCA per voice, then
// POLY SUM, CHORUS, REVERB) at 1, 8 and 16 voices, every voice sounding: %
// of one core for the whole engine in real time at 48 kHz, best of three
// 1-second runs. Also the LADDER alone at 16 voices, SIMD against plain C.
// The poly pad with `channels` voices, `notes` of them held (from the
// start: the others have never sounded), voice skipping on or off.
static double engine_pct(int channels, int notes, int skip) {
    tu_engine_empty(&g_pe, 48000);
    FwPatchLoadInfo info;
    fw_patch_load_text(&g_pe, fw_patch_builtin_text(find_builtin("poly pad")), &info);
    tu_set(tu_mod(&g_pe, "KEYBOARD"), "CHANNELS", (float)channels);
    tu_adopt(&g_pe);
    g_pe.voice_skip = skip;
    for (int i = 0; i < notes; ++i) tu_route(&g_pe, fw_midi_note_on(1, 45 + 2 * i, 90));
    static float st[2 * 256];
    for (int b = 0; b < 40; ++b) fw_engine_render(&g_pe, st, 256);
    double best = 1e9;
    for (int run = 0; run < 3; ++run) {
        const clock_t t0 = clock();
        for (int b = 0; b < 48000 / 256; ++b) fw_engine_render(&g_pe, st, 256);
        const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        if (secs < best) best = secs;
    }
    fw_engine_free(&g_pe);
    return 100.0 * best * 256.0 * (48000 / 256) / 48000.0;
}

static double vco_pct(int scalar) {
    static float sig[16][FW_BLOCK];
    FwModule* mg = mk("MERGE");
    for (int c = 0; c < 16; ++c) {
        for (int s = 0; s < FW_BLOCK; ++s) sig[c][s] = 0.1f * (float)c - 0.5f;
        fw_set_input(mg, c, sig[c]);
    }
    set_param(mg, "CHANNELS", 16);
    FwVco* v = (FwVco*)mk("VCO");
    v->force_scalar = scalar;
    fw_connect_poly(mg, 0, &v->m, FW_VCO_IN_PITCH);
    fw_module_process(mg, FW_BLOCK);
    fw_poly_refresh(&v->m);
    double best = 1e9;
    for (int run = 0; run < 3; ++run) {
        const clock_t t0 = clock();
        for (int b = 0; b < 48000 / FW_BLOCK; ++b) fw_module_process(&v->m, FW_BLOCK);
        const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        if (secs < best) best = secs;
    }
    free(mg);
    free(v);
    return 100.0 * best;
}

static double ladder_pct(int scalar) {
    static float sig[16][FW_BLOCK];
    FwModule* mg = mk("MERGE");
    for (int c = 0; c < 16; ++c) {
        for (int s = 0; s < FW_BLOCK; ++s) sig[c][s] = 3.0f * sinf((float)s * 0.1f + (float)c);
        fw_set_input(mg, c, sig[c]);
    }
    set_param(mg, "CHANNELS", 16);
    FwLadder* l = (FwLadder*)mk("LADDER");
    l->force_scalar = scalar;
    fw_connect_poly(mg, 0, &l->m, 0);
    fw_module_process(mg, FW_BLOCK);
    fw_poly_refresh(&l->m);
    double best = 1e9;
    for (int run = 0; run < 3; ++run) {
        const clock_t t0 = clock();
        for (int b = 0; b < 48000 / FW_BLOCK; ++b) fw_module_process(&l->m, FW_BLOCK);
        const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        if (secs < best) best = secs;
    }
    free(mg);
    free(l);
    return 100.0 * best;
}

void test_poly_cpu_table(void) {
    const FwQuality q0 = fw_quality();
    // channels, notes held, skipping
    const int row[][3] = {{1, 1, 1}, {8, 8, 1}, {16, 16, 1}, {16, 0, 1}, {16, 4, 1}, {16, 6, 1}, {16, 4, 0}, {16, 6, 0}};
    const char* name[] = {"1 voice", "8 voices", "16 voices, all sounding", "16 voices, nothing held",
                          "16 voices, 4 held", "16 voices, 6 held", "16 voices, 4 held, no skip", "16 voices, 6 held, no skip"};
    enum { NR = sizeof row / sizeof row[0] };
    double pct[2][NR], lad[2][2], vco[2][2];
    for (int q = 0; q < 2; ++q) {
        fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        for (int r = 0; r < NR; ++r) pct[q][r] = engine_pct(row[r][0], row[r][1], row[r][2]);
        lad[q][0] = ladder_pct(0), lad[q][1] = ladder_pct(1);
        vco[q][0] = vco_pct(0), vco[q][1] = vco_pct(1);
    }
    fw_quality_set(q0);
    printf("    CPU, %% of one core at 48 kHz (best of 3), %s:      ECO     HIGH\n", FW_SIMD_NAME);
    for (int r = 0; r < NR; ++r) printf("      poly pad, %-30s %7.1f%% %7.1f%%\n", name[r], pct[0][r], pct[1][r]);
    printf("      LADDER alone, 16 voices, %-8s            %7.1f%% %7.1f%%\n", FW_SIMD_NAME, lad[0][0], lad[1][0]);
    printf("      LADDER alone, 16 voices, plain C             %7.1f%% %7.1f%%\n", lad[0][1], lad[1][1]);
    printf("      VCO alone, 16 voices, %-8s               %7.1f%% %7.1f%%\n", FW_SIMD_NAME, vco[0][0], vco[1][0]);
    printf("      VCO alone, 16 voices, plain C                %7.1f%% %7.1f%%\n", vco[0][1], vco[1][1]);
    // Sanity bounds only (a busy, hot laptop is slower): 16 voices at ECO
    // fit in real time; 4 of 16 held costs less with skipping than without.
    CHECK(pct[0][2] < 100.0 && pct[0][0] < pct[0][2]);
    CHECK(pct[0][4] < pct[0][6] && pct[1][4] < pct[1][6]);
}

// The VCO's SIMD path against its plain C path: ECO (pre-6a), the event path
// with the ECO kernel (sync, linear FM, fast PWM patched) and HIGH, ANALOG
// on, 2 / 5 / 8 / 16 voices.
void test_poly_vco_simd(void) {
    static float pitch[16][FW_BLOCK], gate[16][FW_BLOCK], sync[16][FW_BLOCK], lin[16][FW_BLOCK], pwm[16][FW_BLOCK];
    const int chans[] = {2, 5, 8, 16};
    float worst_all = 0;
    long events = 0;
    for (size_t ci = 0; ci < sizeof chans / sizeof *chans; ++ci)
        for (int path = 0; path < 3; ++path) {
            const int nch = chans[ci];
            FwModule* mg[5];
            for (int k = 0; k < 5; ++k) mg[k] = mk("MERGE"), set_param(mg[k], "CHANNELS", (float)nch);
            FwVco* a = (FwVco*)mk("VCO");
            FwVco* b = (FwVco*)mk("VCO");
            b->force_scalar = 1;
            a->force_ev = b->force_ev = path; // 0 pre-6a, 1 events (ECO kernel), 2 events (HIGH kernel)
            FwModule* ab[2] = {&a->m, &b->m};
            for (int k = 0; k < 2; ++k) {
                set_param(ab[k], "ANALOG", 0.6f), set_param(ab[k], "PWM", 0.8f), set_param(ab[k], "LIN FM", 0.4f);
                set_param(ab[k], "DRIFT", 8.0f);
            }
            for (int c = 0; c < nch; ++c) {
                fw_set_input(mg[0], c, pitch[c]), fw_set_input(mg[1], c, gate[c]), fw_set_input(mg[2], c, pwm[c]);
                fw_set_input(mg[3], c, sync[c]), fw_set_input(mg[4], c, lin[c]);
            }
            const int port[5] = {FW_VCO_IN_PITCH, FW_VCO_IN_GATE, FW_VCO_IN_PWM, FW_VCO_IN_SYNC, FW_VCO_IN_LIN};
            for (int k = 0; k < 2; ++k)
                for (int i = 0; i < (path ? 5 : 3); ++i) fw_connect_poly(mg[i], 0, ab[k], port[i]);
            float worst = 0;
            long t = 0;
            for (int blk = 0; blk < 300; ++blk, t += FW_BLOCK) {
                for (int c = 0; c < nch; ++c)
                    for (int s = 0; s < FW_BLOCK; ++s) {
                        const long u = t + s;
                        pitch[c][s] = (float)((u / 4000 + c) % 7) * 0.3f - 1.0f + 0.002f * sinf((float)u * 0.01f);
                        gate[c][s] = ((u / 3000 + c) % 2) ? 10.0f : 0.0f;
                        pwm[c][s] = 5.0f * sinf((float)u * (0.002f + 0.0007f * (float)c));
                        sync[c][s] = sinf(2.0f * FW_PI * (70.0f + 9.0f * (float)c) * (float)u / PSR) > 0.0f ? 5.0f : -5.0f;
                        lin[c][s] = 4.0f * sinf((float)u * 0.003f * (float)(c + 1));
                    }
                for (int k = 0; k < 5; ++k) fw_module_process(mg[k], FW_BLOCK);
                for (int k = 0; k < 2; ++k) {
                    fw_poly_refresh(ab[k]);
                    fw_module_process(ab[k], FW_BLOCK);
                }
                for (int j = 0; j < FW_VCO_NUM_OUT; ++j)
                    for (int c = 0; c < nch; ++c)
                        for (int s = 0; s < FW_BLOCK; ++s) {
                            const float d = fabsf(fw_out_c(&a->m, j, c)[s] - fw_out_c(&b->m, j, c)[s]);
                            worst = d != d ? INFINITY : fmaxf(worst, d);
                        }
            }
            for (int c = 0; c < nch; ++c) events += (long)a->v[c].n;
            worst_all = fmaxf(worst_all, worst);
            for (int k = 0; k < 5; ++k) free(mg[k]);
            free(a), free(b);
        }
    printf("    VCO %s vs plain C, 2 / 5 / 8 / 16 voices, pre-6a / events ECO (sync, lin FM, PWM) / HIGH, ANALOG 60%%: "
           "worst %.3g V (tolerance 1e-6)\n", FW_SIMD_NAME, worst_all);
    CHECK(worst_all <= 1e-6f && events > 0);
}

// simd_math.h against dsp_math.h, bit for bit, over a dense sweep.
void test_poly_simd_math(void) {
    long bad_e = 0, bad_s = 0, n = 0;
    for (int i = 0; i < 400000; i += 4) {
        float xs[4], ts[4];
        for (int l = 0; l < 4; ++l) {
            xs[l] = -140.0f + 280.0f * (float)(i + l) / 400000.0f; // past both ends
            ts[l] = -3.0f + 6.0f * (float)(i + l) / 400000.0f;
        }
        float e[4], s[4];
        fw_v4_store(e, fw_v4_exp2f(fw_v4_load(xs)));
        fw_v4_store(s, fw_v4_sin2pi(fw_v4_load(ts)));
        for (int l = 0; l < 4; ++l, ++n) {
            bad_e += memcmp(&e[l], &(float){fw_exp2f(xs[l])}, 4) != 0;
            bad_s += memcmp(&s[l], &(float){fw_sin2pi(ts[l])}, 4) != 0;
        }
    }
    printf("    simd_math (%s): exp2f and sin2pi bit-identical to dsp_math on %ld values each: %ld / %ld differ\n",
           FW_SIMD_NAME, n, bad_e, bad_s);
    CHECK(bad_e == 0 && bad_s == 0);
}

// Voice skipping (dsp/module.h): the poly pad at 16 voices, rendered with
// skipping on and off side by side. Five notes held (eleven voices never
// sound: asleep from the start), released, the releases ring out and every
// voice falls asleep; then three new notes wake voices up. Up to the first
// wake the two renders are the same sample for sample (the skipped voices
// were silent anyway, the releases finish exactly as they did). After it
// they differ only in where each woken oscillator is in its cycle (a real
// synth's free-running VCOs are anywhere too): no click, the same level
// (within the beat of the two detuned VCOs).
static FwEngine g_sk[2];

static double sk_rms(const float* x, int a, int b) {
    double e = 0;
    for (int i = a; i < b; ++i) e += (double)x[i] * x[i];
    return sqrt(e / (double)(b - a));
}

void test_poly_voice_skip(void) {
    enum { SR = 48000, CH = 240, TOTAL = SR * 6, WAKE = SR * 36 / 10, WOFF = SR * 56 / 10 }; // (multiples of CH)
    static float out[2][TOTAL]; // left channel
    const FwQuality q0 = fw_quality();
    for (int q = 0; q < 2; ++q) {
        fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        for (int k = 0; k < 2; ++k) {
            FwEngine* e = &g_sk[k];
            tu_engine_empty(e, SR);
            FwPatchLoadInfo info;
            CHECK(fw_patch_load_text(e, fw_patch_builtin_text(find_builtin("poly pad")), &info) == 0);
            tu_set(tu_mod(e, "KEYBOARD"), "CHANNELS", 16);
            tu_adopt(e);
            e->voice_skip = k == 0;
        }
        const int held[5] = {48, 52, 55, 59, 62}, wake[3] = {50, 57, 64};
        uint64_t skips_held = 0, skips_rel0 = 0, skips_rel1 = 0, skips_ref = 0;
        float st[2 * CH];
        for (int pos = 0; pos < TOTAL; pos += CH) {
            for (int k = 0; k < 2; ++k) {
                FwEngine* e = &g_sk[k];
                if (pos == 0)
                    for (int i = 0; i < 5; ++i) tu_route(e, fw_midi_note_on(1, held[i], 100));
                if (pos == SR)
                    for (int i = 0; i < 5; ++i) tu_route(e, fw_midi_note_off(1, held[i]));
                if (pos == WAKE)
                    for (int i = 0; i < 3; ++i) tu_route(e, fw_midi_note_on(1, wake[i], 100));
                if (pos == WOFF)
                    for (int i = 0; i < 3; ++i) tu_route(e, fw_midi_note_off(1, wake[i]));
                fw_engine_render(e, st, CH);
                for (int s = 0; s < CH; ++s) out[k][pos + s] = st[2 * s];
            }
            if (pos + CH == SR) skips_held = g_sk[0].skips;
            if (pos + CH == SR * 3) skips_rel0 = g_sk[0].skips;
            if (pos + CH == WAKE) skips_rel1 = g_sk[0].skips;
        }
        skips_ref = g_sk[1].skips;
        // Up to the wake: the same.
        long differ = 0;
        float peak = 0;
        int first = -1;
        for (int i = 0; i < WAKE; ++i) {
            if (out[0][i] != out[1][i] && first < 0) first = i;
            differ += out[0][i] != out[1][i];
            peak = fmaxf(peak, fabsf(out[1][i]));
        }
        // After it: the largest step from one sample to the next (a click is
        // a step) over the first 50 ms, against the reference; the level.
        float step[2] = {0, 0}, early = 0;
        for (int k = 0; k < 2; ++k)
            for (int i = WAKE; i < WAKE + SR / 20; ++i) step[k] = fmaxf(step[k], fabsf(out[k][i] - out[k][i - 1]));
        for (int i = WAKE; i < WAKE + SR / 200; ++i) early = fmaxf(early, fabsf(out[0][i] - out[1][i]));
        const double r0 = sk_rms(out[0], WAKE + SR / 10, WOFF), r1 = sk_rms(out[1], WAKE + SR / 10, WOFF);
        const double db = 20.0 * log10(r0 / r1);
        // Voices asleep on average: skips / (4 voice-chain modules x sub-blocks);
        // a 240-frame render is 8 sub-blocks (7 of 32, one of 16).
        const double sub_s = 8.0 * SR / CH;
        printf("    %s: up to the wake (3.6 s, peak %.2f V) %ld samples differ; voices asleep on average: %.1f of 16 "
               "with 5 held, %.1f while nothing sounds (skipping off: %llu skipped)\n",
               q ? "HIGH" : "ECO ", peak, differ, (double)skips_held / (4.0 * sub_s),
               (double)(skips_rel1 - skips_rel0) / (4.0 * sub_s * 0.6), (unsigned long long)skips_ref);
        printf("          after: largest sample step %.4f V (no skip %.4f V); first 5 ms differ by <= %.4f V; level %+.2f dB\n",
               step[0], step[1], early, db);
        if (differ) printf("          first difference at sample %d: %.9g vs %.9g\n", first, out[0][first], out[1][first]);
        CHECK(differ == 0 && peak > 0.1f);
        CHECK(skips_held > 0 && skips_rel1 > skips_rel0 && skips_ref == 0);
        CHECK(step[0] <= step[1] * 1.25f + 1e-3f);
        CHECK(early < 0.01f * peak);
        // (Each pad voice is two VCOs 14 cents apart: their beat, about once a
        // second, starts elsewhere when they wake elsewhere in their cycles.)
        CHECK(fabs(db) < 2.0);
        for (int k = 0; k < 2; ++k) fw_engine_free(&g_sk[k]);
    }
    fw_quality_set(q0);
}

// Voice skipping's rules: it must never change what is heard. The poly pad
// at 16 voices with three notes held, skipping on against off, in cases
// where some or all of the sleeping voices must run after all: the VCA's
// GAIN knob open (a drone: every voice heard), the LADDER also patched
// into something that hears every channel, the amp envelope's cable to
// the VCA pulled and put back while playing (crossfades), and the
// CHANNELS count changed while playing.
void test_poly_voice_skip_rules(void) {
    enum { SR = 48000, CH = 240, TOTAL = SR };
    static float out[2][TOTAL];
    const char* name[] = {"as built", "VCA GAIN open", "LADDER also into POLY SUM pan", "amp env cable pulled + back",
                          "CHANNELS 16 -> 6 -> 16"};
    for (int cs = 0; cs < 5; ++cs) {
        for (int k = 0; k < 2; ++k) {
            FwEngine* e = &g_sk[k];
            tu_engine_empty(e, SR);
            FwPatchLoadInfo info;
            CHECK(fw_patch_load_text(e, fw_patch_builtin_text(find_builtin("poly pad")), &info) == 0);
            tu_set(tu_mod(e, "KEYBOARD"), "CHANNELS", 16);
            if (cs == 1) tu_set(tu_mod(e, "VCA"), "GAIN", 0.3f);
            if (cs == 2) fw_graph_connect(&e->graph, tu_id(e, "LADDER"), FW_LAD_OUT, tu_id(e, "POLY SUM"), FW_PSUM_IN_PAN);
            tu_adopt(e);
            e->voice_skip = k == 0;
        }
        uint64_t skips = 0;
        float st[2 * CH];
        for (int pos = 0; pos < TOTAL; pos += CH) {
            for (int k = 0; k < 2; ++k) {
                FwEngine* e = &g_sk[k];
                if (pos == 0)
                    for (int i = 0; i < 3; ++i) tu_route(e, fw_midi_note_on(1, 57 + 4 * i, 100));
                if (cs == 3 && pos == SR / 2) fw_graph_disconnect(&e->graph, tu_id(e, "VCA"), FW_VCA_IN_CV);
                if (cs == 3 && pos == SR * 7 / 10)
                    fw_graph_connect(&e->graph, tu_id(e, "AMP ENV"), 0, tu_id(e, "VCA"), FW_VCA_IN_CV);
                if (cs == 4 && pos == SR * 4 / 10) tu_set(tu_mod(e, "KEYBOARD"), "CHANNELS", 6);
                if (cs == 4 && pos == SR * 6 / 10) tu_set(tu_mod(e, "KEYBOARD"), "CHANNELS", 16);
                fw_engine_pump(e);
                fw_engine_render(e, st, CH);
                for (int s = 0; s < CH; ++s) out[k][pos + s] = st[2 * s];
            }
        }
        skips = g_sk[0].skips;
        long differ = 0;
        for (int i = 0; i < TOTAL; ++i) differ += out[0][i] != out[1][i];
        printf("    %-32s: %ld samples differ, %llu voice-blocks skipped\n", name[cs], differ, (unsigned long long)skips);
        CHECK(differ == 0);
        if (cs == 1 || cs == 2) CHECK(skips == 0);
        else CHECK(skips > 0);
        for (int k = 0; k < 2; ++k) fw_engine_free(&g_sk[k]);
    }
}
