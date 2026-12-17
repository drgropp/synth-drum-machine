// Milestone 4a: the patch engine. Null test against the milestone-3
// hard-wired patch, registry, execution order, feedback, normalling, live
// edits (crossfades, two-phase removal, no allocation on the audio thread),
// and CPU.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/kick.h"
#include "dsp/mixer.h"
#include "dsp/output.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "midi/midi_cv.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "engine/registry.h"
#include "dsp/quality.h"
#include "test.h"
#include "test_util.h"
#include "tu_engine.h"

#include "null_scenario.h"

static FwEngine g_ge;
static double g_now;
static double now_fn(void) { return g_now; }

// ------------------------------------------------------------------ null test

static void render_scenario(int sub, float* out, int no_drift) {
    tu_engine_classic(&g_ge, NULL_SR);
    if (no_drift) tu_set(tu_mod(&g_ge, "VCO"), "DRIFT", 0.0f);
    atomic_store(&g_ge.sub_block, sub);
    g_ge.now = now_fn;
    null_scenario(&g_ge);
    float st[2 * NULL_FRAMES];
    for (int pos = 0; pos < NULL_TOTAL; pos += NULL_FRAMES) {
        g_now = (double)(pos + NULL_FRAMES) / NULL_SR;
        fw_engine_render(&g_ge, st, NULL_FRAMES);
        for (int s = 0; s < NULL_FRAMES; ++s) out[pos + s] = st[2 * s];
    }
}

void test_null_m3(void) {
    fw_quality_set(FW_QUALITY_ECO); // the pre-6a algorithms (dsp/quality.h)
    float* ref = malloc(sizeof(float) * NULL_TOTAL);
    float* y = malloc(sizeof(float) * NULL_TOTAL);
    FILE* f = fopen("tests/data/null_ref_m3.f32", "rb");
    CHECK(f != NULL);
    if (!f) return;
    CHECK(fread(ref, sizeof(float), NULL_TOTAL, f) == NULL_TOTAL);
    fclose(f);
    const int subs[] = {64, 32, 16};
    for (int k = 0; k < 3; ++k) {
        render_scenario(subs[k], y, 0);
        double worst = 0.0, sum2 = 0.0, ref2 = 0.0;
        int first = -1;
        for (int i = 0; i < NULL_TOTAL; ++i) {
            const double d = fabs((double)y[i] - ref[i]);
            if (d > worst) worst = d;
            if (d > 0 && first < 0) first = i;
            sum2 += d * d;
            ref2 += (double)ref[i] * ref[i];
        }
        printf("    sub-block %2d vs milestone 3: max diff %.3g (first at sample %d), residual %.1f dB, ref peak %.3f\n",
               subs[k], worst, first, 10.0 * log10(fmax(sum2, 1e-30) / ref2), tu_peak(ref, NULL_TOTAL));
        // 64 = the old block size: bit-identical. Smaller sub-blocks: the
        // VCO evaluates its slow drift at block ends, so the drift curve is
        // sampled a little differently (a pitch difference far below 0.01 cent).
        if (subs[k] == 64) CHECK(worst == 0.0);
        else CHECK(worst <= 1e-4);
    }
    // Proof that drift is the only difference: without drift, sub-block 16
    // and 32 renders are bit-identical to sub-block 64.
    float* z = malloc(sizeof(float) * NULL_TOTAL);
    render_scenario(64, z, 1);
    for (int k = 1; k < 3; ++k) {
        render_scenario(subs[k], y, 1);
        int same = 1;
        for (int i = 0; i < NULL_TOTAL; ++i) same &= y[i] == z[i];
        CHECK(same);
    }
    printf("    with VCO drift off: sub-blocks 16 / 32 / 64 bit-identical\n");
    fw_quality_set(FW_QUALITY_HIGH);
    free(z);
    free(ref);
    free(y);
}

// ------------------------------------------------------------------ registry

