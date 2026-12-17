// Milestone 4a: patch files - round trip, the shipped default, malformed
// files, and loading a patch while audio runs.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/clock.h"
#include "dsp/hat.h"
#include "dsp/kick.h"
#include "dsp/snare.h"
#include "dsp/output.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "engine/patch_file.h"
#include "midi/midi_cv.h"
#include "test.h"
#include "test_util.h"
#include "tu_engine.h"

static FwEngine g_pa, g_pb;

static char* saved(FwEngine* e) {
    char* t = fw_patch_save_text(e);
    CHECK(t != NULL);
    return t;
}

// Same patch: modules (ids, types, labels, positions, seeds, knob
// positions), cables and mappings.
static int same_patch(FwEngine* a, FwEngine* b) {
    FwGraph *ga = &a->graph, *gb = &b->graph;
    int live_a = 0, live_b = 0;
    for (int i = 0; i < ga->n_nodes; ++i) live_a += ga->node[i]->state == FW_NODE_LIVE;
    for (int i = 0; i < gb->n_nodes; ++i) live_b += gb->node[i]->state == FW_NODE_LIVE;
    if (live_a != live_b || ga->n_cables != gb->n_cables) return 0;
    for (int i = 0; i < ga->n_nodes; ++i) {
        if (ga->node[i]->state != FW_NODE_LIVE) continue; // being removed
        const FwNode *x = ga->node[i], *y = fw_graph_node(gb, ga->node[i]->id);
        if (!y || x->type != y->type || strcmp(x->label, y->label) || x->x != y->x || x->y != y->y || x->seed != y->seed)
            return 0;
        for (int k = 0; k < x->m->cls->n_params; ++k)
            if (fabsf(fw_param_get_norm(&x->m->params[k]) - fw_param_get_norm(&y->m->params[k])) > 2e-6f) return 0;
        for (int k = 0; k < x->m->cls->n_in; ++k) {
            const FwCable *c = fw_graph_cable_into(ga, x->id, k), *d = fw_graph_cable_into(gb, x->id, k);
            if (!c != !d) return 0;
            if (c && (c->src_id != d->src_id || c->src_port != d->src_port)) return 0;
        }
        for (int k = 0; k < x->m->cls->n_params; ++k) {
            int c1 = 0, n1 = 0, c2 = 0, n2 = 0;
            const int u = fw_learn_get(&a->router.learn, x->id, k, &c1, &n1);
            const int v = fw_learn_get(&b->router.learn, x->id, k, &c2, &n2);
            if (u != v || c1 != c2 || n1 != n2) return 0;
        }
    }
    return 1;
}

void test_patch_default_file(void) {
    // The shipped patches/default.fwp is the built-in default, saved.
    tu_engine_default(&g_pa, 48000);
    tu_engine_empty(&g_pb, 48000);
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_file(&g_pb, FW_PATCH_DEFAULT_FILE, &info) == 0);
    CHECK(info.version == 2 && info.skipped == 0 && info.modules == 15 && info.cables == 29);
    char *a = saved(&g_pa), *b = saved(&g_pb);
    CHECK(a && b && strcmp(a, b) == 0);
    CHECK(same_patch(&g_pa, &g_pb));
    // The steps are in it.
    CHECK(a && strstr(a, "data 1 0 ") && strstr(a, "data 9 0 "));
    fw_free(a);
    fw_free(b);
    CHECK(fw_graph_find_type(&g_pb.graph, "DRUM SEQ") && fw_graph_find_type(&g_pb.graph, "STEP SEQ"));
    CHECK(fw_graph_find_type(&g_pb.graph, "CLOCK") && fw_graph_find_type(&g_pb.graph, "OUTPUT"));
    // The classic (milestone 1-3) patch still loads cleanly.
    tu_engine_empty(&g_pb, 48000);
    CHECK(fw_patch_load_text(&g_pb, fw_classic_patch_text, &info) == 0 && info.skipped == 0 && info.modules == 13 &&
          info.cables == 23);
}

