// The ANALOG character (milestone 6a): at ANALOG 0 (and ECO quality) the
// output is bit-identical to Fernwire before 6a. The reference hashes below
// were taken from commit 965f870 (the last commit before 6a) rendering the
// same patches with the same test harness.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dsp/quality.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "midi/midi.h"
#include "test.h"
#include "tu_engine.h"

#define NSR 48000

static FwEngine g_ne;
static float g_nbuf[64 * 2];

static uint64_t fnv(uint64_t h, const float* x, int n) {
    for (int i = 0; i < n; ++i) {
        uint32_t b;
        memcpy(&b, &x[i], 4);
        for (int k = 0; k < 4; ++k) h = (h ^ ((b >> (8 * k)) & 0xFFu)) * 0x100000001B3ull;
    }
    return h;
}

// Render `seconds` of the engine's stereo output; hash it.
static uint64_t render_hash(double seconds, int with_notes, double* rms) {
    uint64_t h = 0xCBF29CE484222325ull;
    double s2 = 0.0;
    const int blocks = (int)(seconds * NSR / 64);
    for (int b = 0; b < blocks; ++b) {
        if (with_notes && b % 300 == 0) tu_route(&g_ne, fw_midi_note_on(1, 48 + (b / 300) % 12 * 2, 100));
        if (with_notes && b % 300 == 200) tu_route(&g_ne, fw_midi_note_off(1, 48 + (b / 300) % 12 * 2));
        fw_engine_render(&g_ne, g_nbuf, 64);
        h = fnv(h, g_nbuf, 128);
        for (int i = 0; i < 128; ++i) s2 += (double)g_nbuf[i] * g_nbuf[i];
    }
    *rms = sqrt(s2 / (blocks * 128.0));
    return h;
}

#define REF_DEFAULT 0x7EE4B6A376687B7Dull // 4 s of the built-in default patch (965f870)
#define REF_CLASSIC 0x329649355F5D3589ull // 4 s of the classic patch, notes played (965f870)

// Every ANALOG knob in the patch to 0 (the clean setting).
static void analog_off(FwEngine* e) {
    for (int i = 0; i < e->graph.n_nodes; ++i) {
        FwModule* m = e->graph.node[i]->m;
        if (m) tu_set(m, "ANALOG", 0.0f);
    }
}

void test_analog_null(void) {
    // ECO: the pre-6a algorithms. (HIGH changes the sound on purpose: the
    // VCO's wider anti-aliasing.)
    fw_quality_set(FW_QUALITY_ECO);
    double rms_d = 0.0, rms_c = 0.0;
    tu_engine_default(&g_ne, NSR);
    analog_off(&g_ne);
    const uint64_t hd = render_hash(4.0, 0, &rms_d);
    tu_engine_classic(&g_ne, NSR);
    analog_off(&g_ne);
    const uint64_t hc = render_hash(4.0, 1, &rms_c);
    printf("    null test, ANALOG 0: default patch %016llX (ref %016llX, rms %.4f), classic + notes %016llX (ref %016llX, rms %.4f)\n",
           (unsigned long long)hd, (unsigned long long)REF_DEFAULT, rms_d, (unsigned long long)hc,
           (unsigned long long)REF_CLASSIC, rms_c);
    CHECK(hd == REF_DEFAULT);
    CHECK(hc == REF_CLASSIC);
    fw_quality_set(FW_QUALITY_HIGH);
    fw_engine_free(&g_ne);
}

// ---------------------------------------------------------------- tolerances, from the patch

#include <stdlib.h>

#include "dsp/ladder.h"
#include "dsp/mixer.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/dsp_math.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "engine/graph.h"
#include "engine/registry.h"
#include "test_util.h"

static FwEngine g_na, g_nb;

