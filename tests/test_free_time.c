// Milestone 9: FREE TIME (unquantized timing) and sequencer micro-timing.
// FREE TIME: offsets to the sample (NUDGE, FEEL, the lookahead and its
// clamp), the latency, DRIFT and JITTER ranges (and DRIFT being slow),
// VELOCITY's range, ghost notes (probability with the seeded hash, level,
// place), gate lengths kept, the poly lanes, RESEED and the patch
// reproducing the groove. DRUM SEQ and STEP SEQ: a nudged step late and
// early to the sample, surviving save / load. PADS FREE recording: the hit's
// real timing kept and played back. (test_null_9: older patches bit for bit.)

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/drum_seq.h"
#include "dsp/free_time.h"
#include "dsp/step_seq.h"
#include "engine/alloc.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "midi/pads.h"
#include "rack/edit.h"
#include "rack/pads.h"
#include "rack/steps.h"
#include "test.h"
#include "tu_engine.h"

#define SR 48000
#define MS (SR / 1000)
#define PERIOD 6000 // a 16th at 120 BPM
#define TRIG 96     // 2 ms

static void set_p(FwModule* m, int i, float v) {
    fw_param_set_value(&m->params[i], v);
    fw_param_snap(&m->params[i]);
}

// ---------------------------------------------------------------- FREE TIME rig

// Input lane 0 gets a trig (TRIG samples) at each of hits[]; outputs:
// the rising edges of out1 (and their vel1 level), up to max.
static int ft_run(FwFreeTime* f, const int64_t* hits, int n_hits, int64_t total, int64_t* edges, float* levels, int max,
                  int gate_len) {
    static float in[FW_BLOCK];
    fw_set_input(&f->m, FW_FT_IN(0), in);
    int n = 0, prev = 0, h = 0;
    for (int64_t t0 = 0; t0 < total; t0 += FW_BLOCK) {
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int64_t t = t0 + s;
            while (h < n_hits && t >= hits[h] + gate_len) ++h;
            in[s] = h < n_hits && t >= hits[h] && t < hits[h] + gate_len ? 10.0f : 0.0f;
        }
        fw_module_process(&f->m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int hi = f->m.out[FW_FT_OUT(0)][s] > 5.0f;
            if (hi && !prev && n < max) {
                edges[n] = t0 + s;
                if (levels) levels[n] = f->m.out[FW_FT_OUT_VEL(0)][s];
                ++n;
            }
            prev = hi;
        }
    }
    return n;
}

static int64_t g_hits[4096], g_edges[8192];
static float g_lv[8192];

static int grid_hits(int n, int64_t step) {
    for (int i = 0; i < n; ++i) g_hits[i] = 1000 + (int64_t)i * step;
    return n;
}

void test_free_time_offsets(void) {
    static FwFreeTime f;
    // Nothing turned (LOOKAHEAD 0 by default): every hit on its own sample, no latency.
    fw_free_time_init(&f, NULL, (float)SR, 1);
    CHECK(fw_param_target_value(&f.m.params[FW_FT_P_LOOKAHEAD]) == 0.0f);
    int nh = grid_hits(16, PERIOD);
    int ne = ft_run(&f, g_hits, nh, 16 * PERIOD + 4000, g_edges, NULL, 8192, TRIG);
    int ok = ne == nh;
    for (int i = 0; ok && i < nh; ++i) ok = g_edges[i] == g_hits[i];
    CHECK(ok);
    CHECK(fw_free_time_latency_ms(&f) == 0.0f && !fw_free_time_early_clipped(&f) && fw_free_time_clipped_hits(&f) == 0);
    // NUDGE +7 ms, then -13 ms; FEEL adds to it; LOOKAHEAD 40 ms.
    static const struct {
        float nudge, feel, look;
        int64_t want; // samples after the hit came in
    } k_cases[] = {
        {7.0f, 0.0f, 20.0f, 27 * MS}, {-13.0f, 0.0f, 20.0f, 7 * MS},   {0.0f, 5.0f, 20.0f, 25 * MS},
        {-10.0f, -5.0f, 40.0f, 25 * MS}, {-30.0f, 0.0f, 20.0f, 0},     // held at -LOOKAHEAD: no latency left
        {12.5f, 0.0f, 0.0f, 600},        {0.0f, 0.0f, 100.0f, 100 * MS},
    };
    int worst = 0;
    for (size_t c = 0; c < sizeof k_cases / sizeof k_cases[0]; ++c) {
        fw_free_time_init(&f, NULL, (float)SR, 1);
        set_p(&f.m, FW_FT_P_NUDGE(0), k_cases[c].nudge);
        set_p(&f.m, FW_FT_P_FEEL, k_cases[c].feel);
        set_p(&f.m, FW_FT_P_LOOKAHEAD, k_cases[c].look);
        ne = ft_run(&f, g_hits, nh, 16 * PERIOD + 8000, g_edges, NULL, 8192, TRIG);
        int bad = ne != nh;
        for (int i = 0; i < ne && i < nh; ++i) {
            const int64_t d = g_edges[i] - g_hits[i] - k_cases[c].want;
            bad |= d != 0;
            if (d > worst || -d > worst) worst = (int)(d < 0 ? -d : d);
        }
        CHECK(!bad);
        CHECK_NEAR(fw_free_time_latency_ms(&f), k_cases[c].look, 1e-3);
    }
    printf("    NUDGE / FEEL / LOOKAHEAD over 7 settings x 16 hits: worst error %d samples (held at -LOOKAHEAD when earlier)\n",
           worst);
    // A gate keeps its length; another lane is untouched by lane 1's knobs.
    fw_free_time_init(&f, NULL, (float)SR, 1);
    set_p(&f.m, FW_FT_P_NUDGE(0), 3.0f);
    static float in[FW_BLOCK];
    fw_set_input(&f.m, FW_FT_IN(0), in);
    fw_set_input(&f.m, FW_FT_IN(1), in);
    int64_t rise = -1, fall = -1, rise2 = -1;
    for (int64_t t0 = 0; t0 < 12000; t0 += FW_BLOCK) {
        for (int s = 0; s < FW_BLOCK; ++s) in[s] = t0 + s >= 1000 && t0 + s < 4000 ? 10.0f : 0.0f;
        fw_module_process(&f.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int64_t t = t0 + s;
            if (rise < 0 && f.m.out[0][s] > 5.0f) rise = t;
            if (rise >= 0 && fall < 0 && f.m.out[0][s] < 5.0f) fall = t;
            if (rise2 < 0 && f.m.out[1][s] > 5.0f) rise2 = t;
        }
    }
    CHECK(rise == 1000 + 3 * MS && fall - rise == 3000 && rise2 == 1000);
}