void test_patch_default_beat(void) {
    // The default patch opens playing: the clock runs, the drum sequencer
    // hits the kick, snare and hat, and the bass line plays.
    tu_engine_default(&g_pa, 48000);
    FwEngine* e = &g_pa;
    static float buf[2 * 48000 * 4];
    const int n = 48000 * 4; // 4 s = 2 bars at 124 BPM
    for (int t = 0; t < n; t += 512) fw_engine_render(e, buf + 2 * t, 512);
    const FwModule* kick = tu_mod(e, "KICK");
    const FwModule* snare = tu_mod(e, "SNARE");
    const FwModule* hat = tu_mod(e, "HAT");
    CHECK(kick && snare && hat);
    const unsigned kh = fw_kick_hits((const FwKick*)kick), sh = fw_snare_hits((const FwSnare*)snare),
                   hh = fw_hat_hits((const FwHat*)hat);
    printf("    default patch, 4 s: %u kick, %u snare, %u hat hits\n", kh, sh, hh);
    CHECK(kh >= 7 && sh >= 3 && hh >= 14);
    double peak = 0, sum = 0;
    int finite = 1;
    for (int i = 0; i < 2 * n; ++i) {
        finite &= isfinite(buf[i]);
        peak = fmax(peak, fabs(buf[i]));
        sum += buf[i];
    }
    printf("    output peak %.3f, mean %.5f\n", peak, sum / (2.0 * n));
    CHECK(finite && peak > 0.2 && peak <= 1.0);
    CHECK(fabs(sum / (2.0 * n)) < 0.01);
}

void test_patch_round_trip(void) {
    // Change everything a patch holds, save, load into another engine:
    // the same patch, the same text, the same sound.
    tu_engine_classic(&g_pa, 48000);
    FwGraph* g = &g_pa.graph;
    const int vco2 = fw_graph_add(g, "VCO", "VCO \"two\" # x", 300.5f, -12.0f, 0, 0);
    CHECK(vco2 == 14);
    tu_set(fw_graph_node(g, vco2)->m, "COARSE", -5.0f);
    tu_set(fw_graph_node(g, vco2)->m, "FINE", 12.3f);
    fw_graph_connect_named(g, 1, "pitch", vco2, "pitch");
    fw_graph_connect_named(g, vco2, "sine", 4, "in4");     // replaces NOISE
    fw_graph_connect_named(g, 8, "out", vco2, "fm");       // a feedback loop
    tu_set(tu_mod(&g_pa, "MIXER"), "LEVEL 4", 0.5f);
    tu_set(tu_mod(&g_pa, "VCF"), "CUTOFF", 1234.5f);
    tu_set(tu_mod(&g_pa, "KEYBOARD"), "CHANNEL", 0.0f);
    fw_graph_remove(g, 3); // NOISE
    fw_learn_set(&g_pa.router.learn, 7, 0, 1, 74);
    fw_learn_set(&g_pa.router.learn, vco2, 1, 16, 0);
    fw_graph_commit(g, 0);
    char* a = saved(&g_pa);
    CHECK(strcmp(fw_graph_node(g, vco2)->label, "VCO 'two' # x") == 0); // no double quotes in labels
    CHECK(strstr(a, "module 14 VCO 300.5 -12 \"VCO 'two' # x\" seed=0x") != NULL);
    CHECK(strstr(a, "map 1 74 7 \"CUTOFF\"") && strstr(a, "map 16 0 14 \"FINE\""));
    CHECK(strstr(a, "module 3 ") == NULL); // removed

    tu_engine_empty(&g_pb, 48000);
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_text(&g_pb, a, &info) == 0);
    CHECK(info.skipped == 0 && info.modules == 13 && info.maps == 2);
    char* b = saved(&g_pb);
    CHECK(strcmp(a, b) == 0);
    CHECK(same_patch(&g_pa, &g_pb));

    // Save -> load -> save is stable (values are written to 6 digits).
    tu_engine_empty(&g_pa, 48000);
    fw_patch_load_text(&g_pa, b, NULL);
    char* c = saved(&g_pa);
    CHECK(strcmp(b, c) == 0);

    // Same sound: both engines play the same notes, sample for sample.
    tu_adopt(&g_pa);
    tu_adopt(&g_pb);
    float* sa = malloc(sizeof(float) * 2 * 4800);
    float* sb = malloc(sizeof(float) * 2 * 4800);
    tu_route(&g_pa, fw_midi_note_on(3, 50, 99));
    tu_route(&g_pb, fw_midi_note_on(3, 50, 99));
    double worst = 0.0;
    for (int i = 0; i < 10; ++i) {
        fw_engine_render(&g_pa, sa, 4800);
        fw_engine_render(&g_pb, sb, 4800);
        for (int s = 0; s < 2 * 4800; ++s) worst = fmax(worst, fabs((double)sa[s] - sb[s]));
    }
    CHECK(worst == 0.0);
    CHECK(tu_peak(sa, 2 * 4800) > 0.01f);
    free(sa);
    free(sb);
    fw_free(a);
    fw_free(b);
    fw_free(c);

    // Files: save, load, and a failed save leaves nothing behind.
    CHECK(fw_patch_save_file(&g_pa, "build/test_patch_rt.fwp") == 0);
    CHECK(fw_patch_save_file(&g_pa, "build/test_patch_rt.fwp") == 0); // overwrite
    CHECK(fw_patch_load_file(&g_pb, "build/test_patch_rt.fwp", &info) == 0 && info.skipped == 0);
    CHECK(same_patch(&g_pa, &g_pb));
    CHECK(fw_patch_save_file(&g_pa, "build/no-such-dir/x.fwp") == -1);
}

