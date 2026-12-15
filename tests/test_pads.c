// PADS (midi/pads.c, rack/pads.c): velocity from the click and the keys,
// the numpad layout, MIDI note mapping, claiming and learn, note repeat
// against the clock, and live record into the DRUM SEQ (quantize, swing,
// skip-once, undo), and the text on the pads.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/drum_seq.h"
#include "engine/alloc.h"
#include "engine/patch_file.h"
#include "midi/midi.h"
#include "midi/midi_cv.h"
#include "midi/pads.h"
#include "rack/edit.h"
#include "rack/pads.h"
#include "rack/steps.h"
#include "test.h"
#include "tu_engine.h"

static FwEngine g_pe;
static float g_st[FW_BLOCK * 2];

// ---------------------------------------------------------------- velocity, layout

void test_pads_velocity_and_keys(void) {
    // Click: higher = harder, 127 at the top, 38 at the bottom, monotonic.
    CHECK(rk_pads_click_velocity(0.0f) == 127 && rk_pads_click_velocity(1.0f) == 38);
    CHECK(rk_pads_click_velocity(-3.0f) == 127 && rk_pads_click_velocity(9.0f) == 38);
    int prev = 128, mono = 1;
    for (int i = 0; i <= 100; ++i) {
        const int v = rk_pads_click_velocity((float)i / 100.0f);
        mono &= v <= prev && v >= 1 && v <= 127;
        prev = v;
    }
    CHECK(mono);
    CHECK(rk_pads_click_velocity(0.5f) == 83);
    // Keys: the KEY VEL knob, the accent modifier = 127.
    CHECK(rk_pads_key_velocity(100.0f, 0) == 100 && rk_pads_key_velocity(64.4f, 0) == 64);
    CHECK(rk_pads_key_velocity(40.0f, 1) == 127 && rk_pads_key_velocity(0.0f, 0) == 1);

    // The numpad in the pads' shape: 7 8 9 - on top (pads 13-16), 0 . / * at
    // the bottom (pads 1-4); every key a different pad.
    const RkNumKey order[16] = {RK_NUM_0, RK_NUM_DOT, RK_NUM_SLASH, RK_NUM_STAR, RK_NUM_1, RK_NUM_2,
                                RK_NUM_3, RK_NUM_ENTER, RK_NUM_4, RK_NUM_5, RK_NUM_6, RK_NUM_PLUS,
                                RK_NUM_7, RK_NUM_8, RK_NUM_9, RK_NUM_MINUS};
    const char* labels[16] = {"0", ".", "/", "*", "1", "2", "3", "Ent", "4", "5", "6", "+", "7", "8", "9", "-"};
    int ok = 1, seen = 0;
    for (int pad = 0; pad < 16; ++pad) {
        ok &= rk_pads_key_pad(order[pad]) == pad;
        ok &= strcmp(rk_pads_key_label(pad), labels[pad]) == 0;
        seen |= 1 << rk_pads_key_pad((RkNumKey)pad);
        int row, col;
        rk_pads_cell(pad, &row, &col);
        ok &= rk_pads_pad_at(row, col) == pad;
    }
    CHECK(ok && seen == 0xFFFF);
    CHECK(rk_pads_pad_at(0, 0) == 12 && rk_pads_pad_at(3, 0) == 0 && rk_pads_pad_at(3, 3) == 3 && rk_pads_pad_at(4, 0) == -1);
    CHECK(rk_pads_key_pad(RK_NUM_KEYS) == -1 && rk_pads_key_label(16)[0] == '\0');
    // Defaults: GM drum notes, pads 1-6 record into tracks 1-6.
    CHECK(fw_pads_note(fw_pads_default_word(0)) == 36 && fw_pads_note(fw_pads_default_word(1)) == 38);
    CHECK(fw_pads_note(fw_pads_default_word(2)) == 42 && fw_pads_note(fw_pads_default_word(3)) == 46);
    CHECK(fw_pads_track(fw_pads_default_word(5)) == 6 && fw_pads_track(fw_pads_default_word(6)) == 0);
    int notes = 0, distinct = 1;
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < i; ++j) distinct &= fw_pads_note(fw_pads_default_word(i)) != fw_pads_note(fw_pads_default_word(j));
        notes += fw_pads_note(fw_pads_default_word(i)) >= 35 && fw_pads_note(fw_pads_default_word(i)) <= 81;
    }
    CHECK(distinct && notes == 16);
    printf("    pads: click 127 (top) .. 38 (bottom), KEY VEL / accent 127, numpad 7 8 9 - .. 0 . / * = pads 13-16 .. 1-4\n");
}