void test_registry(void) {
    const char* expect[] = {"MIDI-CV", "MIDI-TRIG", "CLOCK", "VCO", "NOISE", "MIXER",
                            "ADSR", "VCF", "VCA", "KICK", "MIX", "OUTPUT"};
    CHECK(fw_registry_count() == 23);
    for (int i = 0; i < 12; ++i) CHECK(fw_registry_find(expect[i]) != NULL);
    CHECK(fw_registry_find("NOPE") == NULL && fw_registry_find(NULL) == NULL);
    const long live0 = fw_alloc_live();
    for (int i = 0; i < fw_registry_count(); ++i) {
        const FwModuleType* t = fw_registry_at(i);
        CHECK(strcmp(t->name, t->cls->name) == 0); // patch files use the class name
        CHECK(t->default_label && t->blurb && t->color);
        FwModule* m = fw_module_create(t, "X", 48000.0f, t->default_seed);
        CHECK(m != NULL && m->cls == t->cls && strcmp(m->label, "X") == 0);
        for (int k = 0; k < t->cls->n_in; ++k) CHECK(t->cls->inputs[k].name != NULL);
        for (int k = 0; k < t->cls->n_out; ++k) CHECK(t->cls->outputs[k].name != NULL);
        for (int k = 0; k < t->cls->n_params; ++k) CHECK(t->cls->params[k].name != NULL);
        // Unpatched inputs read their normal; every module renders silence-safe.
        fw_module_process(m, FW_BLOCK);
        for (int k = 0; k < t->cls->n_out; ++k) CHECK(tu_all_finite(m->out[k], FW_BLOCK));
        fw_module_destroy(m);
    }
    CHECK(fw_alloc_live() == live0);
    CHECK(fw_registry_at(-1) == NULL && fw_registry_at(99) == NULL);
}

// ------------------------------------------------------------------ order

static int order_of(const FwPlan* p, int id) {
    for (int k = 0; k < p->n; ++k)
        if (p->entry[k].node->id == id) return k;
    return -1;
}

void test_graph_order(void) {
    tu_engine_empty(&g_ge, 48000);
    FwGraph* g = &g_ge.graph;
    // Added backwards: OUTPUT, VCA, VCF, VCO, MIDI-CV; an ADSR on the side.
    const int out = fw_graph_add(g, "OUTPUT", NULL, 0, 0, 0, 0);
    const int vca = fw_graph_add(g, "VCA", NULL, 0, 0, 0, 0);
    const int vcf = fw_graph_add(g, "VCF", NULL, 0, 0, 0, 0);
    const int vco = fw_graph_add(g, "VCO", NULL, 0, 0, 0, 0);
    const int cv = fw_graph_add(g, "MIDI-CV", NULL, 0, 0, 0, 0);
    const int env = fw_graph_add(g, "ADSR", NULL, 0, 0, 0, 0);
    CHECK(out == 1 && vca == 2 && cv == 5 && env == 6); // ids: stable, in order of creation
    CHECK(fw_graph_connect_named(g, cv, "pitch", vco, "pitch") == 0);
    CHECK(fw_graph_connect_named(g, vco, "saw", vcf, "in") == 0);
    CHECK(fw_graph_connect_named(g, vcf, "lp", vca, "in") == 0);
    CHECK(fw_graph_connect_named(g, vca, "out", out, "l") == 0);
    CHECK(fw_graph_connect_named(g, cv, "gate", env, "gate") == 0);
    CHECK(fw_graph_connect_named(g, env, "env", vca, "cv") == 0);
    // Bad cables are refused.
    CHECK(fw_graph_connect_named(g, cv, "nope", vco, "pitch") == -1);
    CHECK(fw_graph_connect(g, cv, 0, 99, 0) == -1);
    CHECK(fw_graph_connect(g, cv, 0, vco, 7) == -1);
    CHECK(fw_graph_add(g, "VCO", NULL, 0, 0, vco, 0) == -1); // id taken
    CHECK(fw_graph_add(g, "BANANA", NULL, 0, 0, 0, 0) == -1);

    FwPlan* p = fw_graph_compile(g);
    CHECK(p->n == 6 && p->n_fb == 0 && p->n_out == 1);
    CHECK(order_of(p, cv) < order_of(p, vco) && order_of(p, vco) < order_of(p, vcf));
    CHECK(order_of(p, vcf) < order_of(p, vca) && order_of(p, vca) < order_of(p, out));
    CHECK(order_of(p, cv) < order_of(p, env) && order_of(p, env) < order_of(p, vca));
    // Bindings point at the source buffers; unpatched inputs at nothing (normal).
    const FwPlanEntry* ev = &p->entry[order_of(p, vca)];
    CHECK(ev->bind[FW_VCA_IN_AUDIO].src == fw_graph_node(g, vcf)->m->out[FW_VCF_OUT_LP]);
    CHECK(ev->bind[FW_VCA_IN_VEL].src == NULL);
    // Deterministic: the same graph always gives the same order.
    FwPlan* p2 = fw_graph_compile(g);
    int same = 1;
    for (int k = 0; k < p->n; ++k) same &= p->entry[k].node == p2->entry[k].node;
    CHECK(same);
    fw_plan_free(p2);
    fw_plan_free(p);

    // One input, one cable: connecting again replaces.
    CHECK(fw_graph_connect_named(g, vco, "pulse", vcf, "in") == 0);
    CHECK(fw_graph_cable_into(g, vcf, FW_VCF_IN_AUDIO)->src_port == FW_VCO_OUT_PULSE);
    int n_into = 0;
    for (int c = 0; c < g->n_cables; ++c) n_into += g->cable[c].dst_id == vcf && g->cable[c].dst_port == 0;
    CHECK(n_into == 1);
    // ...and an output feeds any number of inputs.
    CHECK(fw_graph_connect_named(g, cv, "pitch", vcf, "pitch") == 0);
    CHECK(fw_graph_disconnect(g, vcf, FW_VCF_IN_PITCH) == 0);
    CHECK(fw_graph_disconnect(g, vcf, FW_VCF_IN_PITCH) == -1);

    // A loop: VCA.out -> VCF.cv closes VCF -> VCA. Still every module once,
    // and exactly one cable reads one sub-block late.
    CHECK(fw_graph_connect_named(g, vca, "out", vcf, "cv") == 0);
    p = fw_graph_compile(g);
    CHECK(p->n == 6 && p->n_fb == 1);
    const FwPlanEntry* ef = &p->entry[order_of(p, vcf)];
    const FwPlanEntry* ea = &p->entry[order_of(p, vca)];
    CHECK(ef->bind[FW_VCF_IN_CV].fb + ea->bind[FW_VCA_IN_AUDIO].fb == 1); // one of the loop's own cables
    CHECK(ef->bind[FW_VCF_IN_AUDIO].fb == 0 && ea->bind[FW_VCA_IN_CV].fb == 0);
    // A module downstream of the loop is not part of it: OUTPUT reads VCA
    // in the same sub-block.
    CHECK(order_of(p, out) > order_of(p, vca) && p->entry[order_of(p, out)].bind[FW_OUT_IN_L].fb == 0);
    fw_plan_free(p);
}