void test_patch_malformed(void) {
    tu_engine_classic(&g_pa, 48000);
    FwPatchLoadInfo info;
    char* before = saved(&g_pa);

    // Not a patch at all: refused, the current patch stays.
    const char* bad[] = {"", "\n\n  # only a comment\n", "hello world\nthis is not a patch\n",
                         "\x01\x02\xff\xfe garbage \x7f", "fernwire-patch x\n"};
    for (int i = 0; i < 5; ++i) CHECK(fw_patch_load_text(&g_pa, bad[i], &info) == -1);
    CHECK(fw_patch_load_text(&g_pa, NULL, &info) == -1);
    CHECK(fw_patch_load_file(&g_pa, "build/does-not-exist.fwp", &info) == -1);
    CHECK(strstr(info.problem, "can't open") != NULL);
    char* after = saved(&g_pa);
    CHECK(strcmp(before, after) == 0);
    fw_free(after);

    // A damaged patch: everything sensible loads, the rest is skipped and
    // counted. (CRLF line endings, odd spacing, a missing header.)
    const char* text =
        "  module 1 MIDI-CV 0 0 \"KEYS\"\r\n"
        "module 2 VCO 10 0 \"OSC\" seed=0x1234   # comment\r\n"
        "module 2 VCF 0 0 \"DUPLICATE ID\"\n"              // skipped
        "module 3 WOBBLER 0 0 \"unknown type\"\n"          // skipped
        "module 4 VCA zero 0\n"                            // skipped: bad number
        "module -5 VCA 0 0\n"                              // skipped: bad id
        "module 6 OUTPUT 0 0\n"                            // label optional
        "module 7 MIXER 1e999 0\n"                         // skipped: not finite
        "param 2 COARSE 99\n"                              // clamped to +24
        "param 2 FINE nan\n"                               // skipped
        "param 2 \"NO SUCH\" 1\n"                          // skipped
        "param 99 COARSE 1\n"                              // skipped: no module
        "param 2 PW\n"                                     // skipped: no value
        "cable 1 pitch 2 pitch\n"
        "cable 1 gate 2 pitch\n"                           // skipped: input taken
        "cable 2 saw 6 l\n"
        "cable 2 nope 6 r\n"                               // skipped
        "cable 3 out 6 r\n"                                // skipped: no module 3
        "cable 2 saw\n"                                    // skipped
        "map 1 74 2 FINE\n"
        "map 17 74 2 FINE\n"                               // skipped: channel
        "map 1 200 2 FINE\n"                               // skipped: cc
        "map 1 75 2 \"BOGUS\"\n"                           // skipped
        "module 8 NOISE 0 0 \"unclosed\n"                  // skipped
        "frobnicate 1 2 3\n"                               // skipped
        "module 9 NOISE 0 0 \"last line, no newline\"";
    CHECK(fw_patch_load_text(&g_pa, text, &info) == 0);
    printf("    damaged patch: %d modules, %d params, %d cables, %d maps loaded; %d lines skipped (%s)\n",
           info.modules, info.params, info.cables, info.maps, info.skipped, info.problem);
    CHECK(info.version == 0);
    CHECK(info.modules == 4 && info.params == 1 && info.cables == 2 && info.maps == 1);
    CHECK(info.skipped == 18);
    CHECK(info.first_bad == 3 && strstr(info.problem, "line 3") != NULL);
    FwNode* osc = fw_graph_node(&g_pa.graph, 2);
    CHECK(osc && strcmp(osc->label, "OSC") == 0 && osc->seed == 0x1234);
    CHECK(fw_param_target_value(&osc->m->params[FW_VCO_P_COARSE]) == 24.0f);
    CHECK(strcmp(fw_graph_node(&g_pa.graph, 6)->label, "OUTPUT") == 0);
    CHECK(strcmp(fw_graph_node(&g_pa.graph, 9)->label, "last line, no newline") == 0);
    // ...and it plays.
    tu_adopt(&g_pa);
    tu_route(&g_pa, fw_midi_note_on(1, 60, 100));
    float st[2 * 4800];
    fw_engine_render(&g_pa, st, 4800);
    CHECK(tu_all_finite(st, 2 * 4800) && tu_peak(st, 2 * 4800) > 0.01f);

    // A patch from a newer Fernwire: loads what it can, says so.
    CHECK(fw_patch_load_text(&g_pa, "fernwire-patch 7\nmodule 1 VCO 0 0\nhologram 1 2\n", &info) == 0);
    CHECK(info.version == 7 && info.modules == 1 && info.skipped == 1);
    CHECK(fw_patch_load_text(&g_pa, "fernwire-patch 9\nmodule 1 VCO 0 0\n", &info) == 0);
    CHECK(strstr(info.problem, "newer") != NULL);
    // An empty but valid patch: silence.
    CHECK(fw_patch_load_text(&g_pa, "fernwire-patch 1\n", &info) == 0 && g_pa.graph.n_nodes == 0);
    fw_engine_render(&g_pa, st, 4800);
    fw_engine_render(&g_pa, st, 4800);
    CHECK(tu_peak(st, 2 * 4800) == 0.0f);
    fw_free(before);
}