// ---------------------------------------------------------------- MIDI

static FwPads* add_pads(FwEngine* e, int* id_out) {
    const int id = fw_graph_add(&e->graph, "PADS", NULL, 0, 2, 0, 0);
    fw_engine_pump(e);
    tu_adopt(e);
    if (id_out) *id_out = id;
    FwNode* n = fw_graph_node(&e->graph, id);
    return n ? (FwPads*)n->m : NULL;
}

void test_pads_midi_map_and_learn(void) {
    tu_engine_classic(&g_pe, 48000); // has an omni-able MIDI-CV ("KEYBOARD") to check claiming
    int id;
    FwPads* p = add_pads(&g_pe, &id);
    CHECK(p != NULL);
    if (!p) return;
    FwMidiCv* kb = (FwMidiCv*)tu_mod(&g_pe, "KEYBOARD");
    tu_set(&kb->m, "CHANNEL", 0); // omni: it would hear channel 10 too

    // Snare note on channel 10 hits pad 2 (index 1): trig2 high, acc2 = velocity.
    tu_route(&g_pe, fw_midi_note_on(10, 38, 90));
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(fw_pads_hits(p, 1) == 1 && fw_pads_last_velocity(p, 1) == 90);
    CHECK(p->m.out[FW_PADS_OUT_TRIG(1)][0] > 5.0f && fabsf(p->m.out[FW_PADS_OUT_ACC(1)][0] - 90.0f / 127.0f * 10.0f) < 1e-4f);
    CHECK(fw_midi_cv_sounding(kb) == -1); // claimed: the synth never heard it
    tu_route(&g_pe, fw_midi_note_off(10, 38));
    // Wrong channel: nothing (and the synth gets it).
    tu_route(&g_pe, fw_midi_note_on(3, 36, 100));
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(fw_pads_hits(p, 0) == 0 && fw_midi_cv_sounding(kb) == 36);
    tu_route(&g_pe, fw_midi_note_off(3, 36));
    // Omni pads: any channel.
    tu_set(&p->m, "CHANNEL", 0);
    tu_route(&g_pe, fw_midi_note_on(3, 36, 64));
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(fw_pads_hits(p, 0) == 1);
    tu_route(&g_pe, fw_midi_note_off(3, 36));
    tu_set(&p->m, "CHANNEL", 10);
    // An unmapped note on the pads' channel isn't claimed.
    tu_route(&g_pe, fw_midi_note_on(10, 60, 100));
    CHECK(fw_midi_cv_sounding(kb) == 60);
    tu_route(&g_pe, fw_midi_note_off(10, 60));

    // MIDI learn: arm pad 5 (index 4), play note 60: it is learned (not a hit),
    // stored as one undo step; then note 60 plays pad 5.
    static RkEdit ed;
    rk_edit_init(&ed, &g_pe.graph, &g_pe.router.learn);
    fw_pads_learn_arm(p, 4);
    CHECK(fw_pads_learning(p) == 4);
    tu_route(&g_pe, fw_midi_note_on(10, 60, 100));
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(fw_pads_hits(p, 4) == 0 && fw_pads_learning(p) == -1);
    int pad = -1, note = -1;
    CHECK(rk_pads_apply_learned(&ed, id, &pad, &note) == 1 && pad == 4 && note == 60);
    CHECK(rk_pads_apply_learned(&ed, id, &pad, &note) == 0); // once
    CHECK(fw_pads_note(fw_data_get(&p->m, 4)) == 60 && fw_pads_track(fw_data_get(&p->m, 4)) == 5);
    tu_route(&g_pe, fw_midi_note_off(10, 60));
    tu_route(&g_pe, fw_midi_note_on(10, 60, 77));
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(fw_pads_hits(p, 4) == 1 && fw_pads_last_velocity(p, 4) == 77);
    tu_route(&g_pe, fw_midi_note_off(10, 60));
    const char* what = NULL;
    CHECK(rk_edit_undo(&ed, &what) == 0 && fw_pads_note(fw_data_get(&p->m, 4)) == 39);
    // Learn hears any channel: a keyboard on channel 3 teaches pad 7 note 70
    // and moves CHANNEL to 3 (two undo steps); then 70 on 3 plays pad 7.
    fw_pads_learn_arm(p, 6);
    tu_route(&g_pe, fw_midi_note_on(3, 70, 100));
    CHECK(fw_midi_cv_sounding(kb) != 70); // learned, not played
    CHECK(rk_pads_apply_learned(&ed, id, &pad, &note) == 1 && pad == 6 && note == 70);
    CHECK(lroundf(fw_param_target_value(&p->m.params[FW_PADS_P_CHANNEL])) == 3);
    tu_route(&g_pe, fw_midi_note_off(3, 70));
    tu_route(&g_pe, fw_midi_note_on(3, 70, 50));
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(fw_pads_hits(p, 6) == 1 && fw_pads_last_velocity(p, 6) == 50);
    tu_route(&g_pe, fw_midi_note_off(3, 70));
    CHECK(rk_edit_undo(&ed, &what) == 0 && lroundf(fw_param_target_value(&p->m.params[FW_PADS_P_CHANNEL])) == 10);
    CHECK(rk_edit_undo(&ed, &what) == 0 && fw_pads_note(fw_data_get(&p->m, 6)) == 41);
    // Omni CHANNEL stays omni.
    tu_set(&p->m, "CHANNEL", 0);
    fw_pads_learn_arm(p, 6);
    tu_route(&g_pe, fw_midi_note_on(5, 71, 100));
    CHECK(rk_pads_apply_learned(&ed, id, &pad, &note) == 1 && note == 71);
    CHECK(lroundf(fw_param_target_value(&p->m.params[FW_PADS_P_CHANNEL])) == 0);
    tu_route(&g_pe, fw_midi_note_off(5, 71));
    rk_edit_undo(&ed, &what);
    tu_set(&p->m, "CHANNEL", 10);
    // The pad menu: learn arms it, a track choice and the default note are undoable.
    RkMenuItem items[RK_MENU_MAX];
    int row, col;
    rk_pads_cell(9, &row, &col);
    const int n = rk_grid_menu(&p->m, FW_GRID_PADS, row, col, items, RK_MENU_MAX);
    CHECK(n == 9 && items[0].action == RK_ACT_PAD_LEARN && items[2].action == RK_ACT_PAD_TRACK && items[2].checked);
    rk_grid_menu_apply(&ed, id, FW_GRID_PADS, row, col, &items[0]);
    CHECK(fw_pads_learning(p) == 9);
    rk_grid_menu_apply(&ed, id, FW_GRID_PADS, row, col, &items[0]); // again: cancel
    CHECK(fw_pads_learning(p) == -1);
    rk_grid_menu_apply(&ed, id, FW_GRID_PADS, row, col, &items[5]); // track 3
    CHECK(fw_pads_track(fw_data_get(&p->m, 9)) == 3 && fw_pads_note(fw_data_get(&p->m, 9)) == 50);
    CHECK(rk_edit_undo(&ed, &what) == 0 && fw_pads_track(fw_data_get(&p->m, 9)) == 0);
    // The mapping is part of the patch.
    char* text = fw_patch_save_text(&g_pe);
    CHECK(text && strstr(text, "PADS") && strstr(text, "data "));
    fw_free(text);
    rk_edit_free(&ed);
    printf("    pads MIDI: notes on CHANNEL (omni too) hit their pads and are claimed; learn + undo; pad menu\n");
}