// ------------------------------------------------------------------ feedback

// Render callbacks of random sizes (each at most one sub-block, so a
// module's output buffer holds the whole callback) and collect one output.
static void collect(FwEngine* e, FwModule* m, int port, float* dst, int total, uint32_t* rng, int max_n) {
    float st[2 * FW_BLOCK];
    for (int pos = 0; pos < total;) {
        *rng = *rng * 1664525u + 1013904223u;
        int n = 1 + (int)((*rng >> 16) % (uint32_t)max_n);
        if (n > total - pos) n = total - pos;
        fw_engine_render(e, st, n);
        memcpy(dst + pos, m->out[port], sizeof(float) * (size_t)n);
        pos += n;
    }
}

void test_graph_feedback(void) {
    // MIDI-CV gate (a 0 -> 10 V step) into a mixer whose output loops back
    // into itself twice: through a MIDI-TRIG (a plain wire when no MIDI
    // plays) and straight into its own input. Each loop is one sub-block
    // long, so the output steps up exactly every D samples, however the
    // callbacks are cut.
    const int subs[] = {32, 16, 64};
    for (int k = 0; k < 3; ++k) {
        const int D = subs[k];
        tu_engine_empty(&g_ge, 48000);
        FwGraph* g = &g_ge.graph;
        const int cv = fw_graph_add(g, "MIDI-CV", NULL, 0, 0, 0, 0);
        const int mix = fw_graph_add(g, "MIXER", NULL, 0, 0, 0, 0);
        tu_set(fw_graph_node(g, mix)->m, "ANALOG", 0.0f); // exact sums (ANALOG: test_analog.c)
        const int wire = fw_graph_add(g, "MIDI-TRIG", NULL, 0, 0, 0, 0);
        fw_graph_connect_named(g, cv, "gate", mix, "in1");
        fw_graph_connect_named(g, mix, "out", wire, "trig");
        fw_graph_connect_named(g, wire, "trig", mix, "in2");
        if (k == 0) fw_graph_connect_named(g, mix, "out", mix, "in3"); // self-loop too
        FwModule* m = fw_graph_node(g, mix)->m;
        tu_set(m, "LEVEL 1", 0.1f);
        tu_set(m, "LEVEL 2", 0.5f);
        tu_set(m, "LEVEL 3", 0.25f);
        fw_graph_commit(g, 0);
        atomic_store(&g_ge.sub_block, D);
        tu_adopt(&g_ge);
        CHECK(g_ge.active->n_fb == (k == 0 ? 2 : 1));
        float y[1024];
        uint32_t rng = 777u + (uint32_t)k;
        collect(&g_ge, m, 0, y, 100, &rng, D); // silence first
        CHECK(tu_peak(y, 100) == 0.0f);
        tu_route(&g_ge, fw_midi_note_on(1, 60, 100)); // gate high from sample 100
        collect(&g_ge, m, 0, y + 100, 900, &rng, D);
        // Expected: y[t] = 1 + 0.5 y[t-D] (+ 0.25 y[t-D] with the self-loop).
        const float a = k == 0 ? 0.75f : 0.5f;
        int exact = 1;
        float expect[1024] = {0};
        for (int t = 100; t < 1000; ++t) {
            expect[t] = 1.0f + a * (t - D >= 0 ? expect[t - D] : 0.0f);
            exact &= fabsf(y[t] - expect[t]) < 1e-5f;
        }
        CHECK(exact);
        CHECK(y[99] == 0.0f && fabsf(y[100] - 1.0f) < 1e-5f && fabsf(y[100 + D - 1] - 1.0f) < 1e-5f);
        CHECK(y[100 + D] > 1.4f);
        printf("    feedback loop, sub-block %2d: output steps at +%d samples exactly (random callback sizes)\n", D,
               D);
    }
}

