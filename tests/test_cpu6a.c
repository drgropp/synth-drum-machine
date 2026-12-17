// CPU per module (milestone 6a), at quality ECO and HIGH: % of one core to
// run the module alone in real time at 48 kHz, best of three 1-second runs
// (the laptop's background load only ever adds).

#include <math.h>
#include <stdio.h>
#include <time.h>

#include "dsp/ladder.h"
#include "dsp/mixer.h"
#include "dsp/quality.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"
#include "test.h"
#include "test_util.h"

#define CSR 48000

typedef struct {
    const char* name;
    FwModule* m;
} Case;

static float g_saw[FW_BLOCK], g_cv[FW_BLOCK], g_sync[FW_BLOCK];
static double g_ph = 0.0, g_ph2 = 0.0;

static void fill_inputs(void) {
    for (int i = 0; i < FW_BLOCK; ++i) {
        g_saw[i] = (float)(10.0 * g_ph - 5.0);
        g_sync[i] = g_ph2 < 0.5 ? 5.0f : -5.0f;
        g_cv[i] = (float)(2.0 * sin(6.283185307 * g_ph2));
        g_ph += 220.0 / CSR;
        if (g_ph >= 1.0) g_ph -= 1.0;
        g_ph2 += 97.0 / CSR;
        if (g_ph2 >= 1.0) g_ph2 -= 1.0;
    }
}

static double pct_of_core(FwModule* m) {
    double best = 1e9;
    for (int run = 0; run < 3; ++run) {
        const int blocks = CSR / FW_BLOCK;
        const clock_t t0 = clock();
        for (int b = 0; b < blocks; ++b) {
            fill_inputs();
            fw_module_process(m, FW_BLOCK);
        }
        const double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        if (secs < best) best = secs;
    }
    return 100.0 * best; // 1 s of audio
}

static void set(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

static FwVco g_vco[2];
static FwVcf g_vcf[2];
static FwLadder g_lad;
static FwVca g_vca[2];
static FwMixer g_mix[2];

void test_cpu_per_module(void) {
    fw_vco_init(&g_vco[0], "VCO", CSR, 1);
    fw_vco_init(&g_vco[1], "VCO sync", CSR, 2);
    for (int i = 0; i < 2; ++i) g_vco[i].m.in[FW_VCO_IN_PITCH] = g_cv;
    g_vco[1].m.in[FW_VCO_IN_SYNC] = g_sync;
    g_vco[1].m.patched |= 1u << FW_VCO_IN_SYNC;
    fw_vcf_init(&g_vcf[0], "VCF", CSR);
    fw_vcf_init(&g_vcf[1], "VCF", CSR);
    set(&g_vcf[1].m, FW_VCF_P_DRIVE, 0.5f);
    fw_ladder_init(&g_lad, "LADDER", CSR, 3);
    fw_vca_init(&g_vca[0], "VCA", CSR);
    fw_vca_init(&g_vca[1], "VCA", CSR);
    set(&g_vca[0].m, FW_VCA_P_ANALOG, 0.0f);
    fw_mixer_init(&g_mix[0], "MIXER", CSR);
    fw_mixer_init(&g_mix[1], "MIXER", CSR);
    set(&g_mix[0].m, FW_MIX_P_ANALOG, 0.0f);
    FwModule* audio_in[] = {&g_vcf[0].m, &g_vcf[1].m, &g_lad.m, &g_vca[0].m, &g_vca[1].m};
    for (size_t i = 0; i < sizeof audio_in / sizeof *audio_in; ++i) audio_in[i]->in[0] = g_saw;
    for (int i = 0; i < 2; ++i) {
        set(&g_vca[i].m, FW_VCA_P_GAIN, 1.0f);
        for (int k = 0; k < 4; ++k) g_mix[i].m.in[k] = g_saw;
    }
    const Case cases[] = {
        {"VCO (nothing in sync / lin)", &g_vco[0].m},   {"VCO, hard sync patched", &g_vco[1].m},
        {"VCF, DRIVE 0", &g_vcf[0].m},                  {"VCF, DRIVE 0.5", &g_vcf[1].m},
        {"LADDER", &g_lad.m},                           {"VCA, ANALOG 0", &g_vca[0].m},
        {"VCA, ANALOG 0.15 (default)", &g_vca[1].m},    {"MIXER, ANALOG 0", &g_mix[0].m},
        {"MIXER, ANALOG 0.15 (default)", &g_mix[1].m},
    };
    printf("    CPU per module, %% of one core at 48 kHz (best of 3):        ECO     HIGH\n");
    int ok = 1;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        double pct[2];
        for (int q = 0; q < 2; ++q) {
            fw_quality_set(q ? FW_QUALITY_HIGH : FW_QUALITY_ECO);
            pct[q] = pct_of_core(cases[i].m);
        }
        printf("      %-34s %24.2f%% %7.2f%%\n", cases[i].name, pct[0], pct[1]);
        ok &= pct[0] < 25.0 && pct[1] < 25.0;
    }
    fw_quality_set(FW_QUALITY_HIGH);
    // A sanity bound only (late in a full run the laptop is hot and slower):
    // measure cold with `fernwire_tests cpu_per_module`.
    CHECK(ok);
}