// ---------------------------------------------------------------- note repeat

// Drive one PADS module by hand: a clock of `period` samples (1 ms pulses),
// reset with the first edge, pad 1 pressed at block `press_block` and
// released at `release_block`. Returns the trig1 rising edges (sample numbers).
static int run_repeat(int repeat, int64_t period, int press_block, int release_block, int64_t* edges, int max) {
    static FwPads p;
    fw_pads_init(&p, "PADS", 48000.0f);
    fw_param_set_value(&p.m.params[FW_PADS_P_REPEAT], (float)repeat);
    static float clk[FW_BLOCK], rst[FW_BLOCK];
    p.m.in[FW_PADS_IN_CLOCK] = clk;
    p.m.in[FW_PADS_IN_RESET] = rst;
    int n = 0;
    float last = 0.0f;
    for (int b = 0; b < release_block + 40; ++b) {
        for (int s = 0; s < FW_BLOCK; ++s) {
            const int64_t t = (int64_t)b * FW_BLOCK + s;
            clk[s] = t % period < 48 ? 10.0f : 0.0f;
            rst[s] = t < 48 ? 10.0f : 0.0f;
        }
        if (b == press_block) fw_pads_press(&p, 0, 100);
        if (b == release_block) fw_pads_release(&p, 0);
        p.m.cls->process(&p.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const float v = p.m.out[FW_PADS_OUT_TRIG(0)][s];
            if (v > 5.0f && last <= 5.0f && n < max) edges[n++] = (int64_t)b * FW_BLOCK + s;
            last = v;
        }
    }
    return n;
}