void test_free_time_drift_jitter(void) {
    static FwFreeTime f;
    const int nh = grid_hits(1500, PERIOD); // ~3 minutes of 16ths
    // JITTER 10 ms: within +/-10 ms, using the range, different hit to hit.
    fw_free_time_init(&f, NULL, (float)SR, 7);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 50.0f);
    set_p(&f.m, FW_FT_P_JITTER(0), 10.0f);
    int ne = ft_run(&f, g_hits, nh, (int64_t)nh * PERIOD + 20000, g_edges, NULL, 8192, TRIG);
    CHECK(ne == nh);
    double lo = 1e9, hi = -1e9, sum = 0, sum2 = 0, step_avg = 0;
    for (int i = 0; i < ne; ++i) {
        const double o = (double)(g_edges[i] - g_hits[i] - 50 * MS) / MS;
        lo = fmin(lo, o), hi = fmax(hi, o), sum += o, sum2 += o * o;
        if (i) step_avg += fabs(o - (double)(g_edges[i - 1] - g_hits[i - 1] - 50 * MS) / MS);
    }
    double mean = sum / ne, sd = sqrt(sum2 / ne - mean * mean);
    printf("    JITTER 10 ms: offsets %.2f .. %+.2f ms, mean %+.2f, sd %.2f (uniform: 5.77); hit to hit %.2f ms\n", lo, hi, mean,
           sd, step_avg / (ne - 1));
    CHECK(lo >= -10.02 && hi <= 10.02 && lo < -9.0 && hi > 9.0 && fabs(mean) < 0.6 && fabs(sd - 5.77) < 0.5);
    CHECK(step_avg / (ne - 1) > 4.0); // a new random amount every hit
    // DRIFT 20 ms: within +/-20 ms, wandering slowly (small steps hit to hit, big swings over seconds).
    fw_free_time_init(&f, NULL, (float)SR, 7);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 50.0f);
    set_p(&f.m, FW_FT_P_DRIFT(0), 20.0f);
    ne = ft_run(&f, g_hits, nh, (int64_t)nh * PERIOD + 20000, g_edges, NULL, 8192, TRIG);
    lo = 1e9, hi = -1e9, step_avg = 0;
    double step_max = 0;
    for (int i = 0; i < ne; ++i) {
        const double o = (double)(g_edges[i] - g_hits[i] - 50 * MS) / MS;
        lo = fmin(lo, o), hi = fmax(hi, o);
        if (i) {
            const double d = fabs(o - (double)(g_edges[i - 1] - g_hits[i - 1] - 50 * MS) / MS);
            step_avg += d, step_max = fmax(step_max, d);
        }
    }
    printf("    DRIFT 20 ms: offsets %.2f .. %+.2f ms; hit to hit %.3f ms average, %.3f worst (slow wander)\n", lo, hi,
           step_avg / (ne - 1), step_max);
    CHECK(ne == nh && lo >= -20.02 && hi <= 20.02 && hi - lo > 25.0);
    CHECK(step_max < 4.0 && step_avg / (ne - 1) < 1.5); // (JITTER: ~6.7 ms hit to hit)
    // VELOCITY 100%: levels within +/-50% of the acc (8 V unpatched), spread.
    fw_free_time_init(&f, NULL, (float)SR, 7);
    set_p(&f.m, FW_FT_P_VELOCITY, 1.0f);
    ne = ft_run(&f, g_hits, 400, 400 * PERIOD + 8000, g_edges, g_lv, 8192, TRIG);
    float vlo = 99, vhi = -1;
    for (int i = 0; i < ne; ++i) vlo = fminf(vlo, g_lv[i]), vhi = fmaxf(vhi, g_lv[i]);
    printf("    VELOCITY 100%%: levels %.2f .. %.2f V around 8 V\n", vlo, vhi);
    CHECK(ne == 400 && vlo >= 3.99f && vhi <= 10.0f && vlo < 4.5f && vhi > 9.5f);
    // VELOCITY 0: exactly the acc.
    fw_free_time_init(&f, NULL, (float)SR, 7);
    ne = ft_run(&f, g_hits, 50, 50 * PERIOD + 8000, g_edges, g_lv, 8192, TRIG);
    int same = ne == 50;
    for (int i = 0; i < ne; ++i) same &= g_lv[i] == FW_FT_ACC_NORMAL_V;
    CHECK(same);
}

