// Milestone 5 sequencers: STEP SEQ and DRUM SEQ against the CLOCK (internal
// and MIDI clock): sample-accurate steps, swing, ratchets, probability,
// slide, pattern switching at the bar, lengths and directions.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/clock.h"
#include "dsp/drum_seq.h"
#include "dsp/dsp_math.h"
#include "dsp/step_seq.h"
#include "midi/midi.h"
#include "test.h"

#define SR 48000.0f
#define MAXN (1 << 20)

static float o_clk[MAXN], o_rst[MAXN];
static float o_a[MAXN], o_b[MAXN], o_c[MAXN], o_d[MAXN];

static int edges_at(const float* x, int n, int* at, int max) {
    int k = 0, high = 0;
    for (int i = 0; i < n; ++i) {
        const int h = x[i] > 2.0f;
        if (h && !high) {
            if (at && k < max) at[k] = i;
            ++k;
        }
        high = h;
    }
    return k;
}

static void set(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

// A rig: CLOCK (internal, 120 BPM: a 16th = 6000 samples) -> sequencer.
typedef struct {
    FwClock clock;
    FwDrumSeq drum;
    FwStepSeq step;
} Rig;

static Rig g_rig;

static void rig_init(Rig* r, uint32_t seed) {
    fw_clock_init(&r->clock, "CLOCK", SR);
    set(&r->clock.m, FW_CLOCK_P_BPM, 120);
    set(&r->clock.m, FW_CLOCK_P_RUN, 1);
    fw_drum_seq_init(&r->drum, "DRUMS", SR, seed);
    fw_step_seq_init(&r->step, "SEQ", SR, seed);
    fw_connect(&r->clock.m, FW_CLOCK_OUT_16TH, &r->drum.m, FW_DSEQ_IN_CLOCK);
    fw_connect(&r->clock.m, FW_CLOCK_OUT_RESET, &r->drum.m, FW_DSEQ_IN_RESET);
    fw_connect(&r->clock.m, FW_CLOCK_OUT_16TH, &r->step.m, FW_SSEQ_IN_CLOCK);
    fw_connect(&r->clock.m, FW_CLOCK_OUT_RESET, &r->step.m, FW_SSEQ_IN_RESET);
}

// Render n samples in blocks of `block`; capture clock.16th, reset, drum
// track 1 / 2 triggers (or step-seq gate / pitch / trig, see `what`).
enum { CAP_DRUM, CAP_STEP };
typedef void (*BlockHook)(Rig* r, int at);
static void rig_run(Rig* r, int n, int block, int what, BlockHook hook) {
    for (int t0 = 0; t0 < n; t0 += block) {
        const int k = n - t0 < block ? n - t0 : block;
        if (hook) hook(r, t0);
        fw_module_process(&r->clock.m, k);
        fw_module_process(&r->drum.m, k);
        fw_module_process(&r->step.m, k);
        memcpy(o_clk + t0, r->clock.m.out[FW_CLOCK_OUT_16TH], sizeof(float) * (size_t)k);
        memcpy(o_rst + t0, r->clock.m.out[FW_CLOCK_OUT_RESET], sizeof(float) * (size_t)k);
        if (what == CAP_DRUM) {
            memcpy(o_a + t0, r->drum.m.out[FW_DSEQ_OUT_TRIG(0)], sizeof(float) * (size_t)k);
            memcpy(o_b + t0, r->drum.m.out[FW_DSEQ_OUT_TRIG(1)], sizeof(float) * (size_t)k);
            memcpy(o_c + t0, r->drum.m.out[FW_DSEQ_OUT_ACC(0)], sizeof(float) * (size_t)k);
        } else {
            memcpy(o_a + t0, r->step.m.out[FW_SSEQ_OUT_GATE], sizeof(float) * (size_t)k);
            memcpy(o_b + t0, r->step.m.out[FW_SSEQ_OUT_PITCH], sizeof(float) * (size_t)k);
            memcpy(o_c + t0, r->step.m.out[FW_SSEQ_OUT_TRIG], sizeof(float) * (size_t)k);
            memcpy(o_d + t0, r->step.m.out[FW_SSEQ_OUT_ACCENT], sizeof(float) * (size_t)k);
        }
    }
}

static void drum_steps(FwDrumSeq* d, int pattern, int track, uint32_t on, uint32_t accent) {
    fw_data_set(&d->m, pattern * FW_DSEQ_TRACKS + track, (on & 0xFFFFu) | (accent & 0xFFFFu) << 16);
}

static int at_a[4096], at_b[4096];

void test_seq_timing_vs_clock(void) {
    Rig* r = &g_rig;
    rig_init(r, 1);
    drum_steps(&r->drum, 0, 0, 0xFFFFu, 0x1111u); // every step, accents on the beats
    drum_steps(&r->drum, 0, 1, 0x1010u, 0);        // steps 4 and 12
    const int n = 2 * 16 * 6000 - 100;             // two bars
    rig_run(r, n, 37, CAP_DRUM, NULL);             // odd block size: steps fall inside blocks
    int clk[64];
    const int nc = edges_at(o_clk, n, clk, 64);
    const int na = edges_at(o_a, n, at_a, 4096), nb = edges_at(o_b, n, at_b, 4096);
    if (!(nc == 32 && na == 32 && nb == 4)) printf("    nc %d na %d nb %d\n", nc, na, nb);
    CHECK(nc == 32 && na == 32 && nb == 4);
    int same = 1;
    for (int i = 0; i < na && i < nc; ++i) same &= at_a[i] == clk[i];
    CHECK(same); // on the very sample of the clock's 16th
    CHECK(clk[0] == 0 && clk[1] == 6000 && clk[16] == 96000);
    CHECK(at_b[0] == clk[4] && at_b[1] == clk[12] && at_b[2] == clk[20]);
    // Accent CV: 10 V on the beats, the normal level between.
    CHECK(o_c[clk[0] + 1] == FW_GATE_HIGH_V && o_c[clk[1] + 1] == FW_DSEQ_ACC_NORMAL_V && o_c[clk[4] + 1] == FW_GATE_HIGH_V);
    printf("    32 drum steps over 2 bars, each on the sample of the clock's 16th (blocks of 37)\n");

    // The step sequencer: gate and trigger on the clock's sample too; GATE 50% = 3000 samples.
    rig_init(r, 1);
    for (int i = 0; i < 16; ++i) fw_data_set(&r->step.m, i, fw_step_make(i - 4, 1, i == 2, 0, 1, 100));
    rig_run(r, n, 64, CAP_STEP, NULL);
    const int ng = edges_at(o_a, n, at_a, 4096), nt = edges_at(o_c, n, at_b, 4096);
    edges_at(o_clk, n, clk, 64);
    same = ng == 32 && nt == 32;
    if (!same) printf("    ng %d nt %d gate %d %d %d trig %d %d %d\n", ng, nt, at_a[0], at_a[1], at_a[2], at_b[0], at_b[1], at_b[2]);
    for (int i = 0; i < ng && i < 32; ++i) same &= at_a[i] == clk[i] && at_b[i] == clk[i];
    CHECK(same);
    CHECK(o_a[clk[0] + 2999] > 5.0f && o_a[clk[0] + 3000] < 1.0f); // gate length
    CHECK_NEAR(o_b[clk[5] + 10], 1.0 / 12.0, 1e-6);                 // step 5: pitch +1 st
    CHECK_NEAR(o_b[clk[0] + 10], -4.0 / 12.0, 1e-6);
    CHECK(o_d[clk[2] + 10] == FW_GATE_HIGH_V && o_d[clk[3] + 10] == 0.0f); // accent on step 2
}

void test_seq_swing(void) {
    Rig* r = &g_rig;
    const float swings[3] = {0.5f, 0.6f, 0.75f};
    for (int k = 0; k < 3; ++k) {
        rig_init(r, 1);
        set(&r->drum.m, FW_DSEQ_P_SWING, swings[k]);
        drum_steps(&r->drum, 0, 0, 0xFFFFu, 0);
        const int n = 16 * 6000 - 100;
        rig_run(r, n, 64, CAP_DRUM, NULL);
        const int na = edges_at(o_a, n, at_a, 64);
        const int want = (int)lround((swings[k] - 0.5) * 2.0 * 6000.0); // 0, 1200, 3000
        int ok = na == 16;
        if (na != 16) printf("    na %d: %d %d %d\n", na, at_a[0], at_a[1], at_a[2]);
        for (int i = 0; i < na; ++i) ok &= at_a[i] == i * 6000 + (i % 2 ? want : 0);
        printf("    swing %.0f%%: odd steps %d samples late\n", swings[k] * 100.0f, at_a[1] - 6000);
        CHECK(ok);
    }
}

void test_seq_ratchet_and_slide(void) {
    Rig* r = &g_rig;
    rig_init(r, 1);
    // step 0: ratchet 3; step 1: slide into step 2 (an octave up); others off.
    for (int i = 0; i < 16; ++i) fw_data_set(&r->step.m, i, fw_step_make(0, 0, 0, 0, 1, 100));
    fw_data_set(&r->step.m, 0, fw_step_make(0, 1, 0, 0, 3, 100));
    fw_data_set(&r->step.m, 1, fw_step_make(0, 1, 0, 1, 1, 100));
    fw_data_set(&r->step.m, 2, fw_step_make(12, 1, 0, 0, 1, 100));
    set(&r->step.m, FW_SSEQ_P_SLIDE, 0.05f); // 2400 samples
    const int n = 4 * 6000;
    rig_run(r, n, 64, CAP_STEP, NULL);
    const int nt = edges_at(o_c, n, at_b, 64);
    const int ng = edges_at(o_a, n, at_a, 64);
    // Ratchets: triggers at 0, 2000, 4000; then step 1 at 6000; step 2 is tied (no trigger).
    CHECK(nt == 4 && at_b[0] == 0 && at_b[1] == 2000 && at_b[2] == 4000 && at_b[3] == 6000);
    CHECK(ng == 4); // the gate drops between ratchets ...
    if (!(o_a[999] > 5.0f && o_a[1000] < 1.0f)) printf("    gate edges %d %d %d %d\n", at_a[0], at_a[1], at_a[2], at_a[3]);
    CHECK(o_a[999] > 5.0f && o_a[1000] < 1.0f && o_a[1999] < 1.0f); // GATE 50% of a 2000-sample ratchet
    // ... and stays high from step 1 through the slide into step 2.
    int held = 1;
    for (int i = 6000; i < 12000 + 2000; ++i) held &= o_a[i] > 5.0f;
    CHECK(held);
    CHECK(o_a[12000 + 3000] < 1.0f); // step 2 ends at GATE 50%
    // Pitch glides 0 -> 1 V over 2400 samples, linearly.
    CHECK_NEAR(o_b[12000 - 1], 0.0, 1e-6);
    CHECK_NEAR(o_b[12000 + 1200], 0.5, 1e-3);
    CHECK_NEAR(o_b[12000 + 2400], 1.0, 1e-6);
    printf("    ratchet x3: triggers at 0 / 2000 / 4000; slide: 0 -> 1 V over 2400 samples, gate held\n");
}

void test_seq_probability(void) {
    Rig* r = &g_rig;
    // A 50% drum track over 100 bars: about half, the same for the same seed.
    int counts[3];
    const uint32_t seeds[3] = {5, 5, 6};
    static int first[3][64];
    for (int k = 0; k < 3; ++k) {
        rig_init(r, seeds[k]);
        drum_steps(&r->drum, 0, 0, 0xFFFFu, 0);
        fw_data_set(&r->drum.m, FW_DSEQ_SETTINGS + 0, fw_dseq_settings(16, 0, 50));
        const int n = 8 * 16 * 6000; // 8 bars, 128 steps
        rig_run(r, n, 64, CAP_DRUM, NULL);
        counts[k] = edges_at(o_a, n, first[k], 64);
    }
    printf("    50%% probability: %d / %d / %d hits of 128 (seeds 5, 5, 6)\n", counts[0], counts[1], counts[2]);
    CHECK(counts[0] > 64 - 20 && counts[0] < 64 + 20);
    CHECK(counts[0] == counts[1] && memcmp(first[0], first[1], sizeof first[0]) == 0); // deterministic
    CHECK(memcmp(first[0], first[2], sizeof first[0]) != 0);                           // seed matters
    // 0% never plays, 100% always; step seq too.
    rig_init(r, 5);
    drum_steps(&r->drum, 0, 0, 0xFFFFu, 0);
    fw_data_set(&r->drum.m, FW_DSEQ_SETTINGS + 0, fw_dseq_settings(16, 0, 0));
    rig_run(r, 16 * 6000, 64, CAP_DRUM, NULL);
    CHECK(edges_at(o_a, 16 * 6000, NULL, 0) == 0);
    rig_init(r, 5);
    for (int i = 0; i < 16; ++i) fw_data_set(&r->step.m, i, fw_step_make(0, 1, 0, 0, 1, i % 2 ? 0 : 100));
    rig_run(r, 32 * 6000, 64, CAP_STEP, NULL);
    CHECK(edges_at(o_c, 32 * 6000, NULL, 0) == 16);
}

static Rig* g_switch_rig;
static void switch_hook(Rig* r, int at) {
    (void)r;
    if (at <= 5 * 6000 && at + 64 > 5 * 6000) set(&g_switch_rig->drum.m, FW_DSEQ_P_PATTERN, 1); // mid bar
    if (at <= 5 * 6000 && at + 64 > 5 * 6000) set(&g_switch_rig->step.m, FW_SSEQ_P_PATTERN, 2);
}

void test_seq_pattern_switch(void) {
    Rig* r = &g_rig;
    g_switch_rig = r;
    rig_init(r, 1);
    drum_steps(&r->drum, 0, 0, 0xFFFFu, 0); // A: track 1 on every step
    drum_steps(&r->drum, 1, 1, 0xFFFFu, 0); // B: track 2 on every step
    const int n = 2 * 16 * 6000;
    rig_run(r, n, 64, CAP_DRUM, switch_hook);
    const int na = edges_at(o_a, n, at_a, 64), nb = edges_at(o_b, n, at_b, 64);
    // Asked for at step 5: A plays out its bar (16 steps), B starts on the downbeat.
    CHECK(na == 16 && at_a[15] == 15 * 6000);
    CHECK(nb == 16 && at_b[0] == 16 * 6000);
    CHECK(fw_drum_seq_pattern(&r->drum) == 1);
    // Step seq: pattern C (pitch 7) from the next bar.
    rig_init(r, 1);
    for (int i = 0; i < 16; ++i) fw_data_set(&r->step.m, 2 * 16 + i, fw_step_make(7, 1, 0, 0, 1, 100));
    rig_run(r, n, 64, CAP_STEP, switch_hook);
    CHECK_NEAR(o_b[15 * 6000 + 10], 0.0, 1e-6);
    CHECK_NEAR(o_b[16 * 6000 + 10], 7.0 / 12.0, 1e-6);
    int pat;
    CHECK(fw_step_seq_current(&r->step, &pat) == 15 && pat == 2);
}

void test_seq_lengths_and_directions(void) {
    Rig* r = &g_rig;
    // Track lengths: a 3-step track on steps 0 and 2 plays 0 2 | 0 2 | ... every 3 steps.
    rig_init(r, 1);
    drum_steps(&r->drum, 0, 0, 0x5u, 0);
    fw_data_set(&r->drum.m, FW_DSEQ_SETTINGS + 0, fw_dseq_settings(3, 0, 100));
    drum_steps(&r->drum, 0, 1, 0xFFFFu, 0);
    fw_data_set(&r->drum.m, FW_DSEQ_SETTINGS + 1, fw_dseq_settings(16, 1, 100)); // muted
    rig_run(r, 12 * 6000, 64, CAP_DRUM, NULL);
    const int na = edges_at(o_a, 12 * 6000, at_a, 64);
    CHECK(na == 8);
    const int want[8] = {0, 2, 3, 5, 6, 8, 9, 11};
    int ok = 1;
    for (int i = 0; i < 8 && i < na; ++i) ok &= at_a[i] == want[i] * 6000;
    CHECK(ok);
    CHECK(edges_at(o_b, 12 * 6000, NULL, 0) == 0);

    // Directions over LENGTH 4: the order of steps played.
    const int dirs[3] = {FW_DIR_FORWARD, FW_DIR_REVERSE, FW_DIR_PINGPONG};
    const int orders[3][10] = {{0, 1, 2, 3, 0, 1, 2, 3, 0, 1}, {3, 2, 1, 0, 3, 2, 1, 0, 3, 2}, {0, 1, 2, 3, 2, 1, 0, 1, 2, 3}};
    for (int d = 0; d < 3; ++d) {
        rig_init(r, 1);
        set(&r->step.m, FW_SSEQ_P_LENGTH, 4);
        set(&r->step.m, FW_SSEQ_P_DIRECTION, dirs[d]);
        for (int i = 0; i < 16; ++i) fw_data_set(&r->step.m, i, fw_step_make(i, 1, 0, 0, 1, 100));
        rig_run(r, 10 * 6000, 64, CAP_STEP, NULL);
        ok = 1;
        for (int i = 0; i < 10; ++i) ok &= fabsf(o_b[i * 6000 + 10] - orders[d][i] / 12.0f) < 1e-6f;
        CHECK(ok);
    }
    // Random: stays within LENGTH and visits every step.
    rig_init(r, 1);
    set(&r->step.m, FW_SSEQ_P_LENGTH, 5);
    set(&r->step.m, FW_SSEQ_P_DIRECTION, FW_DIR_RANDOM);
    for (int i = 0; i < 16; ++i) fw_data_set(&r->step.m, i, fw_step_make(i, 1, 0, 0, 1, 100));
    rig_run(r, 60 * 6000, 64, CAP_STEP, NULL);
    int seen[16] = {0};
    ok = 1;
    for (int i = 0; i < 60; ++i) {
        const int p = (int)lroundf(o_b[i * 6000 + 10] * 12.0f);
        ok &= p >= 0 && p < 5;
        if (p >= 0 && p < 16) seen[p] = 1;
    }
    CHECK(ok && seen[0] && seen[1] && seen[2] && seen[3] && seen[4]);
}

// MIDI clock: Start, ticks every 500 samples (6 ticks = a 16th = 3000 samples),
// Stop, Start again (back to step 0), Stop, Continue (carries on).
typedef struct {
    int at;
    uint8_t status;
} MidiAt;

void test_seq_midi_clock(void) {
    Rig* r = &g_rig;
    rig_init(r, 1);
    set(&r->clock.m, FW_CLOCK_P_RUN, 0); // internal off: MIDI drives it
    drum_steps(&r->drum, 0, 0, 0x1111u, 0); // steps 0, 4, 8, 12
    drum_steps(&r->drum, 0, 1, 0xFFFFu, 0); // every step (to count)
    static MidiAt ev[1024];
    int ne = 0;
    // Section 1: Start at 1000, 48 ticks (8 sixteenths), Stop.
    ev[ne++] = (MidiAt){1000, 0xFA};
    for (int k = 0; k < 48; ++k) ev[ne++] = (MidiAt){1000 + 500 * k, 0xF8};
    ev[ne++] = (MidiAt){1000 + 500 * 47 + 250, 0xFC};
    // Section 2 (after a pause): Start again at 60000, 24 ticks, Stop.
    ev[ne++] = (MidiAt){60000, 0xFA};
    for (int k = 0; k < 24; ++k) ev[ne++] = (MidiAt){60000 + 500 * k, 0xF8};
    ev[ne++] = (MidiAt){60000 + 500 * 23 + 250, 0xFC};
    // Section 3: Continue at 90000 (no reset): 24 more ticks.
    ev[ne++] = (MidiAt){90000, 0xFB};
    for (int k = 0; k < 24; ++k) ev[ne++] = (MidiAt){90000 + 500 * k, 0xF8};
    const int n = 110000;
    int e = 0, pos_start2 = -1, pos_cont = -1;
    for (int t = 0; t < n; ++t) { // one sample at a time: MIDI lands on its sample
        while (e < ne && ev[e].at == t) {
            const FwMidiMsg msg = fw_midi_system(ev[e].status);
            fw_clock_midi(&r->clock.m, &msg);
            ++e;
        }
        fw_module_process(&r->clock.m, 1);
        fw_module_process(&r->drum.m, 1);
        if (t == 61000) pos_start2 = fw_drum_seq_pos(&r->drum, 1);
        if (t == 91000) pos_cont = fw_drum_seq_pos(&r->drum, 1);
        o_a[t] = r->drum.m.out[FW_DSEQ_OUT_TRIG(0)][0];
        o_b[t] = r->drum.m.out[FW_DSEQ_OUT_TRIG(1)][0];
        o_clk[t] = r->clock.m.out[FW_CLOCK_OUT_16TH][0];
    }
    const int na = edges_at(o_a, n, at_a, 64), nb = edges_at(o_b, n, at_b, 64);
    int clk_at[128];
    const int nc = edges_at(o_clk, n, clk_at, 128);
    // Every step is on the sample of one of the clock's 16ths, and every 16th made a step.
    int same = nc == nb;
    for (int i = 0; i < nb && i < nc; ++i) same &= at_b[i] == clk_at[i];
    CHECK(same);
    // Section 1: 8 steps; step 0 exactly on the Start's first tick; step 4 one beat later (+/- a tick).
    int s1 = 0;
    for (int i = 0; i < nb; ++i) s1 += at_b[i] < 30000;
    CHECK(s1 == 8);
    CHECK(at_a[0] == 1000 && abs(at_a[1] - (1000 + 4 * 3000)) <= 500);
    // Stopped: nothing until the second Start.
    int quiet = 1;
    for (int i = 0; i < nb; ++i) quiet &= !(at_b[i] > 30000 && at_b[i] < 60000);
    CHECK(quiet);
    // Section 2: Start = reset: step 0 again (track 1 fires) right on its first tick;
    // 4 steps (0..3), so no other track-1 hit until the Continue.
    // Section 2: Start = reset: step 0 again (track 1 fires) right on its first tick.
    CHECK(na >= 3 && at_a[2] == 60000 && pos_start2 == 0);
    // Section 3: Continue, no reset: section 2 played steps 0..3, so it carries on at step 4.
    CHECK(pos_cont == 4 && na >= 4 && at_a[3] >= 90000 && at_a[3] - 90000 <= 600);
    printf("    MIDI clock: Start -> step 0 on the first tick, Stop halts, Start restarts, Continue resumes (step 4)\n");
}