// ------------------------------------------------------------------ normalling

void test_graph_normalling(void) {
    tu_engine_empty(&g_ge, 48000);
    FwGraph* g = &g_ge.graph;
    const int vca = fw_graph_add(g, "VCA", NULL, 0, 0, 0, 0);
    const int out = fw_graph_add(g, "OUTPUT", NULL, 0, 0, 0, 0);
    const int kick = fw_graph_add(g, "KICK", NULL, 0, 0, 0, 0);
    const int cv = fw_graph_add(g, "MIDI-CV", NULL, 0, 0, 0, 0);
    fw_graph_connect_named(g, vca, "out", out, "l");
    fw_graph_commit(g, 0);
    float st[2 * FW_BLOCK];
    fw_engine_render(&g_ge, st, FW_BLOCK);
    FwModule* mv = fw_graph_node(g, vca)->m;
    FwModule* mo = fw_graph_node(g, out)->m;
    FwModule* mk = fw_graph_node(g, kick)->m;
    // Unpatched with a 0 V normal: the shared zero buffer (fw_input_connected false).
    CHECK(mv->in[FW_VCA_IN_AUDIO] == fw_zero_buffer() && !fw_input_connected(mv, FW_VCA_IN_AUDIO));
    // Velocity and accent inputs are normalled to 10 V: full level when unpatched.
    CHECK(mv->in[FW_VCA_IN_VEL][0] == 10.0f && mv->in[FW_VCA_IN_VEL][FW_BLOCK - 1] == 10.0f);
    CHECK(mk->in[FW_KICK_IN_ACCENT][0] == 10.0f);
    // OUTPUT R is normalled to L: same signal, both sides.
    CHECK(fw_input_connected(mo, FW_OUT_IN_L) && !fw_input_connected(mo, FW_OUT_IN_R));
    CHECK(mo->in[FW_OUT_IN_R] == mo->in[FW_OUT_IN_L]);
    // Patch velocity: it reads the cable (after the crossfade).
    fw_graph_connect_named(g, cv, "vel", vca, "vel");
    fw_graph_connect_named(g, cv, "pitch", out, "r");
    fw_graph_commit(g, 0);
    for (int i = 0; i < 10; ++i) fw_engine_render(&g_ge, st, FW_BLOCK);
    CHECK(mv->in[FW_VCA_IN_VEL][0] == 10.0f * fw_graph_node(g, cv)->m->out[FW_MCV_OUT_VEL][0] / 10.0f);
    CHECK(mv->in[FW_VCA_IN_VEL] == fw_graph_node(g, cv)->m->out[FW_MCV_OUT_VEL]); // settled: no copy
    CHECK(mo->in[FW_OUT_IN_R] != mo->in[FW_OUT_IN_L] && fw_input_connected(mo, FW_OUT_IN_R));
    // Unpatch: back to the normal.
    fw_graph_disconnect(g, vca, FW_VCA_IN_VEL);
    fw_graph_disconnect(g, out, FW_OUT_IN_R);
    fw_graph_commit(g, 0);
    for (int i = 0; i < 10; ++i) fw_engine_render(&g_ge, st, FW_BLOCK);
    CHECK(mv->in[FW_VCA_IN_VEL][0] == 10.0f && mo->in[FW_OUT_IN_R] == mo->in[FW_OUT_IN_L]);
}

// ------------------------------------------------------------------ crossfades

// Largest sample-to-sample step of a signal.
static float max_step(const float* y, int n) {
    float w = 0.0f;
    for (int i = 1; i < n; ++i) w = fmaxf(w, fabsf(y[i] - y[i - 1]));
    return w;
}