void test_free_time_ghosts(void) {
    static FwFreeTime f;
    const int nh = grid_hits(2000, PERIOD);
    // GHOST 30%: how many ghosts, against the seeded hash the module uses.
    fw_free_time_init(&f, NULL, (float)SR, 11);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 20.0f); // (room for ghosts before)
    set_p(&f.m, FW_FT_P_GHOST, 0.3f);
    set_p(&f.m, FW_FT_P_GHOST_SIDE, FW_FT_SIDE_AFTER);
    set_p(&f.m, FW_FT_P_GHOST_AT, 60.0f);
    set_p(&f.m, FW_FT_P_GHOST_LVL, 0.25f);
    const int ne = ft_run(&f, g_hits, nh, (int64_t)nh * PERIOD + 20000, g_edges, g_lv, 8192, TRIG);
    int expect = 0;
    const uint32_t seed = fw_free_time_seed(&f);
    for (int i = 0; i < nh; ++i) expect += 0.5f * (fw_free_time_rand(seed, 0, (uint32_t)i, 2) + 1.0f) < 0.3f;
    int ghosts = 0, placed = 1, quiet = 1, h = 0;
    for (int i = 0; i < ne; ++i) {
        const int is_main = h < nh && g_edges[i] == g_hits[h] + 20 * MS;
        if (is_main) {
            ++h;
            continue;
        }
        ++ghosts;
        placed &= h > 0 && g_edges[i] == g_hits[h - 1] + 20 * MS + 60 * MS; // 60 ms after its hit
        quiet &= fabsf(g_lv[i] - 0.25f * FW_FT_ACC_NORMAL_V) < 1e-5f;
    }
    printf("    GHOST 30%%: %d ghosts after %d hits (%.1f%%; the seeded hash says %d), 60 ms after, at 25%% level\n", ghosts,
           nh, 100.0 * ghosts / nh, expect);
    CHECK(h == nh && ghosts == expect && fabs((double)ghosts / nh - 0.3) < 0.03 && placed && quiet);
    // The same seed: the same ghosts, every run. Before: GHOST AT before the hit (within the lookahead).
    fw_free_time_init(&f, NULL, (float)SR, 11);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 20.0f); // (room for ghosts before)
    set_p(&f.m, FW_FT_P_GHOST, 0.3f);
    set_p(&f.m, FW_FT_P_GHOST_AT, 15.0f);
    const int ne2 = ft_run(&f, g_hits, 300, 300 * PERIOD + 20000, g_edges, g_lv, 8192, TRIG);
    int before = 0, ok = 1;
    h = 0;
    for (int i = 0; i < ne2; ++i) {
        if (h < 300 && g_edges[i] == g_hits[h] + 20 * MS) {
            ++h;
            continue;
        }
        ++before;
        ok &= h < 300 && g_edges[i] == g_hits[h] + 5 * MS; // 15 ms before the hit, 20 ms of lookahead
    }
    int expect2 = 0;
    for (int i = 0; i < 300; ++i) expect2 += 0.5f * (fw_free_time_rand(seed, 0, (uint32_t)i, 2) + 1.0f) < 0.3f;
    CHECK(ok && before == expect2);
}

void test_free_time_poly_and_reset(void) {
    // A poly cable in in1: lanes 1-4 from its channels; lane 3 has its own nudge.
    static FwFreeTime f;
    fw_free_time_init(&f, NULL, (float)SR, 3);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 20.0f);
    set_p(&f.m, FW_FT_P_NUDGE(2), 5.0f);
    static float base[FW_BLOCK], poly[FW_MAX_CHANNELS - 1][FW_BLOCK];
    f.m.in[FW_FT_IN(0)] = base;
    f.m.patched |= 1u << FW_FT_IN(0);
    f.m.in_ch[FW_FT_IN(0)] = 4;
    f.m.in_poly[FW_FT_IN(0)] = &poly[0][0];
    int64_t first[FW_FT_LANES];
    for (int k = 0; k < FW_FT_LANES; ++k) first[k] = -1;
    for (int64_t t0 = 0; t0 < 4096; t0 += FW_BLOCK) {
        for (int s = 0; s < FW_BLOCK; ++s) {
            const float v = t0 + s >= 500 && t0 + s < 600 ? 10.0f : 0.0f;
            base[s] = v;
            for (int c = 0; c < 3; ++c) poly[c][s] = v;
        }
        fw_module_process(&f.m, FW_BLOCK);
        for (int k = 0; k < FW_FT_LANES; ++k)
            for (int s = 0; s < FW_BLOCK; ++s)
                if (first[k] < 0 && fw_out_c(&f.m, FW_FT_OUT_POLY, k)[s] > 5.0f) first[k] = t0 + s;
    }
    CHECK(first[0] == 500 + 20 * MS && first[1] == 500 + 20 * MS && first[2] == 500 + 25 * MS && first[3] == 500 + 20 * MS);
    CHECK(first[4] < 0 && fw_out_channels(&f.m, FW_FT_OUT_POLY) == FW_FT_LANES);
    // reset: the groove starts again (the same jitter for the same hits after it).
    fw_free_time_init(&f, NULL, (float)SR, 5);
    set_p(&f.m, FW_FT_P_JITTER(0), 15.0f);
    set_p(&f.m, FW_FT_P_DRIFT(0), 10.0f);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 40.0f);
    static float in[FW_BLOCK], rst[FW_BLOCK];
    fw_set_input(&f.m, FW_FT_IN(0), in);
    fw_set_input(&f.m, FW_FT_IN_RESET, rst);
    int64_t off[2][16];
    for (int pass = 0; pass < 2; ++pass) {
        const int64_t start = 200000 * pass;
        int n = 0, prev = 0, h = 0;
        for (int64_t t0 = start; t0 < start + 120000; t0 += FW_BLOCK) {
            for (int s = 0; s < FW_BLOCK; ++s) {
                const int64_t t = t0 + s - start;
                in[s] = t >= 1000 + h * PERIOD && t < 1000 + h * PERIOD + TRIG && h < 16 ? 10.0f : 0.0f;
                rst[s] = t < 50 ? 10.0f : 0.0f;
                if (t == 1000 + h * PERIOD + TRIG) ++h;
            }
            fw_module_process(&f.m, FW_BLOCK);
            for (int s = 0; s < FW_BLOCK; ++s) {
                const int hi = f.m.out[0][s] > 5.0f;
                if (hi && !prev && n < 16) off[pass][n] = (t0 + s - start) - (1000 + (int64_t)n * PERIOD), ++n;
                prev = hi;
            }
        }
        CHECK(n == 16);
    }
    CHECK(memcmp(off[0], off[1], sizeof off[0]) == 0);
    int differ = 0;
    for (int i = 1; i < 16; ++i) differ |= off[0][i] != off[0][0];
    CHECK(differ); // (it does move them)
}

