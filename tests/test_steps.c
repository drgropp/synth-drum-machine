// Milestone 5 step grids (src/rack/steps.c): hit-testing a cell, clicks and
// drags (one undo step each), the right-click menus, the playhead, and
// sequencer data surviving save / load.

#include <string.h>

#include "dsp/drum_seq.h"
#include "dsp/step_seq.h"
#include "engine/alloc.h"
#include "rack/edit.h"
#include "rack/steps.h"
#include "rack/view.h"
#include "test.h"
#include "tu_engine.h"

static FwEngine g_sa, g_sb;

static const FwPanelWidget* grid_of(const FwNode* n) {
    const FwPanelLayout* p = rk_panel(n->type);
    for (int k = 0; k < p->n; ++k)
        if (p->w[k].kind == FW_W_GRID) return &p->w[k];
    return NULL;
}

static RkVec cell_centre(const FwPanelWidget* w, int row, int col) {
    float x, y, wd, ht;
    rk_grid_cell_rect(w, row, col, &x, &y, &wd, &ht);
    return (RkVec){x + wd / 2, y + ht / 2};
}

void test_steps_grid_edit_undo(void) {
    tu_engine_default(&g_sa, 48000);
    FwGraph* g = &g_sa.graph;
    RkEdit e;
    rk_edit_init(&e, g, &g_sa.router.learn);
    const int ds = tu_id(&g_sa, "DRUMS"), ss = tu_id(&g_sa, "BASS SEQ");
    FwNode* dn = fw_graph_node(g, ds);
    FwNode* sn = fw_graph_node(g, ss);
    const FwPanelWidget* dg = grid_of(dn);
    const FwPanelWidget* sg = grid_of(sn);
    CHECK(dg && sg && dg->index == FW_GRID_DRUM_SEQ && sg->index == FW_GRID_STEP_SEQ);

    // Every cell's centre hits that cell (zoom 1 and 2).
    const float zooms[2] = {1.0f, 2.0f};
    int ok = 1;
    for (int z = 0; z < 2; ++z) {
        RkView v;
        rk_view_init(&v, (RkRect){0, 0, 1600, 900});
        v.zoom = zooms[z];
        const RkRect r = rk_node_rect(dn);
        v.x = r.x, v.y = r.y;
        for (int row = 0; row < FW_DSEQ_TRACKS; ++row)
            for (int col = 0; col < RK_GRID_COLS; ++col) {
                const RkVec c = cell_centre(dg, row, col);
                const RkHit h = rk_hit(g, &v, rk_to_screen(&v, (RkVec){r.x + c.x, r.y + c.y}));
                ok &= h.kind == RK_HIT_GRID && h.node == ds && h.row == row && h.col == col;
            }
    }
    CHECK(ok);

    // Drum grid: press an empty cell (turns on) and drag across: one undo step.
    const uint64_t h0 = rk_patch_hash(g, &g_sa.router.learn);
    const uint32_t snare0 = fw_data_get(dn->m, 1); // pattern A, track 2
    CHECK(!(snare0 & 1u << 5));
    const int paint = rk_grid_press(&e, ds, dg, 1, 5, 0);
    rk_grid_drag(&e, ds, dg, 1, 6, 0, paint);
    rk_grid_drag(&e, ds, dg, 1, 7, 0, paint);
    rk_grid_release(&e);
    CHECK(paint == 1 && fw_data_get(dn->m, 1) == (snare0 | 0xE0u));
    CHECK(rk_patch_hash(g, &g_sa.router.learn) != h0);
    const char* what = NULL;
    CHECK(rk_edit_undo(&e, &what) == 0 && fw_data_get(dn->m, 1) == snare0);
    CHECK(rk_patch_hash(g, &g_sa.router.learn) == h0);
    CHECK(rk_edit_redo(&e, &what) == 0 && fw_data_get(dn->m, 1) == (snare0 | 0xE0u));
    // Pressing an "on" cell paints off (and clears its accent).
    const uint32_t kick0 = fw_data_get(dn->m, 0); // step 0 on and accented
    CHECK((kick0 & 1u) && (kick0 & 1u << 16));
    CHECK(rk_grid_press(&e, ds, dg, 0, 0, 0) == 0);
    rk_grid_release(&e);
    CHECK(!(fw_data_get(dn->m, 0) & (1u | 1u << 16)));
    rk_edit_undo(&e, NULL);
    CHECK(fw_data_get(dn->m, 0) == kick0);

    // The grid edits the pattern the PATTERN knob selects.
    rk_edit_param_set(&e, ds, FW_DSEQ_P_PATTERN, 1.0f); // D
    CHECK(rk_seq_pattern(dn->m) == 3);
    rk_grid_press(&e, ds, dg, 4, 3, 0);
    rk_grid_release(&e);
    CHECK(fw_data_get(dn->m, 3 * FW_DSEQ_TRACKS + 4) == 1u << 3);
    rk_edit_undo(&e, NULL);
    rk_edit_undo(&e, NULL);
    CHECK(rk_seq_pattern(dn->m) == 0 && fw_data_get(dn->m, 3 * FW_DSEQ_TRACKS + 4) == 0);

    // Drum menu: mute, length, track probability, accent.
    RkMenuItem items[RK_MENU_MAX];
    const int ni = rk_grid_menu(dn->m, FW_GRID_DRUM_SEQ, 2, 11, items, RK_MENU_MAX);
    CHECK(ni >= 8);
    int mute = -1, len = -1, prob50 = -1, acc = -1;
    for (int i = 0; i < ni; ++i) {
        if (items[i].action == RK_ACT_MUTE) mute = i;
        if (items[i].action == RK_ACT_LENGTH && items[i].value == 12) len = i;
        if (items[i].action == RK_ACT_TRACK_PROB && items[i].value == 50) prob50 = i;
        if (items[i].action == RK_ACT_ACCENT) acc = i;
    }
    CHECK(mute >= 0 && len >= 0 && prob50 >= 0 && acc >= 0);
    rk_grid_menu_apply(&e, ds, FW_GRID_DRUM_SEQ, 2, 11, &items[mute]);
    rk_grid_menu_apply(&e, ds, FW_GRID_DRUM_SEQ, 2, 11, &items[len]);
    rk_grid_menu_apply(&e, ds, FW_GRID_DRUM_SEQ, 2, 11, &items[prob50]);
    rk_grid_menu_apply(&e, ds, FW_GRID_DRUM_SEQ, 2, 11, &items[acc]); // accenting step 11 turns it on
    const uint32_t set = fw_data_get(dn->m, FW_DSEQ_SETTINGS + 2);
    CHECK(fw_dseq_muted(set) && fw_dseq_len(set) == 12 && fw_dseq_prob(set) == 50);
    CHECK((fw_data_get(dn->m, 2) & (1u << 11 | 1u << 27)) == (1u << 11 | 1u << 27));
    const RkCellView cv = rk_grid_cell_view(dn->m, FW_GRID_DRUM_SEQ, 2, 13);
    CHECK(cv.muted && !cv.in_length && cv.prob == 50);
    for (int i = 0; i < 4; ++i) rk_edit_undo(&e, NULL);
    CHECK(fw_data_get(dn->m, FW_DSEQ_SETTINGS + 2) == fw_dseq_settings(16, 0, 100));

    // Step grid: the pitch row sets the pitch from the height; toggles; menu.
    float x, y, wd, ht;
    rk_grid_cell_rect(sg, 0, 4, &x, &y, &wd, &ht);
    rk_grid_press(&e, ss, sg, 0, 4, y + 0.5f); // the top: +24
    rk_grid_drag(&e, ss, sg, 0, 5, y + ht * 0.5f, 1); // the middle: 0
    rk_grid_release(&e);
    CHECK(fw_step_pitch(fw_data_get(sn->m, 4)) == 24 && fw_step_pitch(fw_data_get(sn->m, 5)) == 0);
    CHECK(rk_grid_pitch_at(sg, y + ht - 0.5f) == -24);
    rk_edit_undo(&e, NULL);
    CHECK(fw_step_pitch(fw_data_get(sn->m, 4)) == 7);
    // Toggle the slide on step 0 and the gate off on step 3.
    CHECK(rk_grid_press(&e, ss, sg, 3, 0, 0) == 1);
    rk_grid_release(&e);
    CHECK(rk_grid_press(&e, ss, sg, 1, 3, 0) == 0);
    rk_grid_release(&e);
    CHECK(fw_step_slide(fw_data_get(sn->m, 0)) && !fw_step_gate(fw_data_get(sn->m, 3)));
    const int ns = rk_grid_menu(sn->m, FW_GRID_STEP_SEQ, 1, 6, items, RK_MENU_MAX);
    int r3 = -1, p25 = -1;
    for (int i = 0; i < ns; ++i) {
        if (items[i].action == RK_ACT_RATCHET && items[i].value == 3) r3 = i;
        if (items[i].action == RK_ACT_PROB && items[i].value == 25) p25 = i;
    }
    CHECK(r3 >= 0 && p25 >= 0);
    rk_grid_menu_apply(&e, ss, FW_GRID_STEP_SEQ, 1, 6, &items[r3]);
    rk_grid_menu_apply(&e, ss, FW_GRID_STEP_SEQ, 1, 6, &items[p25]);
    const uint32_t w6 = fw_data_get(sn->m, 6);
    CHECK(fw_step_ratchet(w6) == 3 && fw_step_prob(w6) == 25 && fw_step_pitch(w6) == 0);
    CHECK(rk_grid_menu(sn->m, FW_GRID_STEP_SEQ, 1, 6, items, RK_MENU_MAX) == ns && items[r3].checked);

    // Save / load: every data word comes back.
    char* text = fw_patch_save_text(&g_sa);
    tu_engine_empty(&g_sb, 48000);
    FwPatchLoadInfo info;
    CHECK(text && fw_patch_load_text(&g_sb, text, &info) == 0 && info.skipped == 0);
    FwModule* d2 = tu_mod(&g_sb, "DRUMS");
    FwModule* s2 = tu_mod(&g_sb, "BASS SEQ");
    int same = d2 && s2;
    for (int i = 0; same && i < FW_DSEQ_WORDS; ++i) same &= fw_data_get(d2, i) == fw_data_get(dn->m, i);
    for (int i = 0; same && i < FW_SSEQ_WORDS; ++i) same &= fw_data_get(s2, i) == fw_data_get(sn->m, i);
    CHECK(same);
    fw_free(text);

    // Undo everything: back to the patch as loaded.
    while (rk_edit_undo(&e, NULL) == 0) {
    }
    CHECK(rk_patch_hash(g, &g_sa.router.learn) == h0);
    rk_edit_free(&e);

    // The playhead follows the sequencer.
    static float buf[2 * 4096];
    CHECK(rk_grid_playhead(dn->m, FW_GRID_DRUM_SEQ, 0) == -1);
    fw_engine_render(&g_sa, buf, 4096);
    for (int t = 0; t < 7; ++t) fw_engine_render(&g_sa, buf, 4096); // ~0.68 s: step 5 at 124 BPM
    const int ph = rk_grid_playhead(dn->m, FW_GRID_DRUM_SEQ, 0);
    printf("    after 0.68 s at 124 BPM the drum grid lights step %d\n", ph);
    CHECK(ph == 5);
}