static const FwAnalog* analog_of(const FwNode* n) {
    const char* t = n->type->name;
    if (strcmp(t, "VCO") == 0) return &((const FwVco*)n->m)->v[0].analog;
    if (strcmp(t, "VCF") == 0) return &((const FwVcf*)n->m)->v[0].analog;
    if (strcmp(t, "LADDER") == 0) return &((const FwLadder*)n->m)->v[0].analog;
    if (strcmp(t, "VCA") == 0) return &((const FwVca*)n->m)->v[0].analog;
    if (strcmp(t, "MIXER") == 0) return &((const FwMixer*)n->m)->v[0].analog;
    return NULL;
}

void test_analog_tolerances_from_patch(void) {
    // The default patch plus a second VCO, VCF, LADDER, VCA and MIXER; every
    // ANALOG at full.
    tu_engine_default(&g_na, NSR);
    FwGraph* g = &g_na.graph;
    const char* types[5] = {"VCO", "VCF", "LADDER", "VCA", "MIXER"};
    for (int i = 0; i < 5; ++i) fw_graph_add(g, types[i], NULL, 0, 0, 0, 0);
    fw_graph_commit(g, 0);
    for (int i = 0; i < g->n_nodes; ++i) tu_set(g->node[i]->m, "ANALOG", 1.0f);
    char* text = fw_patch_save_text(&g_na);
    CHECK(text != NULL);
    // Every analog module's seed is in the file.
    int with_analog = 0, seeded = 0;
    for (int i = 0; i < g->n_nodes; ++i)
        if (analog_of(g->node[i])) {
            ++with_analog;
            char key[48];
            snprintf(key, sizeof key, "module %d ", g->node[i]->id);
            const char* line = strstr(text, key);
            const char* eol = line ? strchr(line, '\n') : NULL;
            const char* sd = line ? strstr(line, "seed=0x") : NULL;
            seeded += sd && eol && sd < eol;
        }
    CHECK(with_analog >= 9 && seeded == with_analog);
    // Two loads of the file: the same parts, module by module, as the
    // engine that saved it; and the same sound, sample for sample.
    FwPatchLoadInfo info;
    tu_engine_empty(&g_nb, NSR);
    CHECK(fw_patch_load_text(&g_nb, text, &info) == 0 && info.skipped == 0 && info.version == FW_PATCH_VERSION);
    int same = 1, differ = 0, pairs = 0;
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwAnalog* a = analog_of(g->node[i]);
        const FwNode* nb = fw_graph_node(&g_nb.graph, g->node[i]->id);
        if (!a || !nb) continue;
        same &= memcmp(a->tol, analog_of(nb)->tol, sizeof a->tol) == 0;
        float an = -1.0f;
        for (int k = 0; k < nb->m->cls->n_params; ++k)
            if (strcmp(nb->m->cls->params[k].name, "ANALOG") == 0) an = nb->m->params[k].value;
        same &= an == 1.0f; // (a v3 file: its ANALOG values, not the pre-6a zeros)
        // ... and two modules of a type never share their parts.
        for (int j = 0; j < i; ++j)
            if (g->node[j]->type == g->node[i]->type && analog_of(g->node[j])) {
                ++pairs;
                differ += memcmp(a->tol, analog_of(g->node[j])->tol, sizeof a->tol) != 0;
            }
    }
    CHECK(same);
    CHECK(pairs >= 4 && differ == pairs);
    double r1, r2;
    // g_ne is render_hash's engine: load the file into it twice.
    tu_engine_empty(&g_ne, NSR);
    fw_patch_load_text(&g_ne, text, &info);
    const uint64_t ha = render_hash(1.0, 1, &r1);
    tu_engine_empty(&g_ne, NSR);
    fw_patch_load_text(&g_ne, text, &info);
    const uint64_t hb = render_hash(1.0, 1, &r2);
    CHECK(ha == hb && r1 > 0.001);
    // A different seed in the file: different parts, a different sound.
    char* other = (char*)malloc(strlen(text) + 1);
    strcpy(other, text);
    char* vco_line = strstr(other, " VCO ");
    char* sd = vco_line ? strstr(vco_line, "seed=0x") : NULL; // the first VCO's
    CHECK(sd != NULL);
    if (sd) sd[7] = sd[7] == '1' ? '2' : '1';
    tu_engine_empty(&g_ne, NSR);
    fw_patch_load_text(&g_ne, other, &info);
    const uint64_t hc = render_hash(1.0, 1, &r2);
    printf("    tolerances: %d analog modules, all seeded in the file; reloaded twice: the same parts and the same "
           "sound (%016llX); one seed changed: a different sound\n",
           with_analog, (unsigned long long)ha);
    CHECK(hc != ha);
    free(other);
    fw_free(text);
    fw_engine_free(&g_ne);
    fw_engine_free(&g_na);
    fw_engine_free(&g_nb);
}