void test_free_time_early_clipped(void) {
    static FwFreeTime f;
    const int nh = grid_hits(16, PERIOD);
    // LOOKAHEAD 0 (the default) and NUDGE -5 ms: every hit wants to be early, none can: clipped
    // (played on its own sample), EARLY CLIPPED lit, one count a hit.
    fw_free_time_init(&f, NULL, (float)SR, 1);
    set_p(&f.m, FW_FT_P_NUDGE(0), -5.0f);
    int ne = ft_run(&f, g_hits, nh, 16 * PERIOD + 4000, g_edges, NULL, 8192, TRIG);
    int ok = ne == nh;
    for (int i = 0; ok && i < nh; ++i) ok = g_edges[i] == g_hits[i];
    CHECK(ok && fw_free_time_clipped_hits(&f) == (unsigned)nh && fw_free_time_early_clipped(&f));
    // ... it goes out FW_FT_CLIP_HOLD_S after the last clipped hit.
    static float zero[FW_BLOCK];
    fw_set_input(&f.m, FW_FT_IN(0), zero);
    int64_t lit_for = 0;
    const int64_t last_hit = g_hits[nh - 1], ran = 16 * PERIOD + 4096;
    for (int64_t t = ran; t < ran + 2 * SR; t += FW_BLOCK) {
        fw_module_process(&f.m, FW_BLOCK);
        if (fw_free_time_early_clipped(&f)) lit_for = t + FW_BLOCK - last_hit;
    }
    printf("    LOOKAHEAD 0, NUDGE -5 ms: %u of %d hits clipped (played on time), EARLY CLIPPED lit until %.2f s after the last\n",
           fw_free_time_clipped_hits(&f), nh, (double)lit_for / SR);
    CHECK(!fw_free_time_early_clipped(&f) && fabs((double)lit_for / SR - FW_FT_CLIP_HOLD_S) < 0.01);
    // LOOKAHEAD 10 ms covers it: 5 ms early relative to the 10 ms latency, nothing clipped.
    fw_free_time_init(&f, NULL, (float)SR, 1);
    set_p(&f.m, FW_FT_P_NUDGE(0), -5.0f);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 10.0f);
    ne = ft_run(&f, g_hits, nh, 16 * PERIOD + 4000, g_edges, NULL, 8192, TRIG);
    ok = ne == nh;
    for (int i = 0; ok && i < nh; ++i) ok = g_edges[i] == g_hits[i] + 5 * MS;
    CHECK(ok && fw_free_time_clipped_hits(&f) == 0 && !fw_free_time_early_clipped(&f));
    // Only late (NUDGE + FEEL laid back) at LOOKAHEAD 0: never clipped, no latency added.
    fw_free_time_init(&f, NULL, (float)SR, 1);
    set_p(&f.m, FW_FT_P_NUDGE(0), 5.0f);
    set_p(&f.m, FW_FT_P_FEEL, 3.0f);
    set_p(&f.m, FW_FT_P_DRIFT(0), 0.0f);
    ne = ft_run(&f, g_hits, nh, 16 * PERIOD + 4000, g_edges, NULL, 8192, TRIG);
    ok = ne == nh;
    for (int i = 0; ok && i < nh; ++i) ok = g_edges[i] == g_hits[i] + 8 * MS;
    CHECK(ok && fw_free_time_clipped_hits(&f) == 0 && !fw_free_time_early_clipped(&f));
    // JITTER 10 ms at LOOKAHEAD 5 ms: exactly the hits whose jitter is earlier than -5 ms are clipped.
    fw_free_time_init(&f, NULL, (float)SR, 9);
    set_p(&f.m, FW_FT_P_JITTER(0), 10.0f);
    set_p(&f.m, FW_FT_P_LOOKAHEAD, 5.0f);
    const int many = grid_hits(400, PERIOD);
    ne = ft_run(&f, g_hits, many, (int64_t)many * PERIOD + 4000, g_edges, NULL, 8192, TRIG);
    unsigned want = 0;
    for (int i = 0; i < many; ++i)
        want += llround(10.0 * fw_free_time_rand(fw_free_time_seed(&f), 0, (uint32_t)i, 0) * MS) < -5 * MS;
    int never_early = 1;
    for (int i = 0; i < ne && i < many; ++i) never_early &= g_edges[i] >= g_hits[i];
    printf("    JITTER 10 ms, LOOKAHEAD 5 ms: %u of %d hits clipped (the seeded hash says %u), none before the hit came in\n",
           fw_free_time_clipped_hits(&f), many, want);
    CHECK(ne == many && fw_free_time_clipped_hits(&f) == want && want > 50 && want < 150 && never_early);
    // Patches: a saved LOOKAHEAD is kept; one without the line gets the new default, 0; saving writes it.
    static FwEngine e;
    char text[512];
    for (int pass = 0; pass < 2; ++pass) {
        tu_engine_empty(&e, SR);
        snprintf(text, sizeof text, "fernwire-patch %d\nmodule 1 \"FREE TIME\" 0 0 \"FEEL\"\n%s", FW_PATCH_VERSION,
                 pass == 0 ? "param 1 LOOKAHEAD 20\n" : "");
        CHECK(fw_patch_load_text(&e, text, NULL) == 0);
        FwModule* m = tu_mod(&e, "FEEL");
        CHECK(m && fw_param_target_value(&m->params[FW_FT_P_LOOKAHEAD]) == (pass == 0 ? 20.0f : 0.0f));
        char* saved = fw_patch_save_text(&e);
        CHECK(saved && strstr(saved, pass == 0 ? "\"LOOKAHEAD\" 20" : "\"LOOKAHEAD\" 0"));
        fw_free(saved);
    }
    fw_engine_free(&e);
}