void test_graph_crossfade(void) {
    // A 10 V source patched into a mixer while audio runs: the input rises
    // over FW_INPUT_FADE_MS on a raised cosine, never in a step.
    for (int pass = 0; pass < 2; ++pass) {
        tu_engine_empty(&g_ge, 48000);
        FwGraph* g = &g_ge.graph;
        if (pass == 1) g->fade_samples = 1; // control run: no crossfade
        const int cv = fw_graph_add(g, "MIDI-CV", NULL, 0, 0, 0, 0);
        const int mix = fw_graph_add(g, "MIXER", NULL, 0, 0, 0, 0);
        tu_set(fw_graph_node(g, mix)->m, "ANALOG", 0.0f); // exact sums (ANALOG: test_analog.c)
        fw_graph_commit(g, 0);
        tu_route(&g_ge, fw_midi_note_on(1, 60, 127)); // vel output: 10 V
        FwModule* m = fw_graph_node(g, mix)->m;
        float y[3000];
        uint32_t rng = 5u;
        collect(&g_ge, m, 0, y, 500, &rng, 32);
        fw_graph_connect_named(g, cv, "vel", mix, "in1"); // patch
        fw_graph_commit(g, 0);
        collect(&g_ge, m, 0, y + 500, 1000, &rng, 32);
        fw_graph_connect_named(g, cv, "mod", mix, "in1"); // replace by a 0 V source
        fw_graph_commit(g, 0);
        collect(&g_ge, m, 0, y + 1500, 750, &rng, 32);
        fw_graph_disconnect(g, mix, 0); // unpatch (normal: 0 V)
        fw_graph_connect_named(g, cv, "gate", mix, "in1");
        fw_graph_commit(g, 0);
        collect(&g_ge, m, 0, y + 2250, 750, &rng, 32);
        const float step = max_step(y, 3000);
        if (pass == 0) {
            const int fade = g->fade_samples;
            printf("    cable crossfade: %d samples (%.1f ms), largest step %.4f V for a 10 V change\n", fade,
                   fade * 1000.0 / 48000.0, step);
            CHECK(fade >= 48 * 3); // a few ms
            CHECK(step < 10.0f * 3.1416f / (2.0f * fade) * 1.05f); // the raised cosine's steepest slope
            CHECK(y[499] == 0.0f && y[500] > 0.0f && y[500] < 0.01f);
            const float full = y[1499]; // 10 V through the mixer (master 0.99999994)
            CHECK(fabsf(full - 10.0f) < 1e-5f);
            CHECK(y[500 + fade - 2] < full && y[500 + fade + 10] == full); // arrives, exactly
            CHECK(y[1500 + fade + 10] == 0.0f && y[2250 + fade + 10] == full);
        } else {
            printf("    control run without crossfade: step %.1f V (a click)\n", step);
            CHECK(step > 9.0f); // the measurement catches clicks
        }
    }
}

// The full default patch with a held note while cables are swapped, a
// module is added and wired in, and modules are removed. The tone is made
// smooth (filter nearly closed, envelopes settled) so a click - a step in
// the waveform - stands out: the largest second difference of the output
// stays at the level of the music itself with crossfades, and jumps
// without them.
static float max_curv(const float* y, int n) {
    float w = 0.0f;
    for (int i = 2; i < n; ++i) w = fmaxf(w, fabsf(y[i] - 2.0f * y[i - 1] + y[i - 2]));
    return w;
}

static float edits_run(int fade_samples, int with_edits) {
    tu_engine_classic(&g_ge, 48000);
    FwGraph* g = &g_ge.graph;
    g->fade_samples = fade_samples;
    tu_set(tu_mod(&g_ge, "VCF"), "CUTOFF", 150.0f);
    tu_set(tu_mod(&g_ge, "VCF"), "CV AMT", 0.0f);
    tu_route(&g_ge, fw_midi_note_on(1, 45, 110));
    const int total = 256 * 188; // ~1 s
    float* st = malloc(sizeof(float) * 2 * total);
    float* y = malloc(sizeof(float) * total);
    const int vca = tu_id(&g_ge, "VCA"), vcf = tu_id(&g_ge, "VCF"), mix = tu_id(&g_ge, "MIX");
    const int mixer = tu_id(&g_ge, "MIXER"), env = tu_id(&g_ge, "AMP ENV"), noise = tu_id(&g_ge, "NOISE");
    int vco2 = 0;
    for (int pos = 0, step = 0; pos < total; pos += 256, ++step) {
        if (with_edits) {
            switch (step) {
            case 100: fw_graph_connect_named(g, vcf, "lp", mix, "synth"); break; // skip the VCA
            case 110: fw_graph_connect_named(g, vca, "out", mix, "synth"); break;
            case 120: fw_graph_disconnect(g, vca, FW_VCA_IN_CV); break; // silence
            case 130: fw_graph_connect_named(g, env, "env", vca, "cv"); break;
            case 140:
                vco2 = fw_graph_add(g, "VCO", "VCO 2", 0, 0, 0, 0);
                tu_set(fw_graph_node(g, vco2)->m, "COARSE", 7.0f);
                fw_graph_connect_named(g, 1, "pitch", vco2, "pitch");
                fw_graph_connect_named(g, vco2, "saw", mixer, "in1"); // replaces VCO 1
                break;
            case 150: fw_graph_remove(g, noise); break;
            case 160: fw_graph_remove(g, vco2); break; // in1 falls back to silence
            case 175: fw_graph_connect_named(g, 2, "saw", mixer, "in1"); break;
            default: break;
            }
        }
        fw_engine_pump(&g_ge);
        fw_engine_render(&g_ge, st, 256);
        for (int s = 0; s < 256; ++s) y[pos + s] = st[2 * s];
    }
    const int from = 256 * 95; // attack and filter envelope settled
    const float curv = max_curv(y + from, total - from);
    free(st);
    free(y);
    return curv;
}