void test_pads_note_repeat(void) {
    // 120 BPM 16ths at 48 kHz = 6000 samples; and 4800 (150 BPM). Every rate:
    // the press hits at once, then every grid point of the rate (counted
    // from the reset, so aligned to the beat) while held, skipping one
    // closer than half an interval to the press.
    const int64_t periods[2] = {6000, 4800};
    const char* names[7] = {"", "1/8", "1/16", "1/32", "1/8T", "1/16T", "1/32T"};
    int all_ok = 1;
    for (int pi = 0; pi < 2; ++pi) {
        const int64_t P = periods[pi];
        for (int rep = FW_PADS_REPEAT_8; rep <= FW_PADS_REPEAT_32T; ++rep) {
            const int press_block = 300, release_block = 1500; // press at 19200 samples, release at 96000
            int64_t got[256];
            const int n = run_repeat(rep, P, press_block, release_block, got, 256);
            const int64_t press = (int64_t)press_block * FW_BLOCK, release = (int64_t)release_block * FW_BLOCK;
            const int64_t interval = fw_pads_repeat_units(rep) * P / 6; // exact for these periods
            int64_t want[256];
            int m = 0;
            want[m++] = press;
            for (int64_t g = 0; g < release; g += interval)
                if (g > press && g - want[m - 1] >= interval / 2) want[m++] = g;
            int ok = n == m;
            for (int i = 0; ok && i < m; ++i) ok = got[i] == want[i];
            if (!ok) printf("    repeat %s at %lld: %d hits, expected %d (first %lld / %lld, second %lld / %lld)\n", names[rep],
                            (long long)P, n, m, n > 0 ? (long long)got[0] : -1LL, (long long)want[0],
                            n > 1 ? (long long)got[1] : -1LL, m > 1 ? (long long)want[1] : -1LL);
            all_ok &= ok;
        }
    }
    CHECK(all_ok);
    // Off: one hit per press, however long it is held.
    int64_t got[16];
    CHECK(run_repeat(FW_PADS_REPEAT_OFF, 6000, 300, 1500, got, 16) == 1);
    // No clock: no repeats (a 10-minute period never reaches a second edge).
    CHECK(run_repeat(FW_PADS_REPEAT_16, 48000LL * 600, 300, 1500, got, 16) == 1);
    printf("    note repeat: 1/8 1/16 1/32 and triplets land on the clock grid to the sample (6000 and 4800-sample 16ths)\n");
}