// ---------------------------------------------------------------- the patch: RESEED, reproduce

static const char* const k_groove =
    "fernwire-patch 3\n"
    "module 1 CLOCK 0 0 \"CLOCK\"\n"
    "module 2 \"DRUM SEQ\" 8 0 \"DRUMS\"\n"
    "module 3 \"FREE TIME\" 34 0 \"FEEL\"\n"
    "module 4 KICK 0 1 \"KICK\"\n"
    "module 5 OUTPUT 20 1 \"OUT\"\n"
    "param 1 RUN 1\nparam 1 BPM 120\n"
    "param 3 \"JITTER 1\" 12\nparam 3 \"DRIFT 1\" 8\nparam 3 VELOCITY 0.8\nparam 3 GHOST 0.4\nparam 3 LOOKAHEAD 30\n"
    "data 2 0 00005555\n"
    "cable 1 16th 2 clock\ncable 1 reset 2 reset\ncable 1 reset 3 reset\n"
    "cable 2 trig1 3 in1\ncable 2 acc1 3 acc1\ncable 3 out1 4 trig\ncable 3 vel1 4 accent\ncable 4 out 5 l\n";

static uint64_t render_hash(FwEngine* e, int frames) {
    static float st[2 * 256];
    uint64_t h = 1469598103934665603ull;
    for (int done = 0; done < frames; done += 256) {
        fw_engine_render(e, st, 256);
        const unsigned char* p = (const unsigned char*)st;
        for (size_t i = 0; i < sizeof st; ++i) h = (h ^ p[i]) * 1099511628211ull;
    }
    return h;
}

static uint64_t load_and_hash(FwEngine* e, const char* text) {
    tu_engine_empty(e, SR);
    CHECK(fw_patch_load_text(e, text, NULL) == 0);
    tu_adopt(e);
    return render_hash(e, SR * 3);
}

void test_free_time_reseed_and_patch(void) {
    static FwEngine e;
    const uint64_t a = load_and_hash(&e, k_groove), a2 = load_and_hash(&e, k_groove);
    CHECK(a == a2); // the same groove every playback
    // RESEED (a new groove word, as the panel button writes): a different groove.
    FwModule* ft = tu_mod(&e, "FEEL");
    CHECK(ft && ft->cls == &fw_free_time_class);
    uint32_t seed_before = 0, seed_after = 0;
    char* saved = NULL;
    if (ft) {
        seed_before = fw_free_time_seed((FwFreeTime*)ft);
        fw_data_set(ft, 0, 0x1234ABCDu);
        seed_after = fw_free_time_seed((FwFreeTime*)ft);
        saved = fw_patch_save_text(&e);
    }
    CHECK(saved != NULL && seed_after != seed_before);
    if (!saved) return;
    CHECK(strstr(saved, "1234ABCD") != NULL); // the groove word is in the patch
    const uint64_t b = load_and_hash(&e, saved), b2 = load_and_hash(&e, saved);
    printf("    groove hash %016llx, after RESEED %016llx; reloaded from the saved patch: %s\n", (unsigned long long)a,
           (unsigned long long)b, b == b2 ? "the same" : "DIFFERENT");
    CHECK(b != a && b == b2);
    // The groove differs hit by hit, not just in level: the jitter of hit 0..7 under the two seeds.
    int moved = 0;
    for (int i = 0; i < 8; ++i)
        moved += fw_free_time_rand(seed_before, 0, (uint32_t)i, 0) != fw_free_time_rand(seed_after, 0, (uint32_t)i, 0);
    CHECK(moved == 8);
    fw_free(saved);
    fw_engine_free(&e);
}

// ---------------------------------------------------------------- sequencer micro-timing

static float g_clk[FW_BLOCK], g_rst[FW_BLOCK];

static void clock_block(int64_t t0, int steps) {
    for (int s = 0; s < FW_BLOCK; ++s) {
        const int64_t t = t0 + s - 1000; // first edge at 1000
        g_clk[s] = t >= 0 && t < (int64_t)steps * PERIOD && t % PERIOD < TRIG ? 10.0f : 0.0f;
        g_rst[s] = t >= 0 && t < TRIG ? 10.0f : 0.0f;
    }
}
static int64_t edge_of(int step) { return 1000 + (int64_t)step * PERIOD; }