void test_graph_live_edits_no_clicks(void) {
    const long viol0 = fw_alloc_audio_violations();
    const float music = edits_run(240, 0);
    const float smooth = edits_run(240, 1);
    const float hard = edits_run(1, 1);
    printf("    largest 2nd difference of the output: held note %.5f, with live edits %.5f, "
           "edits without crossfade %.5f\n", music, smooth, hard);
    // A 5 ms raised-cosine fade has a little curvature of its own (~1e-4);
    // a click is hundreds of times more.
    CHECK(smooth < 2e-4f);
    CHECK(hard > 100.0f * smooth);
    CHECK(fw_alloc_audio_violations() == viol0);
}

// ------------------------------------------------------------------ removal

void test_graph_two_phase_remove(void) {
    tu_engine_classic(&g_ge, 48000);
    FwGraph* g = &g_ge.graph;
    float st[2 * 256];
    const int noise = tu_id(&g_ge, "NOISE");
    const long live0 = fw_alloc_live();
    CHECK(fw_graph_remove(g, noise) == 0);
    CHECK(fw_graph_remove(g, noise) == -1); // already going
    CHECK(fw_graph_node(g, noise) == NULL && fw_graph_busy(g));
    fw_engine_pump(&g_ge); // phase 1: its cables go (and fade)
    fw_engine_render(&g_ge, st, 64);
    CHECK(g_ge.active->n == 13 && order_of(g_ge.active, noise) >= 0); // still processed
    CHECK(g_ge.active->entry[order_of(g_ge.active, tu_id(&g_ge, "MIXER"))].bind[FW_MIX_IN_4].src == NULL);
    fw_engine_pump(&g_ge); // too early: the fade is still running
    CHECK(fw_graph_busy(g));
    for (int i = 0; i < 4; ++i) {
        fw_engine_render(&g_ge, st, 256);
        fw_engine_pump(&g_ge); // phase 2 once the fade is over
    }
    CHECK(!fw_graph_busy(g));
    fw_engine_render(&g_ge, st, 64); // audio adopts the plan without it
    CHECK(g_ge.active->n == 12 && order_of(g_ge.active, noise) < 0);
    fw_engine_pump(&g_ge); // ...and the UI frees it
    CHECK(g->n_dead == 0);
    // Node, module and audio state freed (plans replaced 1 for 1); the
    // graph's dead list keeps its array for next time.
    CHECK(fw_alloc_live() == live0 - 3 + 1);

    // Plans replaced before the audio thread took them are freed at once.
    const long live1 = fw_alloc_live();
    for (int i = 0; i < 50; ++i) {
        tu_set(tu_mod(&g_ge, "VCF"), "RES", 0.01f * (float)i);
        fw_graph_connect_named(g, 7, "lp", 8, "in");
        fw_graph_commit(g, 0);
    }
    CHECK(fw_alloc_live() <= live1 + 1);
    fw_engine_render(&g_ge, st, 64);
    fw_engine_pump(&g_ge);
    CHECK(fw_alloc_live() == live1);
}

// ------------------------------------------------------------------ threads

#include <pthread.h>
#include <sched.h>
#include <time.h>

typedef struct {
    FwEngine* e;
    atomic_int stop;
    long callbacks;
    int finite;
} AudioRun;

static void* audio_thread(void* arg) {
    AudioRun* r = arg;
    float st[2 * 256];
    while (!atomic_load(&r->stop)) {
        fw_engine_render(r->e, st, 256);
        for (int s = 0; s < 2 * 256; ++s)
            if (!isfinite(st[s])) r->finite = 0;
        ++r->callbacks;
    }
    return NULL;
}

