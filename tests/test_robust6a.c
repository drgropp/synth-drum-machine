// The 6a modules and paths stay finite and bounded whatever comes in:
// random knob settings, hostile inputs (silence, +/-50 V squares, loud
// noise, audio-rate CV, +/-1e6 V spikes), random patching, both qualities.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/ladder.h"
#include "dsp/mixer.h"
#include "dsp/quality.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"
#include "test.h"
#include "test_util.h"

#define RSR 48000

static uint32_t g_r = 12345u;
static float rnd(void) {
    g_r = g_r * 1664525u + 1013904223u;
    return (float)(g_r >> 8) / 16777216.0f;
}

static float g_in[8][FW_BLOCK];
static int g_kind[8];
static double g_ph[8];

static void fill(int k) {
    for (int i = 0; i < FW_BLOCK; ++i) {
        float v = 0.0f;
        switch (g_kind[k]) {
        case 0: v = 0.0f; break;
        case 1: v = (float)(10.0 * g_ph[k] - 5.0); break;            // saw +/-5 V
        case 2: v = g_ph[k] < 0.5 ? 50.0f : -50.0f; break;           // +/-50 V square
        case 3: v = (rnd() * 2.0f - 1.0f) * 20.0f; break;            // loud noise
        case 4: v = (float)(8.0 * sin(6.283185307 * g_ph[k])); break; // audio-rate CV
        case 5: v = rnd() < 0.01f ? (rnd() < 0.5f ? 1e6f : -1e6f) : 0.0f; break; // spikes
        }
        g_ph[k] += (40.0 + 3000.0 * k) / RSR;
        if (g_ph[k] >= 1.0) g_ph[k] -= 1.0;
        g_in[k][i] = v;
    }
}

static FwVco g_v;
static FwVcf g_f;
static FwLadder g_l;
static FwVca g_a;
static FwMixer g_x;

void test_6a_robustness(void) {
    FwModule* mods[5] = {&g_v.m, &g_f.m, &g_l.m, &g_a.m, &g_x.m};
    const char* names[5] = {"VCO", "VCF", "LADDER", "VCA", "MIXER"};
    int bad[5] = {0};
    float worst[5] = {0};
    for (int trial = 0; trial < 60; ++trial)
        for (int t = 0; t < 5; ++t) {
            fw_quality_set(rnd() < 0.5f ? FW_QUALITY_ECO : FW_QUALITY_HIGH);
            const uint32_t seed = 1u + (uint32_t)trial * 7u;
            switch (t) {
            case 0: fw_vco_init(&g_v, NULL, RSR, seed); break;
            case 1: fw_vcf_init(&g_f, NULL, RSR); fw_vcf_seed(&g_f, seed); break;
            case 2: fw_ladder_init(&g_l, NULL, RSR, seed); break;
            case 3: fw_vca_init(&g_a, NULL, RSR); fw_vca_seed(&g_a, seed); break;
            default: fw_mixer_init(&g_x, NULL, RSR); fw_mixer_seed(&g_x, seed); break;
            }
            FwModule* m = mods[t];
            for (int p = 0; p < m->cls->n_params; ++p) {
                fw_param_set_norm(&m->params[p], rnd());
                fw_param_snap(&m->params[p]);
            }
            for (int i = 0; i < m->cls->n_in && i < 8; ++i) {
                g_kind[i] = (int)(rnd() * 6.0f) % 6;
                m->in[i] = g_in[i];
                if (rnd() < 0.7f) m->patched |= 1u << i;
            }
            for (int b = 0; b < RSR / 4 / FW_BLOCK; ++b) {
                for (int i = 0; i < m->cls->n_in && i < 8; ++i) fill(i);
                if (b % 50 == 25) // move a knob mid-way (DRIVE / ANALOG on and off ...)
                    fw_param_set_norm(&m->params[(int)(rnd() * m->cls->n_params) % m->cls->n_params], rnd());
                fw_module_process(m, FW_BLOCK);
                for (int o = 0; o < m->cls->n_out; ++o)
                    for (int i = 0; i < FW_BLOCK; ++i) {
                        const float y = m->out[o][i];
                        if (!isfinite(y)) ++bad[t];
                        else worst[t] = fmaxf(worst[t], fabsf(y));
                    }
            }
        }
    fw_quality_set(FW_QUALITY_HIGH);
    printf("    6a robustness (60 random setups each, hostile inputs): peaks VCO %.1f, VCF %.3g, LADDER %.1f, "
           "VCA %.3g, MIXER %.3g V; non-finite samples %d %d %d %d %d\n",
           worst[0], worst[1], worst[2], worst[3], worst[4], bad[0], bad[1], bad[2], bad[3], bad[4]);
    for (int t = 0; t < 5; ++t) {
        if (bad[t]) printf("    %s: non-finite output\n", names[t]);
        CHECK(bad[t] == 0);
    }
    // The VCO: +/-5 V with musical inputs (test_vco.c); +/-50 V on pitch or
    // noise into lin FM wraps it back and forth several times a sample, and
    // a band-limited train of edges that dense rings higher - but bounded.
    CHECK(worst[0] < 20.0f);
    CHECK(worst[2] < 20.0f); // the LADDER's output rails (12 V) and its decimator's ring
}