void test_seq_micro_timing(void) {
    // DRUM SEQ: track 1 every step; step 2 a quarter step late, step 5 a quarter early,
    // step 9 an eighth early on top of 60% swing; track 2 step 3 the most late (+127).
    static FwDrumSeq d;
    fw_drum_seq_init(&d, NULL, (float)SR, 1);
    fw_data_set(&d.m, 0 * FW_DSEQ_TRACKS + 0, 0xFFFFu);
    fw_data_set(&d.m, 0 * FW_DSEQ_TRACKS + 1, 1u << 3);
    const struct {
        int track, step, u;
    } nud[] = {{0, 2, 64}, {0, 5, -64}, {0, 9, -32}, {1, 3, 127}};
    for (size_t i = 0; i < sizeof nud / sizeof nud[0]; ++i) {
        const int ni = fw_dseq_nudge_index(0, nud[i].track, nud[i].step);
        fw_data_set(&d.m, ni, fw_dseq_nudge_put(fw_data_get(&d.m, ni), nud[i].step, nud[i].u));
    }
    CHECK(fw_drum_seq_nudge(&d.m, 0, 0, 5) == -64 && fw_drum_seq_nudge(&d.m, 0, 1, 3) == 127 &&
          fw_drum_seq_nudge(&d.m, 0, 0, 4) == 0);
    set_p(&d.m, FW_DSEQ_P_SWING, 0.6f);
    fw_set_input(&d.m, FW_DSEQ_IN_CLOCK, g_clk);
    fw_set_input(&d.m, FW_DSEQ_IN_RESET, g_rst);
    int64_t t1[64], t2[8];
    int n1 = 0, n2 = 0, p1 = 0, p2 = 0;
    for (int64_t t0 = 0; t0 < 1000 + 16 * PERIOD; t0 += FW_BLOCK) {
        clock_block(t0, 16);
        fw_module_process(&d.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int a = d.m.out[FW_DSEQ_OUT_TRIG(0)][s] > 5.0f, b = d.m.out[FW_DSEQ_OUT_TRIG(1)][s] > 5.0f;
            if (a && !p1 && n1 < 64) t1[n1++] = t0 + s;
            if (b && !p2 && n2 < 8) t2[n2++] = t0 + s;
            p1 = a, p2 = b;
        }
    }
    const int64_t swing = (int64_t)lround(0.1 * 2.0 * PERIOD); // 60%: odd steps 1200 late
    int ok = n1 == 16, worst = 0;
    for (int i = 0; ok && i < 16; ++i) {
        int64_t want = edge_of(i) + (i % 2 ? swing : 0);
        if (i == 2) want += PERIOD / 4;
        if (i == 5) want -= PERIOD / 4;
        if (i == 9) want -= PERIOD / 8;
        const int64_t err = t1[i] - want;
        if (err) ok = 0, worst = (int)err;
    }
    printf("    DRUM SEQ micro-timing: 16 steps (late +1/4, early -1/4, early -1/8 on a swung step): %s (error %d samples); "
           "+127 = %lld samples late\n",
           ok ? "every step to the sample" : "OFF", worst, (long long)(n2 ? t2[0] - edge_of(3) - swing : -1));
    CHECK(ok);
    CHECK(n2 == 1 && t2[0] == edge_of(3) + swing + fw_seq_nudge_samples(127, PERIOD));
    // STEP SEQ: step 3 an eighth late, step 6 a quarter early: the gate (and trig) move, the pitch with them.
    static FwStepSeq q;
    fw_step_seq_init(&q, NULL, (float)SR, 1);
    for (int i = 0; i < 16; ++i) fw_data_set(&q.m, i, fw_step_make(i, 1, 0, 0, 1, 100));
    fw_data_set(&q.m, 3, fw_step_with_nudge(fw_data_get(&q.m, 3), 32));
    fw_data_set(&q.m, 6, fw_step_with_nudge(fw_data_get(&q.m, 6), -64));
    CHECK(fw_step_nudge(fw_data_get(&q.m, 3)) == 32 && fw_step_nudge(fw_data_get(&q.m, 6)) == -64 &&
          fw_step_pitch(fw_data_get(&q.m, 6)) == 6 && fw_step_gate(fw_data_get(&q.m, 6)));
    fw_set_input(&q.m, FW_SSEQ_IN_CLOCK, g_clk);
    fw_set_input(&q.m, FW_SSEQ_IN_RESET, g_rst);
    int64_t tg[32];
    float pv[32];
    int ng = 0, pg = 0;
    for (int64_t t0 = 0; t0 < 1000 + 12 * PERIOD; t0 += FW_BLOCK) {
        clock_block(t0, 12);
        fw_module_process(&q.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int g = q.m.out[FW_SSEQ_OUT_TRIG][s] > 5.0f;
            if (g && !pg && ng < 32) tg[ng] = t0 + s, pv[ng] = q.m.out[FW_SSEQ_OUT_PITCH][s], ++ng;
            pg = g;
        }
    }
    int sok = ng == 12;
    for (int i = 0; sok && i < 12; ++i) {
        const int64_t want = edge_of(i) + (i == 3 ? PERIOD / 8 : i == 6 ? -PERIOD / 4 : 0);
        sok = tg[i] == want && fabsf(pv[i] - (float)i / 12.0f) < 1e-6f;
    }
    printf("    STEP SEQ micro-timing: step 4 an eighth late, step 7 a quarter early (with its pitch): %s\n",
           sok ? "to the sample" : "OFF");
    CHECK(sok);
}