void test_patch_load_while_playing(void) {
    // Loading a patch while a note plays: the engine renders both patches
    // for FW_LOAD_FADE_MS and crossfades, then frees the old one.
    tu_engine_classic(&g_pa, 48000);
    const long viol0 = fw_alloc_audio_violations();
    tu_set(tu_mod(&g_pa, "VCF"), "CUTOFF", 150.0f);
    tu_set(tu_mod(&g_pa, "VCF"), "CV AMT", 0.0f);
    tu_route(&g_pa, fw_midi_note_on(1, 45, 110));
    char* other = saved(&g_pa);
    char* p = strstr(other, "param 2 \"COARSE\" 0");
    CHECK(p != NULL);
    if (!p) return;
    memcpy(p, "param 2 \"COARSE\" 7", 18); // a fifth up
    float st[2 * 256], y[256 * 60];
    const long live0 = fw_alloc_live();
    // MIDI clock running (a tick every 4 callbacks: 1024 samples, 117.19 BPM).
    tu_route(&g_pa, fw_midi_system(0xFA));
    for (int i = 0; i < 60; ++i) {
        if (i % 4 == 0) tu_route(&g_pa, fw_midi_system(0xF8));
        if (i == 40) {
            FwPatchLoadInfo info;
            CHECK(fw_patch_load_text(&g_pa, other, &info) == 0 && info.skipped == 0);
        }
        fw_engine_pump(&g_pa);
        fw_engine_render(&g_pa, st, 256);
        for (int s = 0; s < 256; ++s) y[i * 256 + s] = st[2 * s];
    }
    float curv = 0.0f;
    for (int i = 30 * 256; i < 60 * 256; ++i) curv = fmaxf(curv, fabsf(y[i] - 2.0f * y[i - 1] + y[i - 2]));
    printf("    patch load while playing: largest 2nd difference %.5f\n", curv);
    CHECK(curv < 2e-3f);
    CHECK(g_pa.old == NULL && g_pa.graph.n_dead == 0); // old patch faded out and freed
    // The music carries on: the held note sounds in the new patch's MIDI-CV,
    // and its CLOCK follows the running MIDI clock (no new Start needed).
    CHECK(fw_midi_cv_sounding((FwMidiCv*)tu_mod(&g_pa, "KEYBOARD")) == 45);
    FwClock* clock = (FwClock*)tu_mod(&g_pa, "CLOCK");
    CHECK(fw_clock_ext_state(clock) == FW_CLOCK_EXT_RUNNING);
    printf("    after the load: note 45 still held, MIDI clock followed at %.2f BPM\n", fw_clock_ext_bpm(clock));
    CHECK_NEAR(fw_clock_ext_bpm(clock), 60.0 * 48000.0 / (1024.0 * 24.0), 0.5);
    CHECK(fw_alloc_live() <= live0 + 1);
    CHECK(fw_alloc_audio_violations() == viol0);
    fw_free(other);
}