// ---------------------------------------------------------------- the knob scales the parts

static double zc_hz(const float* x, int n) {
    double first = -1.0, last = -1.0;
    int c = 0;
    for (int i = 1; i < n; ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
            const double t = (i - 1) + (double)(-x[i - 1]) / (double)(x[i] - x[i - 1]);
            if (first < 0.0) first = t;
            else ++c;
            last = t;
        }
    return c * (double)NSR / (last - first);
}

void test_analog_vco_tuning_and_drift(void) {
    const int n = NSR;
    float* y = (float*)malloc(sizeof(float) * n * 12);
    FwVco v;
    TestSrc p;
    tsrc_fill(&p, 0.0f); // C4
    // ANALOG 0: exact. ANALOG 1: the part's offset (12 cents x tol0) plus
    // the 1 V/oct scale error at 0 V (none) and the wander (+/-16 cents).
    double cents[3];
    const float amounts[3] = {0.0f, 0.5f, 1.0f};
    for (int k = 0; k < 3; ++k) {
        fw_vco_init(&v, NULL, NSR, 77);
        tu_set(&v.m, "DRIFT", 0.0f);
        tu_set(&v.m, "ANALOG", amounts[k]);
        v.m.in[FW_VCO_IN_PITCH] = p.buf;
        tu_render(&v.m, FW_VCO_OUT_SINE, y, n, NULL, NULL);
        cents[k] = 1200.0 * log2(zc_hz(y + 1000, n - 1000) / FW_C4_HZ);
    }
    const double part = 12.0 * v.v[0].analog.tol[0];
    printf("    VCO ANALOG: tuning off by %+.3f / %+.2f / %+.2f cents at 0 / 0.5 / 1 (this part: %+.2f cents at full, "
           "plus drift)\n", cents[0], cents[1], cents[2], part);
    CHECK(fabs(cents[0]) < 0.05);
    CHECK(fabs(cents[2] - part) < 18.0);              // the part, within the wander's reach
    CHECK(fabs(cents[1]) < fabs(cents[2]) + 6.0);     // half the knob: no more than full
    // The drift: slow (no fast wobble), bounded, and moving.
    fw_vco_init(&v, NULL, NSR, 77);
    tu_set(&v.m, "DRIFT", 0.0f);
    tu_set(&v.m, "ANALOG", 1.0f);
    v.m.in[FW_VCO_IN_PITCH] = p.buf;
    tu_render(&v.m, FW_VCO_OUT_SINE, y, n * 12, NULL, NULL);
    double lo = 1e9, hi = -1e9, worst_step = 0.0, prev = 0.0;
    for (int w = 0; w < 24; ++w) {
        const double c = 1200.0 * log2(zc_hz(y + w * n / 2, n / 2) / FW_C4_HZ);
        lo = fmin(lo, c), hi = fmax(hi, c);
        if (w) worst_step = fmax(worst_step, fabs(c - prev));
        prev = c;
    }
    printf("    VCO ANALOG drift over 12 s: %+.2f .. %+.2f cents, at most %.2f cents between half-seconds\n", lo, hi,
           worst_step);
    CHECK(hi - lo > 3.0 && hi - lo < 40.0); // full knob: an obvious wander, bounded
    CHECK(worst_step < 20.0);
    free(y);
}

// ---------------------------------------------------------------- VCF DRIVE

static double thd(const float* y, int n, double f0) {
    const double h1 = tu_dft_mag(y, n, f0, NSR);
    double hs = 0.0;
    for (int k = 2; k <= 9; ++k) {
        const double m = tu_dft_mag(y, n, k * f0, NSR);
        hs += m * m;
    }
    return sqrt(hs) / h1;
}