// ---------------------------------------------------------------- live record

static FwPads* g_rp;
static int g_rp_id;

// The default beat + PADS clocked from its CLOCK. Swing straight; track 2
// (snare) cleared, so recorded hits are easy to see.
static FwDrumSeq* record_rig(RkEdit* ed) {
    tu_engine_default(&g_pe, 48000);
    FwGraph* g = &g_pe.graph;
    g_rp_id = fw_graph_add(g, "PADS", NULL, 0, 2, 0, 0);
    const int clock = tu_id(&g_pe, "CLOCK");
    fw_graph_connect_named(g, clock, "16th", g_rp_id, "clock");
    fw_graph_connect_named(g, clock, "reset", g_rp_id, "reset");
    fw_engine_pump(&g_pe);
    tu_adopt(&g_pe);
    g_rp = (FwPads*)fw_graph_node(g, g_rp_id)->m;
    tu_set(&g_rp->m, "RECORD", 1);
    FwDrumSeq* d = (FwDrumSeq*)tu_mod(&g_pe, "DRUMS");
    tu_set(&d->m, "SWING", 0.5f);
    for (int pat = 0; pat < FW_SEQ_PATTERNS; ++pat) fw_data_set(&d->m, pat * FW_DSEQ_TRACKS + 1, 0u);
    tu_set(tu_mod(&g_pe, "CLOCK"), "RUN", 1);
    rk_edit_init(ed, g, &g_pe.router.learn);
    return d;
}

// Render until the PADS transport is `frac` into bar step `step`.
static void render_to(int64_t step, double frac) {
    for (int i = 0; i < 20000; ++i) {
        const FwSeqTransport* t = &g_rp->tr;
        if (t->bar_step == step && t->period > 0 && (double)(t->now - t->last_edge) >= frac * (double)t->period) return;
        fw_engine_render(&g_pe, g_st, FW_BLOCK);
    }
}

static int record_one(RkEdit* ed, int pad, int vel, RkPadsRecorded* rec) {
    fw_pads_press(g_rp, pad, vel);
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    fw_pads_release(g_rp, pad);
    FwPadsEvent ev;
    int written = 0;
    while (fw_pads_next_event(g_rp, &ev)) written += rk_pads_record(ed, g_rp_id, &ev, rec);
    return written;
}