// ---------------------------------------------------------------- keys and drums

static FwEngine g_kd, g_kf;

// The cable into an input, as "<module label> <output>", or "" if none.
static const char* source_of(FwEngine* e, const char* label, const char* input) {
    static char buf[96];
    buf[0] = '\0';
    const int id = tu_id(e, label);
    const FwNode* n = fw_graph_node(&e->graph, id);
    if (!n) return buf;
    for (int p = 0; p < n->m->cls->n_in; ++p) {
        if (strcmp(n->m->cls->inputs[p].name, input) != 0) continue;
        const FwCable* c = fw_graph_cable_into(&e->graph, id, p);
        const FwNode* s = c ? fw_graph_node(&e->graph, c->src_id) : NULL;
        if (s) snprintf(buf, sizeof buf, "%s %s", s->label, s->m->cls->outputs[c->src_port].name);
    }
    return buf;
}

static float block_peak(const float* x, int n) {
    float p = 0;
    for (int i = 0; i < n; ++i) p = fmaxf(p, fabsf(x[i]));
    return p;
}

void test_patch_keys_and_drums(void) {
    FwPatchLoadInfo info;
    // The shipped file and the built-in are the same patch.
    tu_engine_empty(&g_kf, 48000);
    CHECK(fw_patch_load_file(&g_kf, FW_PATCH_KEYS_DRUMS_FILE, &info) == 0 && info.skipped == 0);
    CHECK(info.modules == 17 && info.cables == 30);
    tu_engine_empty(&g_kd, 48000);
    CHECK(fw_patch_load_text(&g_kd, fw_keys_drums_patch_text, &info) == 0 && info.skipped == 0);
    char *a = saved(&g_kd), *b = saved(&g_kf);
    CHECK(a && b && strcmp(a, b) == 0);
    fw_free(a);
    fw_free(b);
    CHECK(same_patch(&g_kd, &g_kf));
    CHECK(fw_patch_builtin_count() == 3 && fw_patch_builtin_text(1) == fw_keys_drums_patch_text &&
          fw_patch_builtin_text(0) == fw_default_patch_text && fw_patch_builtin_name(3) == NULL);
    tu_adopt(&g_kd);
    FwEngine* e = &g_kd;

    // The keyboard plays the voice.
    CHECK(strcmp(source_of(e, "VCO", "pitch"), "MIDI-CV pitch") == 0);
    CHECK(strcmp(source_of(e, "VCF", "pitch"), "MIDI-CV pitch") == 0); // keytracking follows the keys
    CHECK(strcmp(source_of(e, "FILTER ENV", "gate"), "MIDI-CV gate") == 0);
    CHECK(strcmp(source_of(e, "AMP ENV", "gate"), "MIDI-CV gate") == 0);
    CHECK(strcmp(source_of(e, "FILTER ENV", "trig"), "MIDI-CV retrig") == 0);
    CHECK(strcmp(source_of(e, "AMP ENV", "trig"), "MIDI-CV retrig") == 0);
    CHECK(strcmp(source_of(e, "VCA", "vel"), "MIDI-CV vel") == 0);
    CHECK(strcmp(source_of(e, "OUTPUT", "l"), "MIXER out") == 0 && source_of(e, "OUTPUT", "r")[0] == '\0');
    CHECK(strcmp(source_of(e, "MIXER", "in2"), "MIX out") == 0 && source_of(e, "MIXER", "in1")[0] == '\0');

    // MIDI-CV feeds only the voice; the bass sequencer and quantizer stay in
    // the rack but feed nothing but each other.
    const int midi = tu_id(e, "MIDI-CV"), seq = tu_id(e, "BASS SEQ"), quant = tu_id(e, "QUANTIZER");
    CHECK(midi > 0 && seq > 0 && quant > 0);
    const char* voice[] = {"VCO", "VCF", "FILTER ENV", "AMP ENV", "VCA"};
    int midi_cables = 0, stray = 0;
    for (int i = 0; i < e->graph.n_cables; ++i) {
        const FwCable* c = &e->graph.cable[i];
        const FwNode* d = fw_graph_node(&e->graph, c->dst_id);
        int to_voice = 0;
        for (int k = 0; k < 5; ++k) to_voice |= strcmp(d->label, voice[k]) == 0;
        if (c->src_id == midi) {
            ++midi_cables;
            stray += !to_voice;
        }
        if (c->src_id == seq) stray += c->dst_id != quant;
        if (c->src_id == quant) ++stray;
    }
    CHECK(midi_cables == 7 && stray == 0);

    // The drums are wired as in the default beat.
    tu_engine_default(&g_kf, 48000);
    const char* drums[][2] = {{"DRUMS", "clock"}, {"DRUMS", "reset"}, {"KICK", "trig"},   {"KICK", "accent"},
                              {"SNARE", "trig"},  {"SNARE", "accent"}, {"HAT", "closed"}, {"HAT", "open"},
                              {"HAT", "accent"},  {"DRUM MIX", "in1"}, {"DRUM MIX", "in2"}, {"DRUM MIX", "in3"},
                              {"MIX", "synth"},   {"MIX", "kick"}};
    int same = 0;
    for (int i = 0; i < 14; ++i) {
        char want[96];
        snprintf(want, sizeof want, "%s", source_of(&g_kf, drums[i][0], drums[i][1]));
        same += want[0] && strcmp(want, source_of(e, drums[i][0], drums[i][1])) == 0;
    }
    CHECK(same == 14);

    // Sound: with the clock running, the drums play and the voice is silent
    // until a key is held; a key makes it sound, release lets it die away.
    tu_set(tu_mod(e, "CLOCK"), "MIDI SYNC", 0);
    tu_set(tu_mod(e, "CLOCK"), "RUN", 1);
    FwModule* vca = tu_mod(e, "VCA");
    static float st[FW_BLOCK * 2];
    float voice_peak = 0;
    const unsigned hits0 = fw_kick_hits((FwKick*)tu_mod(e, "KICK"));
    for (int i = 0; i < 48000 / FW_BLOCK; ++i) { // 1 s
        fw_engine_render(e, st, FW_BLOCK);
        voice_peak = fmaxf(voice_peak, block_peak(vca->out[0], FW_BLOCK));
    }
    CHECK(fw_kick_hits((FwKick*)tu_mod(e, "KICK")) >= hits0 + 2); // 124 BPM: two beats a second
    CHECK(voice_peak < 1e-4f);
    tu_route(e, fw_midi_note_on(1, 45, 110));
    float held = 0;
    for (int i = 0; i < 9600 / FW_BLOCK; ++i) { // 200 ms
        fw_engine_render(e, st, FW_BLOCK);
        held = fmaxf(held, block_peak(vca->out[0], FW_BLOCK));
    }
    CHECK(held > 0.05f);
    tu_route(e, fw_midi_note_off(1, 45));
    float tail = 0;
    for (int i = 0; i < 48000 / FW_BLOCK; ++i) {
        fw_engine_render(e, st, FW_BLOCK);
        if (i > 48000 / FW_BLOCK / 2) tail = fmaxf(tail, block_peak(vca->out[0], FW_BLOCK));
    }
    CHECK(tail < 1e-3f);
    printf("    keys-and-drums: file = built-in; 7 MIDI-CV cables, all to the voice; drums as the default; key held: voice peak %.2f\n",
           held);
}