void test_seq_micro_timing_patch(void) {
    // Survives save / load, and edits keep it (a pitch drag, an accent from the menu).
    static FwEngine e;
    tu_engine_default(&e, SR);
    FwNode* dn = fw_graph_find_type(&e.graph, "DRUM SEQ");
    FwNode* sn = fw_graph_find_type(&e.graph, "STEP SEQ");
    CHECK(dn && sn);
    if (!dn || !sn) return;
    static RkEdit ed;
    rk_edit_init(&ed, &e.graph, &e.router.learn);
    RkMenuItem items[RK_MENU_MAX];
    // DRUM SEQ track 3 step 5: Nudge late twice, early once = +8; STEP SEQ step 2: early x3 = -24.
    int n = rk_grid_menu(dn->m, FW_GRID_DRUM_SEQ, 2, 4, items, RK_MENU_MAX);
    int late = -1, early = -1;
    for (int i = 0; i < n; ++i) {
        if (items[i].action == RK_ACT_NUDGE && items[i].value > 0) late = i;
        if (items[i].action == RK_ACT_NUDGE && items[i].value < 0) early = i;
    }
    CHECK(late >= 0 && early >= 0);
    if (late < 0 || early < 0) return;
    rk_grid_menu_apply(&ed, dn->id, FW_GRID_DRUM_SEQ, 2, 4, &items[late]);
    rk_grid_menu_apply(&ed, dn->id, FW_GRID_DRUM_SEQ, 2, 4, &items[late]);
    rk_grid_menu_apply(&ed, dn->id, FW_GRID_DRUM_SEQ, 2, 4, &items[early]);
    const int pat = rk_seq_pattern(dn->m);
    CHECK(fw_drum_seq_nudge(dn->m, pat, 2, 4) == RK_NUDGE_STEP && rk_grid_cell_view(dn->m, FW_GRID_DRUM_SEQ, 2, 4).nudge == RK_NUDGE_STEP);
    n = rk_grid_menu(sn->m, FW_GRID_STEP_SEQ, 1, 1, items, RK_MENU_MAX);
    for (int i = 0; i < n; ++i)
        if (items[i].action == RK_ACT_NUDGE && items[i].value < 0)
            for (int k = 0; k < 3; ++k) rk_grid_menu_apply(&ed, sn->id, FW_GRID_STEP_SEQ, 1, 1, &items[i]);
    const int si = rk_seq_pattern(sn->m) * FW_SEQ_STEPS + 1;
    CHECK(fw_step_nudge(fw_data_get(sn->m, si)) == -3 * RK_NUDGE_STEP);
    // Other edits of the step keep the nudge.
    for (int i = 0; i < n; ++i)
        if (items[i].action == RK_ACT_ACCENT) rk_grid_menu_apply(&ed, sn->id, FW_GRID_STEP_SEQ, 1, 1, &items[i]);
    CHECK(fw_step_accent(fw_data_get(sn->m, si)) && fw_step_nudge(fw_data_get(sn->m, si)) == -3 * RK_NUDGE_STEP);
    // Undo: one step each.
    const char* what;
    CHECK(rk_edit_undo(&ed, &what) == 0 && !fw_step_accent(fw_data_get(sn->m, si)));
    CHECK(rk_edit_redo(&ed, &what) == 0);
    // Save, load into a fresh engine: the same words.
    char* text = fw_patch_save_text(&e);
    CHECK(text != NULL);
    if (!text) return;
    static FwEngine e2;
    tu_engine_empty(&e2, SR);
    CHECK(fw_patch_load_text(&e2, text, NULL) == 0);
    FwNode* dn2 = fw_graph_find_type(&e2.graph, "DRUM SEQ");
    FwNode* sn2 = fw_graph_find_type(&e2.graph, "STEP SEQ");
    CHECK(dn2 && sn2);
    if (dn2 && sn2) {
        int same = 1;
        for (int i = 0; i < FW_DSEQ_WORDS; ++i) same &= fw_data_get(dn2->m, i) == fw_data_get(dn->m, i);
        for (int i = 0; i < FW_SSEQ_WORDS; ++i) same &= fw_data_get(sn2->m, i) == fw_data_get(sn->m, i);
        CHECK(same && fw_drum_seq_nudge(dn2->m, pat, 2, 4) == RK_NUDGE_STEP &&
              fw_step_nudge(fw_data_get(sn2->m, si)) == -3 * RK_NUDGE_STEP);
    }
    // Clear track takes its micro-timing too.
    n = rk_grid_menu(dn->m, FW_GRID_DRUM_SEQ, 2, 4, items, RK_MENU_MAX);
    for (int i = 0; i < n; ++i)
        if (items[i].action == RK_ACT_CLEAR) rk_grid_menu_apply(&ed, dn->id, FW_GRID_DRUM_SEQ, 2, 4, &items[i]);
    CHECK(fw_drum_seq_nudge(dn->m, pat, 2, 4) == 0);
    fw_free(text);
    rk_edit_free(&ed);
    fw_engine_free(&e);
    fw_engine_free(&e2);
}

// ---------------------------------------------------------------- PADS FREE recording