typedef struct {
    TestSrc* in;
    double ph, hz, amp;
} Sine;

static void sine_feed(void* user, int offset) {
    (void)offset;
    Sine* s = (Sine*)user;
    for (int i = 0; i < FW_BLOCK; ++i) {
        s->in->buf[i] = (float)(s->amp * sin(2.0 * 3.14159265358979323846 * s->ph));
        s->ph += s->hz / NSR;
        if (s->ph >= 1.0) s->ph -= 1.0;
    }
}

static double alias_db(const float* y, int n, double f0) {
    double pw = 0.0;
    for (int k = 2; k <= 40; ++k) {
        const double fk = k * f0;
        if (fk < NSR / 2.0) continue;
        double fa = fmod(fk, (double)NSR);
        if (fa > NSR / 2.0) fa = NSR - fa;
        if (fa > 20000.0 || fa < 80.0 || fabs(fa - round(fa / f0) * f0) < 80.0) continue;
        const double m = tu_dft_mag(y, n, fa, NSR);
        pw += m * m;
    }
    const double f = tu_dft_mag(y, n, f0, NSR);
    return 10.0 * log10(f * f / (pw + 1e-30));
}

void test_vcf_drive(void) {
    const int n = 16384, skip = 4096;
    float* y = (float*)malloc(sizeof(float) * (n + skip));
    float* z = (float*)malloc(sizeof(float) * (n + skip));
    FwVcf f, ref;
    TestSrc in, in2;
    // DRIVE: harmonics grow with the knob (1 kHz, 5 V, cutoff open).
    double t[3];
    const float drives[3] = {0.0f, 0.3f, 1.0f};
    for (int k = 0; k < 3; ++k) {
        fw_vcf_init(&f, NULL, NSR);
        tu_set(&f.m, "CUTOFF", 18000.0f);
        tu_set(&f.m, "RES", 0.0f);
        tu_set(&f.m, "ANALOG", 0.0f);
        tu_set(&f.m, "DRIVE", drives[k]);
        f.m.in[FW_VCF_IN_AUDIO] = in.buf;
        Sine s = {&in, 0.0, 1000.0, 5.0};
        tu_render(&f.m, FW_VCF_OUT_LP, y, n + skip, sine_feed, &s);
        t[k] = thd(y + skip, n, 1000.0);
    }
    printf("    VCF DRIVE 0 / 0.3 / 1, 1 kHz at 5 V: THD %.4f%% / %.2f%% / %.1f%%\n", 100 * t[0], 100 * t[1], 100 * t[2]);
    CHECK(t[0] < 1e-4 && t[1] > 0.005 && t[2] > 0.05);
    // Aliasing of the driven filter, with and without oversampling (5 kHz).
    double a[3];
    for (int k = 0; k < 3; ++k) {
        fw_quality_set(k == 2 ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
        fw_vcf_init(&f, NULL, NSR);
        f.force_1x = k == 0;
        tu_set(&f.m, "CUTOFF", 18000.0f);
        tu_set(&f.m, "RES", 0.0f);
        tu_set(&f.m, "ANALOG", 0.0f);
        tu_set(&f.m, "DRIVE", 1.0f);
        f.m.in[FW_VCF_IN_AUDIO] = in.buf;
        Sine s = {&in, 0.0, 4987.0, 5.0};
        tu_render(&f.m, FW_VCF_OUT_LP, y, n + skip, sine_feed, &s);
        a[k] = alias_db(y + skip, n, 4987.0);
    }
    fw_quality_set(FW_QUALITY_HIGH);
    printf("    VCF full DRIVE, 5 kHz sine: audible aliases %.1f dB below the fundamental at 1x, %.1f dB at 2x (ECO), "
           "%.1f dB at 4x (HIGH)\n", a[0], a[1], a[2]);
    CHECK(a[1] > a[0] + 10.0 && a[2] > a[1]);
    // DRIVE up and back to 0: no click on the way, and exactly the clean
    // filter again after the 10 ms crossfade.
    fw_vcf_init(&f, NULL, NSR);
    fw_vcf_init(&ref, NULL, NSR);
    FwVcf* both[2] = {&f, &ref};
    for (int k = 0; k < 2; ++k) {
        tu_set(&both[k]->m, "CUTOFF", 800.0f);
        tu_set(&both[k]->m, "ANALOG", 0.0f);
        both[k]->m.in[FW_VCF_IN_AUDIO] = k ? in2.buf : in.buf;
    }
    Sine s1 = {&in, 0.0, 110.0, 4.0}, s2 = {&in2, 0.0, 110.0, 4.0};
    const int blocks = (int)(0.6 * NSR) / FW_BLOCK;
    float worst_step = 0.0f, ref_step = 0.0f;
    int exact_after = 1;
    for (int b = 0; b < blocks; ++b) {
        if (b == blocks / 4) fw_param_set_value(&f.m.params[FW_VCF_P_DRIVE], 0.4f); // smoothed, like a knob
        if (b == blocks / 2) fw_param_set_value(&f.m.params[FW_VCF_P_DRIVE], 0.0f);
        sine_feed(&s1, 0);
        sine_feed(&s2, 0);
        fw_module_process(&f.m, FW_BLOCK);
        fw_module_process(&ref.m, FW_BLOCK);
        for (int i = 0; i < FW_BLOCK; ++i) {
            const int at = b * FW_BLOCK + i;
            y[at % (n + skip)] = f.m.out[FW_VCF_OUT_LP][i];
            if (at > 0) {
                worst_step = fmaxf(worst_step, fabsf(f.m.out[0][i] - z[0]));
                ref_step = fmaxf(ref_step, fabsf(ref.m.out[0][i] - z[1]));
            }
            z[0] = f.m.out[0][i];
            z[1] = ref.m.out[0][i];
            if (b > blocks / 2 + (int)(0.05 * NSR) / FW_BLOCK) exact_after &= f.m.out[0][i] == ref.m.out[0][i];
        }
    }
    printf("    VCF DRIVE 0 -> 0.4 -> 0 while playing: largest step %.3f V (clean %.3f V); clean again exactly after the "
           "crossfade: %s\n", worst_step, ref_step, exact_after ? "yes" : "no");
    CHECK(worst_step < 2.0f * ref_step + 0.05f);
    CHECK(exact_after);
    free(y);
    free(z);
}

// ---------------------------------------------------------------- VCA / MIXER saturation

void test_vca_mixer_saturation(void) {
    const int n = 16384, skip = 4096;
    float* y = (float*)malloc(sizeof(float) * (n + skip));
    float* z = (float*)malloc(sizeof(float) * (n + skip));
    FwVca v;
    TestSrc in, cv;
    tsrc_fill(&cv, 0.0f);
    double t[3], pk[3];
    const float amounts[3] = {0.0f, FW_ANALOG_DEFAULT, 1.0f};
    for (int k = 0; k < 3; ++k) {
        fw_vca_init(&v, NULL, NSR);
        tu_set(&v.m, "GAIN", 1.0f);
        tu_set(&v.m, "ANALOG", amounts[k]);
        v.m.in[FW_VCA_IN_AUDIO] = in.buf;
        v.m.in[FW_VCA_IN_CV] = cv.buf;
        Sine s = {&in, 0.0, 1000.0, 10.0}; // hot: 10 V
        tu_render(&v.m, FW_VCA_OUT_AUDIO, y, n + skip, sine_feed, &s);
        t[k] = thd(y + skip, n, 1000.0);
        pk[k] = tu_peak(y + skip, n);
    }
    printf("    VCA, 10 V in at full gain, ANALOG 0 / %.2f / 1: peak %.2f / %.2f / %.2f V, THD %.4f%% / %.2f%% / %.1f%%\n",
           FW_ANALOG_DEFAULT, pk[0], pk[1], pk[2], 100 * t[0], 100 * t[1], 100 * t[2]);
    CHECK(t[0] < 1e-4 && fabs(pk[0] - 10.0) < 0.01);
    CHECK(t[1] > 0.002 && t[2] > 0.03 && pk[2] < 8.5);
    // At a voice's usual level (5 V): gentle at 50%, more at 100%.
    double t5[3];
    const float a5[3] = {FW_ANALOG_DEFAULT, 0.5f, 1.0f};
    for (int k = 0; k < 3; ++k) {
        fw_vca_init(&v, NULL, NSR);
        tu_set(&v.m, "GAIN", 1.0f);
        tu_set(&v.m, "ANALOG", a5[k]);
        v.m.in[FW_VCA_IN_AUDIO] = in.buf;
        v.m.in[FW_VCA_IN_CV] = cv.buf;
        Sine s5 = {&in, 0.0, 1000.0, 5.0};
        tu_render(&v.m, FW_VCA_OUT_AUDIO, y, n + skip, sine_feed, &s5);
        t5[k] = thd(y + skip, n, 1000.0);
    }
    printf("    VCA, 5 V in, ANALOG 15 / 50 / 100%%: THD %.2f%% / %.2f%% / %.1f%%\n", 100 * t5[0], 100 * t5[1], 100 * t5[2]);
    CHECK(t5[0] < 0.005 && t5[1] > 0.005 && t5[1] < 0.05 && t5[2] > 2.0 * t5[1]);
    // Oversampled: aliasing vs the same curve at 1x (7 kHz, 10 V, ANALOG 1).
    fw_vca_init(&v, NULL, NSR);
    tu_set(&v.m, "GAIN", 1.0f);
    tu_set(&v.m, "ANALOG", 1.0f);
    v.m.in[FW_VCA_IN_AUDIO] = in.buf;
    v.m.in[FW_VCA_IN_CV] = cv.buf;
    Sine s = {&in, 0.0, 6987.0, 10.0};
    tu_render(&v.m, FW_VCA_OUT_AUDIO, y, n + skip, sine_feed, &s);
    const float g = 1.0f + 0.122f * v.v[0].analog.tol[0];             // the part's gain (vca.c AN_GAIN)
    const double hr = fw_analog_headroom(FW_VCA_HEADROOM_V, 1.0f); // and the headroom at full
    for (int i = 0; i < n + skip; ++i) {
        const double x = 10.0 * sin(2.0 * 3.14159265358979323846 * 6987.0 * i / NSR) * g / hr;
        z[i] = (float)(hr * x / sqrt(1.0 + x * x));
    }
    const double a_os = alias_db(y + skip, n, 6987.0), a_1x = alias_db(z + skip, n, 6987.0);
    printf("    VCA saturation, 7 kHz at 10 V: audible aliases %.1f dB below the fundamental oversampled (HIGH), "
           "%.1f dB at 1x\n", a_os, a_1x);
    CHECK(a_os > a_1x + 20.0);
    // MIXER: four hot inputs compress; ANALOG 0 is an exact sum.
    FwMixer x;
    TestSrc ins[4];
    double mpk[2];
    for (int k = 0; k < 2; ++k) {
        fw_mixer_init(&x, NULL, NSR);
        tu_set(&x.m, "ANALOG", k ? 1.0f : 0.0f);
        for (int i = 0; i < 4; ++i) {
            tsrc_fill(&ins[i], 4.0f); // 16 V of DC summed
            x.m.in[i] = ins[i].buf;
            tu_set(&x.m, i == 0 ? "LEVEL 1" : i == 1 ? "LEVEL 2" : i == 2 ? "LEVEL 3" : "LEVEL 4", 1.0f);
        }
        tu_render(&x.m, FW_MIX_OUT, y, 4096, NULL, NULL);
        mpk[k] = y[4095];
    }
    printf("    MIXER, four 4 V inputs: %.3f V at ANALOG 0, %.2f V at ANALOG 1\n", mpk[0], mpk[1]);
    CHECK_NEAR(mpk[0], 16.0, 1e-4);
    CHECK(mpk[1] < 8.0 && mpk[1] > 3.0); // full knob: the headroom falls to 4.8 V
    free(y);
    free(z);
}