void test_pads_live_record(void) {
    // The quantizer alone: nearest step, or the step sounding; swing moves
    // the off-beat steps late exactly as the DRUM SEQ plays them.
    CHECK(rk_pads_record_step(4.3, 0.5f, 1) == 4 && rk_pads_record_step(4.6, 0.5f, 1) == 5);
    CHECK(rk_pads_record_step(4.5, 0.5f, 1) == 4); // a tie goes early
    CHECK(rk_pads_record_step(4.6, 0.5f, 0) == 4 && rk_pads_record_step(4.99, 0.5f, 0) == 4);
    CHECK(rk_pads_record_step(0.2, 0.5f, 1) == 0 && rk_pads_record_step(15.8, 0.5f, 1) == 16);
    // SWING 75%: step 5 sounds at 5.5.
    CHECK(rk_pads_record_step(5.3, 0.75f, 1) == 5 && rk_pads_record_step(4.8, 0.75f, 1) == 5);
    CHECK(rk_pads_record_step(4.7, 0.75f, 1) == 4); // 4.7: 0.7 from 4, 0.8 from 5.5
    CHECK(rk_pads_record_step(5.3, 0.75f, 0) == 4 && rk_pads_record_step(5.6, 0.75f, 0) == 5);

    static RkEdit ed;
    FwDrumSeq* d = record_rig(&ed);
    const int pat = rk_seq_pattern(&d->m);
    const int word = pat * FW_DSEQ_TRACKS + 1;

    // QUANTIZE on: a snare hit (pad 2) late in step 4 lands on step 5, accented
    // (velocity 120); recorded before step 5 played, it is skipped once there.
    render_to(4, 0.7);
    RkPadsRecorded rec = {0};
    CHECK(record_one(&ed, 1, 120, &rec) == 1);
    CHECK(rec.track == 1 && rec.step == 5 && rec.accent && rec.skipped && rec.pattern == pat);
    CHECK(fw_data_get(&d->m, word) == (1u << 5 | 1u << 21));
    const unsigned hits0 = fw_drum_seq_hits(d, 1);
    render_to(6, 0.1);
    CHECK(fw_drum_seq_hits(d, 1) == hits0); // no double hit: heard live already
    render_to(21, 0.1); // the next bar's step 5 (bar steps keep counting)
    CHECK(fw_drum_seq_hits(d, 1) == hits0 + 1); // ... plays it
    // Undo takes it out.
    const char* what = NULL;
    CHECK(rk_edit_undo(&ed, &what) == 0 && fw_data_get(&d->m, word) == 0u);

    // QUANTIZE off: the same late hit goes to the step sounding (step 8 of the
    // next bar here: 24 % 16), soft (no accent), and is not skipped.
    tu_set(&g_rp->m, "QUANTIZE", 0);
    render_to(24, 0.7);
    CHECK(record_one(&ed, 1, 80, &rec) == 1);
    CHECK(rec.step == 8 && !rec.accent && !rec.skipped && fw_data_get(&d->m, word) == 1u << 8);

    // A take: hits inside one rk_edit_data_begin / end are one undo step.
    tu_set(&g_rp->m, "QUANTIZE", 1);
    rk_edit_data_begin(&ed, "record pads");
    render_to(26, 0.2);
    record_one(&ed, 1, 100, &rec);
    render_to(28, 0.1);
    record_one(&ed, 1, 100, &rec);
    rk_edit_data_end(&ed);
    CHECK(fw_data_get(&d->m, word) == (1u << 8 | 1u << 10 | 1u << 12));
    CHECK(rk_edit_undo(&ed, &what) == 0 && fw_data_get(&d->m, word) == 1u << 8);

    // A pad without a track, or with the clock stopped: nothing written.
    CHECK(record_one(&ed, 12, 100, &rec) == 0);
    tu_set(tu_mod(&g_pe, "CLOCK"), "RUN", 0);
    for (int i = 0; i < 400; ++i) fw_engine_render(&g_pe, g_st, FW_BLOCK); // > 2 step periods
    CHECK(record_one(&ed, 1, 100, &rec) == 0);
    rk_edit_free(&ed);
    printf("    live record: nearest step / step playing, swing-aware, accent from velocity, skip-once, undo per take\n");
}

// Render until the DRUM SEQ's own transport is `frac` into bar step `step`.
static void render_dseq_to(FwDrumSeq* d, int64_t step, double frac) {
    for (int i = 0; i < 20000; ++i) {
        const FwSeqTransport* t = &d->tr;
        if (t->bar_step == step && t->period > 0 && (double)(t->now - t->last_edge) >= frac * (double)t->period) return;
        fw_engine_render(&g_pe, g_st, FW_BLOCK);
    }
}