static int rnd(uint32_t* s, int n) {
    *s = *s * 1664525u + 1013904223u;
    return (int)((*s >> 8) % (uint32_t)n);
}

static void wait_callbacks(FwEngine* e, int n) {
    const uint64_t target = atomic_load(&e->bus.samples) + (uint64_t)(256 * n);
    while (atomic_load(&e->bus.samples) < target) sched_yield();
}

void test_graph_live_threads(void) {
    // A real audio thread renders continuously while this (UI) thread adds
    // and removes modules, patches and unpatches cables, turns knobs, sends
    // notes and loads whole patches - 600 random edits. The audio thread
    // must never allocate or free, nothing may leak, and the sound stays
    // finite.
    fw_engine_free(&g_ge);
    const long live_base = fw_alloc_live();
    const long viol0 = fw_alloc_audio_violations();
    fw_engine_init(&g_ge, 48000);
    fw_patch_load_default(&g_ge);
    FwEngine* e = &g_ge;
    FwGraph* g = &e->graph;
    AudioRun run = {e, 0, 0, 1};
    pthread_t th;
    CHECK(pthread_create(&th, NULL, audio_thread, &run) == 0);
    fw_engine_send(e, FW_MIDI_SRC_UI, fw_midi_note_on(1, 48, 100));
    uint32_t rng = 2024u;
#define RND(n) rnd(&rng, (n))
    int adds = 0, removes = 0, cables = 0, loads = 0;
    for (int it = 0; it < 600; ++it) {
        const int op = RND(100);
        FwNode* a = g->n_nodes ? g->node[RND(g->n_nodes)] : NULL;
        FwNode* b = g->n_nodes ? g->node[RND(g->n_nodes)] : NULL;
        if (op < 15 && g->n_nodes < 40) {
            adds += fw_graph_add(g, fw_registry_at(RND(fw_registry_count()))->name, NULL, 0, 0, 0, 0) > 0;
        } else if (op < 25 && a && a->state == FW_NODE_LIVE && strcmp(a->type->name, "OUTPUT") != 0) {
            removes += fw_graph_remove(g, a->id) == 0;
        } else if (op < 60 && a && b && a->state == FW_NODE_LIVE && b->state == FW_NODE_LIVE && a->m->cls->n_out &&
                   b->m->cls->n_in) {
            const int out = RND(a->m->cls->n_out), in = RND(b->m->cls->n_in);
            cables += fw_graph_connect(g, a->id, out, b->id, in) == 0;
        } else if (op < 70 && g->n_cables) {
            const FwCable c = g->cable[RND(g->n_cables)];
            fw_graph_disconnect(g, c.dst_id, c.dst_port);
        } else if (op < 85 && a && a->m->cls->n_params) {
            fw_param_set_norm(&a->m->params[RND(a->m->cls->n_params)], 0.5f * (float)RND(1000) / 1000.0f);
        } else if (op < 97) {
            const int note = 36 + RND(36);
            fw_engine_send(e, FW_MIDI_SRC_UI, fw_midi_note_on(RND(2) ? 1 : 10, note, 1 + RND(127)));
            fw_engine_send(e, FW_MIDI_SRC_UI, fw_midi_cc(1, 1, RND(128)));
        } else {
            loads += fw_patch_load_default(e) == 0;
            fw_engine_send(e, FW_MIDI_SRC_UI, fw_midi_note_on(1, 48, 100));
        }
        fw_engine_pump(e);
        wait_callbacks(e, 1 + RND(2));
    }
#undef RND
    for (int i = 0; i < 40 && (fw_graph_busy(g) || g->n_dead || e->old); ++i) {
        fw_engine_pump(e);
        wait_callbacks(e, 2);
    }
    atomic_store(&run.stop, 1);
    pthread_join(th, NULL);
    printf("    %ld callbacks on the audio thread during %d adds, %d removes, %d cables, %d patch loads: "
           "%ld allocations there\n", run.callbacks, adds, removes, cables, loads,
           fw_alloc_audio_violations() - viol0);
    CHECK(fw_alloc_audio_violations() == viol0);
    CHECK(run.finite);
    CHECK(run.callbacks >= 600 && adds > 30 && removes > 20 && cables > 100 && loads > 3);
    CHECK(!fw_graph_busy(g) && g->n_dead == 0);
    fw_engine_free(e);
    CHECK(fw_alloc_live() == live_base); // everything came back

    // The check itself works: an allocation on the audio thread is counted.
    fw_alloc_enter_audio();
    fw_free(fw_alloc(8));
    fw_alloc_leave_audio();
    CHECK(fw_alloc_audio_violations() == viol0 + 2);
}