// ---------------------------------------------------------------- the sync lead (milestone 6a)

static FwEngine g_sl;

// Spectral centroid of one channel of interleaved stereo (Hz), by DFT bins.
static double centroid(const float* st, int n) {
    double num = 0.0, den = 0.0;
    for (int k = 1; k < 120; ++k) {
        const double f = k * 100.0;
        double re = 0.0, im = 0.0;
        for (int i = 0; i < n; ++i) {
            const double w = 0.5 - 0.5 * cos(2.0 * 3.14159265358979323846 * i / n);
            re += w * st[2 * i] * cos(2.0 * 3.14159265358979323846 * f * i / 48000.0);
            im += w * st[2 * i] * sin(2.0 * 3.14159265358979323846 * f * i / 48000.0);
        }
        const double m = sqrt(re * re + im * im);
        num += f * m, den += m;
    }
    return num / (den + 1e-30);
}

void test_patch_sync_lead(void) {
    FwPatchLoadInfo info;
    tu_engine_empty(&g_sl, 48000);
    CHECK(fw_patch_load_text(&g_sl, fw_sync_lead_patch_text, &info) == 0 && info.skipped == 0 && info.version == 3);
    CHECK(info.modules == 9 && info.cables == 15);
    CHECK(fw_patch_builtin_count() == 3 && fw_patch_builtin_text(2) == fw_sync_lead_patch_text);
    tu_adopt(&g_sl);
    FwEngine* e = &g_sl;
    // The wiring: the master's saw syncs the slave, the LFO sweeps it, through the LADDER.
    CHECK(strcmp(source_of(e, "MASTER", "pitch"), "KEYBOARD pitch") == 0);
    CHECK(strcmp(source_of(e, "SLAVE", "sync"), "MASTER saw") == 0);
    CHECK(strcmp(source_of(e, "SLAVE", "fm"), "SWEEP out") == 0);
    CHECK(strcmp(source_of(e, "LADDER", "in"), "SLAVE saw") == 0);
    CHECK(strcmp(source_of(e, "VCA", "in"), "LADDER out") == 0);
    CHECK(fw_midi_router_play(&e->router) == fw_instrument_find("SYNTH")->cls);
    // Silent until played; a MIDI note plays it.
    const int n = 48000;
    float* st = (float*)fw_alloc(sizeof(float) * 2 * n);
    for (int t = 0; t < n / 4; t += 500) fw_engine_render(e, st + 2 * t, 500);
    CHECK(tu_peak(st, n / 2) < 1e-4);
    const FwNode* slave = fw_graph_node(&e->graph, tu_id(e, "SLAVE")); // (the engine sets patched as it plays)
    CHECK(slave && (slave->m->patched & (1u << FW_VCO_IN_SYNC)) && (slave->m->patched & (1u << FW_VCO_IN_FM)));
    tu_route(e, fw_midi_note_on(1, 57, 110));
    for (int t = 0; t < n; t += 500) fw_engine_render(e, st + 2 * t, 500); // 96 blocks of 500
    CHECK(tu_all_finite(st, 2 * n));
    const double peak = tu_peak(st, 2 * n);
    // The sweep: the timbre moves while the note holds (the LFO is ~3 s a cycle).
    const double c1 = centroid(st + 2 * 12000, 2048), c2 = centroid(st + 2 * 40000, 2048);
    // The pitch is the master's (A3, 220 Hz) whatever the slave does: every
    // strong partial is a harmonic of 220 Hz, and 220 Hz itself is there.
    double best_f = 0.0, best = 0.0, at220 = 0.0;
    for (double f = 150.0; f < 1200.0; f += 1.0) {
        double re = 0.0, im = 0.0;
        for (int i = 0; i < 8192; ++i) {
            const float x = st[2 * (20000 + i)];
            re += x * cos(2.0 * 3.14159265358979323846 * f * i / 48000.0);
            im += x * sin(2.0 * 3.14159265358979323846 * f * i / 48000.0);
        }
        const double m = re * re + im * im;
        if (m > best) best = m, best_f = f;
        if (f == 220.0) at220 = m;
    }
    const double harm = best_f / 220.0;
    tu_route(e, fw_midi_note_off(1, 57));
    for (int t = 0; t < n; t += 500) fw_engine_render(e, st + 2 * t, 500); // 96 blocks of 500
    const double tail = tu_peak(st + n, n / 2);
    printf("    sync lead, A3 from MIDI: peak %.2f, strongest partial %.0f Hz (harmonic %.2f of the master's 220 Hz; "
           "220 Hz itself %.1f dB below it), brightness %.0f Hz -> %.0f Hz as the sweep moves; released: %.5f\n",
           peak, best_f, harm, 10.0 * log10(best / (at220 + 1e-30)), c1, c2, tail);
    CHECK(peak > 0.05 && peak < 1.0);
    CHECK(fabs(harm - round(harm)) < 0.015 && at220 > best * 1e-3);
    CHECK(fabs(c1 - c2) > 0.1 * fmin(c1, c2));
    CHECK(tail < 1e-3);
    fw_free(st);
    fw_engine_free(&g_sl);
}