void test_pads_record_without_clock(void) {
    // The way it gets patched in practice: PADS with no clock cable (or one
    // from another CLOCK). RECORD still works: the hit goes where the DRUM
    // SEQ is, and a hit that can't be placed says why.
    static RkEdit ed;
    tu_engine_default(&g_pe, 48000);
    FwGraph* g = &g_pe.graph;
    g_rp_id = fw_graph_add(g, "PADS", NULL, 0, 2, 0, 0);
    fw_engine_pump(&g_pe);
    tu_adopt(&g_pe);
    g_rp = (FwPads*)fw_graph_node(g, g_rp_id)->m;
    tu_set(&g_rp->m, "RECORD", 1);
    FwDrumSeq* d = (FwDrumSeq*)tu_mod(&g_pe, "DRUMS");
    tu_set(&d->m, "SWING", 0.5f);
    const int word = rk_seq_pattern(&d->m) * FW_DSEQ_TRACKS + 1;
    for (int pat = 0; pat < FW_SEQ_PATTERNS; ++pat) fw_data_set(&d->m, pat * FW_DSEQ_TRACKS + 1, 0u);
    tu_set(tu_mod(&g_pe, "CLOCK"), "RUN", 1);
    rk_edit_init(&ed, g, &g_pe.router.learn);

    RkPadsRecorded rec = {0};
    render_dseq_to(d, 4, 0.2);
    CHECK(record_one(&ed, 1, 100, &rec) == 1 && rec.reason == RK_REC_WRITTEN && rec.step == 4);
    render_dseq_to(d, 6, 0.8);
    CHECK(record_one(&ed, 1, 100, &rec) == 1 && rec.step == 7);
    CHECK(fw_data_get(&d->m, word) == (1u << 4 | 1u << 7));

    // Clocked from a second CLOCK (another tempo, its own bar count): the
    // DRUM SEQ's position still decides.
    const int clk2 = fw_graph_add(g, "CLOCK", NULL, 30, 2, 0, 0);
    fw_graph_connect_named(g, clk2, "16th", g_rp_id, "clock");
    fw_engine_pump(&g_pe);
    tu_adopt(&g_pe);
    tu_set(fw_graph_node(g, clk2)->m, "BPM", 97);
    tu_set(fw_graph_node(g, clk2)->m, "RUN", 1);
    render_dseq_to(d, 9, 0.1);
    render_dseq_to(d, 10, 0.1);
    CHECK(record_one(&ed, 1, 100, &rec) == 1 && rec.step == 10);

    // A pad with no track, and the clock stopped: nothing, with the reason.
    CHECK(record_one(&ed, 12, 100, &rec) == 0 && rec.reason == RK_REC_NO_TRACK);
    tu_set(tu_mod(&g_pe, "CLOCK"), "RUN", 0);
    for (int i = 0; i < 400; ++i) fw_engine_render(&g_pe, g_st, FW_BLOCK);
    CHECK(record_one(&ed, 1, 100, &rec) == 0 && rec.reason == RK_REC_NOT_RUNNING);
    CHECK(strstr(rk_pads_rec_reason_text(RK_REC_NOT_RUNNING), "isn't running") != NULL);
    rk_edit_free(&ed);
    printf("    live record without a PADS clock (or from another CLOCK): placed by the DRUM SEQ's position; misses say why\n");
}

// One RECORD pass (switch on ... switch off) is one undo step, however many
// frames it spans; the next pass is another; an edit in between splits one.
static int service_hit(RkEdit* ed, RkPadsTake* t, int pad, int vel) {
    fw_pads_press(g_rp, pad, vel);
    fw_engine_render(&g_pe, g_st, FW_BLOCK);
    fw_pads_release(g_rp, pad);
    return rk_pads_service(ed, t, g_rp_id, NULL, NULL, NULL);
}