// ------------------------------------------------------------------ CPU

void test_graph_cpu(void) {
    // 30 modules: the default patch (13) plus four more voices (VCO, VCF,
    // ADSR, VCA each) and a mixer for them. A held note, the clock running
    // the kick. CPU per buffer size, at each sub-block size.
    tu_engine_classic(&g_ge, 48000);
    FwGraph* g = &g_ge.graph;
    const int mix2 = fw_graph_add(g, "MIXER", "VOICES", 0, 0, 0, 0);
    for (int v = 0; v < 4; ++v) {
        const int vco = fw_graph_add(g, "VCO", NULL, 0, 0, 0, 0);
        const int vcf = fw_graph_add(g, "VCF", NULL, 0, 0, 0, 0);
        const int env = fw_graph_add(g, "ADSR", NULL, 0, 0, 0, 0);
        const int vca = fw_graph_add(g, "VCA", NULL, 0, 0, 0, 0);
        tu_set(fw_graph_node(g, vco)->m, "COARSE", (float)(3 * v + 3));
        fw_graph_connect_named(g, 1, "pitch", vco, "pitch");
        fw_graph_connect_named(g, vco, "saw", vcf, "in");
        fw_graph_connect_named(g, 1, "gate", env, "gate");
        fw_graph_connect_named(g, env, "env", vcf, "cv");
        fw_graph_connect_named(g, env, "env", vca, "cv");
        fw_graph_connect_named(g, vcf, "lp", vca, "in");
        fw_graph_connect(g, vca, 0, mix2, v);
    }
    fw_graph_connect_named(g, mix2, "out", 13, "r");
    tu_set(tu_mod(&g_ge, "CLOCK"), "RUN", 1.0f);
    tu_set(tu_mod(&g_ge, "CLOCK"), "MIDI SYNC", 0.0f);
    fw_graph_commit(g, 0);
    tu_adopt(&g_ge);
    CHECK(g_ge.active->n == 30);
    tu_route(&g_ge, fw_midi_note_on(1, 45, 100));
    const int buffers[] = {64, 128, 256, 512, 1024};
    const int subs[] = {16, 32, 64};
    float* st = malloc(sizeof(float) * 2 * 1024);
    const double secs = 1.0; // each cell: the best of two 1-second runs (background load only ever adds)
    printf("    30 modules, %% of one core (A8-7410 laptop):  buffer   sub 16   sub 32   sub 64\n");
    double col32[5];
    for (int b = 0; b < 5; ++b) {
        double pct[3];
        for (int k = 0; k < 3; ++k) {
            atomic_store(&g_ge.sub_block, subs[k]);
            const int calls = (int)(secs * 48000 / buffers[b]);
            pct[k] = 1e9;
            for (int run = 0; run < 2; ++run) {
                const clock_t t0 = clock();
                for (int c = 0; c < calls; ++c) fw_engine_render(&g_ge, st, buffers[b]);
                pct[k] = fmin(pct[k], 100.0 * (double)(clock() - t0) / CLOCKS_PER_SEC / secs);
            }
        }
        printf("                                                %6d   %5.1f%%   %5.1f%%   %5.1f%%\n", buffers[b],
               pct[0], pct[1], pct[2]);
        col32[b] = pct[1];
    }
    // The same patch at quality ECO (dsp/quality.h), buffer 256, sub-block 32.
    fw_quality_set(FW_QUALITY_ECO);
    atomic_store(&g_ge.sub_block, 32);
    double eco = 1e9;
    for (int run = 0; run < 2; ++run) {
        const clock_t t0 = clock();
        for (int c = 0; c < (int)(secs * 48000 / 256); ++c) fw_engine_render(&g_ge, st, 256);
        eco = fmin(eco, 100.0 * (double)(clock() - t0) / CLOCKS_PER_SEC / secs);
    }
    fw_quality_set(FW_QUALITY_HIGH);
    printf("    (the table: quality HIGH; at ECO, buffer 256 / sub 32: %.1f%%)\n", eco);
    CHECK(tu_all_finite(st, 2 * 1024));
    // The median of the sub-32 column: one cell hit by the laptop's own
    // background load can't fail it, a real slowdown of the patch does.
    for (int i = 1; i < 5; ++i)
        for (int j = i; j > 0 && col32[j] < col32[j - 1]; --j) {
            const double t = col32[j];
            col32[j] = col32[j - 1], col32[j - 1] = t;
        }
    printf("    sub 32 median %.1f%%\n", col32[2]);
    CHECK(col32[2] < 50.0);
    atomic_store(&g_ge.sub_block, FW_SUB_BLOCK_DEFAULT);
    free(st);
}