void test_pads_free_record(void) {
    static FwEngine e;
    static float st[FW_BLOCK * 2];
    tu_engine_default(&e, SR);
    FwGraph* g = &e.graph;
    const int pid = fw_graph_add(g, "PADS", NULL, 0, 2, 0, 0);
    const int clock = tu_id(&e, "CLOCK");
    fw_graph_connect_named(g, clock, "16th", pid, "clock");
    fw_graph_connect_named(g, clock, "reset", pid, "reset");
    fw_engine_pump(&e);
    tu_adopt(&e);
    FwPads* p = (FwPads*)fw_graph_node(g, pid)->m;
    tu_set(&p->m, "RECORD", 1);
    tu_set(&p->m, "FREE", 1);
    FwDrumSeq* d = (FwDrumSeq*)tu_mod(&e, "DRUMS");
    tu_set(&d->m, "SWING", 0.5f);
    for (int pat = 0; pat < FW_SEQ_PATTERNS; ++pat) fw_data_set(&d->m, pat * FW_DSEQ_TRACKS + 1, 0u);
    tu_set(tu_mod(&e, "CLOCK"), "RUN", 1);
    static RkEdit ed;
    rk_edit_init(&ed, g, &e.router.learn);
    // Hits off the grid: 0.30 into step 4 (late), 0.85 into step 9 (= 0.15 early for step 10).
    const double want_at[2] = {4.30, 9.85};
    int steps_rec[2], nudges[2], ok = 1;
    double pos_rec[2];
    for (int h = 0; h < 2; ++h) {
        const int64_t step = (int64_t)floor(want_at[h]);
        const double frac = want_at[h] - (double)step;
        for (int i = 0; i < 20000; ++i) {
            const FwSeqTransport* t = &p->tr;
            if (t->bar_step == step && t->period > 0 && (double)(t->now - t->last_edge) >= frac * (double)t->period) break;
            fw_engine_render(&e, st, FW_BLOCK);
        }
        fw_pads_press(p, 1, 100);
        fw_engine_render(&e, st, FW_BLOCK);
        fw_pads_release(p, 1);
        FwPadsEvent ev;
        RkPadsRecorded rec = {0};
        int got = 0;
        while (fw_pads_next_event(p, &ev)) {
            pos_rec[h] = (double)ev.step + (double)ev.frac;
            got += rk_pads_record(&ed, pid, &ev, &rec);
        }
        ok &= got == 1;
        steps_rec[h] = rec.step;
        nudges[h] = rec.nudge;
    }
    const int pat = rk_seq_pattern(&d->m);
    printf("    PADS FREE: hits at %.4f and %.4f steps -> step %d nudge %+d/256, step %d nudge %+d/256\n", pos_rec[0], pos_rec[1],
           steps_rec[0], nudges[0], steps_rec[1], nudges[1]);
    CHECK(ok && steps_rec[0] == 4 && steps_rec[1] == 10);
    CHECK(fabs(nudges[0] / 256.0 - (pos_rec[0] - 4.0)) <= 0.5 / 256 + 1e-9 && fabs(nudges[1] / 256.0 - (pos_rec[1] - 10.0)) <= 0.5 / 256 + 1e-9);
    CHECK(nudges[0] > 60 && nudges[1] < -25);
    CHECK(fw_drum_seq_nudge(&d->m, pat, 1, 4) == nudges[0] && fw_drum_seq_nudge(&d->m, pat, 1, 10) == nudges[1]);
    CHECK((fw_data_get(&d->m, pat * FW_DSEQ_TRACKS + 1) & (1u << 4 | 1u << 10)) == (1u << 4 | 1u << 10));
    // Playback keeps the timing: the take in a DRUM SEQ on a steady clock plays each hit
    // where it was played, to within half a nudge unit (1/512 of a step).
    static FwDrumSeq pb;
    fw_drum_seq_init(&pb, NULL, (float)SR, 1);
    for (int i = 0; i < FW_DSEQ_WORDS; ++i) fw_data_set(&pb.m, i, fw_data_get(&d->m, i));
    set_p(&pb.m, FW_DSEQ_P_PATTERN, (float)pat);
    fw_set_input(&pb.m, FW_DSEQ_IN_CLOCK, g_clk);
    fw_set_input(&pb.m, FW_DSEQ_IN_RESET, g_rst);
    int64_t th[4];
    int nt = 0, prev = 0;
    for (int64_t t0 = 0; t0 < 1000 + 16 * PERIOD; t0 += FW_BLOCK) {
        clock_block(t0, 16);
        fw_module_process(&pb.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int hi = pb.m.out[FW_DSEQ_OUT_TRIG(1)][s] > 5.0f;
            if (hi && !prev && nt < 4) th[nt++] = t0 + s;
            prev = hi;
        }
    }
    CHECK(nt == 2);
    if (nt == 2) {
        const double e0 = (double)(th[0] - 1000) / PERIOD - pos_rec[0], e1 = (double)(th[1] - 1000) / PERIOD - pos_rec[1];
        printf("    played back at %.4f and %.4f steps (errors %+.5f, %+.5f of a step)\n", (double)(th[0] - 1000) / PERIOD,
               (double)(th[1] - 1000) / PERIOD, e0, e1);
        CHECK(fabs(e0) <= 1.0 / 512 + 1.0 / PERIOD && fabs(e1) <= 1.0 / 512 + 1.0 / PERIOD);
    }
    // QUANTIZE alone (FREE off) still snaps: no nudge written.
    tu_set(&p->m, "FREE", 0);
    for (int i = 0; i < 20000 && !(p->tr.bar_step == 22 && p->tr.period > 0 && p->tr.now - p->tr.last_edge > p->tr.period / 3); ++i)
        fw_engine_render(&e, st, FW_BLOCK);
    fw_pads_press(p, 1, 100);
    fw_engine_render(&e, st, FW_BLOCK);
    fw_pads_release(p, 1);
    FwPadsEvent ev;
    RkPadsRecorded rec = {0};
    while (fw_pads_next_event(p, &ev)) rk_pads_record(&ed, pid, &ev, &rec);
    CHECK(rec.step == 6 && rec.nudge == 0 && fw_drum_seq_nudge(&d->m, pat, 1, 6) == 0);
    rk_edit_free(&ed);
    fw_engine_free(&e);
}