void test_pads_record_pass_undo(void) {
    static RkEdit ed;
    FwDrumSeq* d = record_rig(&ed); // RECORD is on: pass 1 starts at the first call
    const int word = rk_seq_pattern(&d->m) * FW_DSEQ_TRACKS + 1;
    RkPadsTake take = {0};
    const int steps_before = ed.undo.n_undo;

    // Pass 1: three hits in three different frames, frames without hits between.
    render_to(2, 0.1);
    CHECK(service_hit(&ed, &take, 1, 100) == 1);
    render_to(5, 0.1);
    CHECK(rk_pads_service(&ed, &take, g_rp_id, NULL, NULL, NULL) == 0); // a frame with nothing
    CHECK(service_hit(&ed, &take, 1, 100) == 1);
    render_to(9, 0.1);
    CHECK(service_hit(&ed, &take, 1, 120) == 1);
    CHECK(fw_data_get(&d->m, word) == (1u << 2 | 1u << 5 | 1u << 9 | 1u << 25));
    CHECK(ed.undo.n_undo == steps_before + 1); // one step for the pass
    // Disarm: hits go nowhere. Arm again: pass 2, its own step.
    tu_set(&g_rp->m, "RECORD", 0);
    render_to(11, 0.1);
    CHECK(service_hit(&ed, &take, 1, 100) == 0);
    tu_set(&g_rp->m, "RECORD", 1);
    render_to(12, 0.1);
    CHECK(service_hit(&ed, &take, 1, 100) == 1);
    render_to(14, 0.1);
    CHECK(service_hit(&ed, &take, 1, 100) == 1);
    CHECK(ed.undo.n_undo == steps_before + 2);
    // Ctrl+Z: pass 2 goes (both hits), pass 1 stays; again: pass 1 goes.
    const char* what = NULL;
    CHECK(rk_edit_undo(&ed, &what) == 0 && strcmp(what, "record pads") == 0);
    CHECK(fw_data_get(&d->m, word) == (1u << 2 | 1u << 5 | 1u << 9 | 1u << 25));
    CHECK(rk_edit_undo(&ed, &what) == 0 && fw_data_get(&d->m, word) == 0u);
    CHECK(rk_edit_redo(&ed, &what) == 0 && fw_data_get(&d->m, word) == (1u << 2 | 1u << 5 | 1u << 9 | 1u << 25));
    rk_edit_undo(&ed, &what);

    // A knob turned in the middle of a pass: the hits after it are a new step
    // (undo stays in order: hits, knob, hits).
    tu_set(&g_rp->m, "RECORD", 0);
    rk_pads_service(&ed, &take, g_rp_id, NULL, NULL, NULL);
    tu_set(&g_rp->m, "RECORD", 1);
    render_to(18, 0.1);
    service_hit(&ed, &take, 1, 100);
    const int n0 = ed.undo.n_undo;
    rk_edit_param_set(&ed, g_rp_id, FW_PADS_P_KEY_VEL, 0.5f);
    render_to(20, 0.1);
    service_hit(&ed, &take, 1, 100);
    CHECK(ed.undo.n_undo == n0 + 2);
    rk_edit_free(&ed);
    printf("    record pass: 3 hits over many frames = 1 undo step; the next pass another; redo too\n");
}

// ---------------------------------------------------------------- pad faces

void test_pads_labels(void) {
    tu_engine_default(&g_pe, 48000);
    FwGraph* g = &g_pe.graph;
    const int id = fw_graph_add(g, "PADS", NULL, 0, 2, 0, 0);
    fw_graph_connect_named(g, id, "trig1", tu_id(&g_pe, "KICK"), "trig");
    fw_graph_connect_named(g, id, "trig3", tu_id(&g_pe, "HAT"), "accent"); // an input takes one cable: closed stays the DRUM SEQ's
    fw_graph_connect_named(g, id, "trig4", tu_id(&g_pe, "HAT"), "open");
    fw_graph_connect_named(g, id, "trig4", tu_id(&g_pe, "VCO"), "fm");
    FwPads* p = (FwPads*)fw_graph_node(g, id)->m;
    fw_data_set(&p->m, 9, fw_pads_word(50, 3)); // pad 10: no jack, records into track 3 (closed hat)
    char buf[48];
    rk_pads_label(g, id, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "KICK") == 0);
    rk_pads_label(g, id, 2, buf, sizeof buf);
    CHECK(strcmp(buf, "HAT accent") == 0);
    rk_pads_label(g, id, 3, buf, sizeof buf);
    CHECK(strcmp(buf, "HAT open +1") == 0);
    rk_pads_label(g, id, 1, buf, sizeof buf); // unpatched pad 2: its track (2, the snare)
    CHECK(strcmp(buf, "T2 SNARE") == 0);
    rk_pads_label(g, id, 9, buf, sizeof buf);
    CHECK(strcmp(buf, "T3 HAT closed") == 0);
    rk_pads_label(g, id, 15, buf, sizeof buf);
    CHECK(buf[0] == '\0');
    printf("    pad faces: \"KICK\", \"HAT accent\", \"HAT open +1\", \"T3 HAT closed\" (no jack: its DRUM SEQ track)\n");
}
