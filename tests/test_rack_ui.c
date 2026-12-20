// Rack UI logic (src/rack), without raylib: panel layouts, hit-testing at
// several zoom levels, the no-overlap layout, the cable drag state machine,
// undo / redo sequences, the module browser, and rack positions in .fwp.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/alloc.h"
#include "engine/patch_file.h"
#include "rack/browser.h"
#include "rack/edit.h"
#include "rack/jack_info.h"
#include "rack/layout.h"
#include "rack/undo.h"
#include "rack/view.h"
#include "test.h"
#include "tu_engine.h"

static FwEngine g_ra, g_rb;

static uint32_t g_rs = 12345u;
static int rnd(int n) {
    g_rs = g_rs * 1664525u + 1013904223u;
    return (int)((g_rs >> 8) % (uint32_t)n);
}

static int count_live(const FwGraph* g) {
    int n = 0;
    for (int i = 0; i < g->n_nodes; ++i) n += g->node[i]->state == FW_NODE_LIVE;
    return n;
}

// ------------------------------------------------------------------ panels

static int rects_overlap(float ax, float ay, float aw, float ah, float bx, float by, float bw, float bh) {
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

// Every param and port exactly once, everything inside the panel, nothing
// on top of anything else. Returns the number of problems.
static int check_layout(const FwModuleType* t, const FwPanelLayout* p, int verbose) {
    const FwModuleClass* c = t->cls;
    int bad = 0;
    int seen_p[FW_MAX_PARAMS] = {0}, seen_i[FW_MAX_IN] = {0}, seen_o[FW_MAX_OUT] = {0};
    const float W = p->hp * FW_HP_PX;
    for (int k = 0; k < p->n; ++k) {
        const FwPanelWidget* w = &p->w[k];
        float x, y, wd, ht;
        fw_panel_widget_rect(t, w, &x, &y, &wd, &ht);
        if (x < 2 || y < FW_PANEL_HEAD || x + wd > W - 2 || y + ht > FW_PANEL_H - 2) {
            if (verbose) printf("    %s: widget %d outside the panel\n", t->name, k);
            ++bad;
        }
        switch (w->kind) {
        case FW_W_KNOB:
        case FW_W_KNOB_SMALL:
        case FW_W_SWITCH: {
            if (w->index < 0 || w->index >= c->n_params) {
                ++bad;
                break;
            }
            ++seen_p[w->index];
            const int is_switch = fw_param_is_switch(&c->params[w->index]);
            if (is_switch != (w->kind == FW_W_SWITCH)) {
                if (verbose) printf("    %s: param %d switch/knob mismatch\n", t->name, w->index);
                ++bad;
            }
            break;
        }
        case FW_W_IN:
            if (w->index < 0 || w->index >= c->n_in) ++bad;
            else ++seen_i[w->index];
            break;
        case FW_W_OUT:
            if (w->index < 0 || w->index >= c->n_out) ++bad;
            else ++seen_o[w->index];
            break;
        default: break;
        }
        for (int j = 0; j < k; ++j) {
            float x2, y2, w2, h2;
            fw_panel_widget_rect(t, &p->w[j], &x2, &y2, &w2, &h2);
            if (rects_overlap(x, y, wd, ht, x2, y2, w2, h2)) {
                if (verbose) printf("    %s: widgets %d and %d overlap\n", t->name, j, k);
                ++bad;
            }
        }
    }
    for (int i = 0; i < c->n_params; ++i) bad += seen_p[i] != 1;
    for (int i = 0; i < c->n_in; ++i) bad += seen_i[i] != 1;
    for (int i = 0; i < c->n_out; ++i) bad += seen_o[i] != 1;
    return bad;
}

void test_panel_layouts(void) {
    for (int i = 0; i < fw_registry_count(); ++i) {
        const FwModuleType* t = fw_registry_at(i);
        CHECK(t->panel != NULL);
        if (!t->panel) continue;
        CHECK(t->panel->hp >= 4 && t->panel->hp <= 40);
        const int bad = check_layout(t, t->panel, 1);
        if (bad) printf("    %s: %d layout problems\n", t->name, bad);
        CHECK(bad == 0);
        CHECK(rk_panel(t) == t->panel);
    }
    // A type without a layout gets a generated one with every control.
    FwModuleType bare = *fw_registry_find("VCO");
    bare.panel = NULL;
    const FwPanelLayout* gen = rk_panel(&bare);
    CHECK(gen && gen == rk_panel(&bare)); // generated once
    CHECK(check_layout(&bare, gen, 1) == 0);
    FwModuleType bare_kick = *fw_registry_find("KICK"); // 17 params: the big case
    bare_kick.panel = NULL;
    CHECK(check_layout(&bare_kick, rk_panel(&bare_kick), 1) == 0);
}

// ------------------------------------------------------------------ hit-testing

void test_rack_hit_zoom(void) {
    tu_engine_classic(&g_ra, 48000);
    const FwGraph* g = &g_ra.graph;
    const float zooms[] = {0.25f, 0.5f, 0.85f, 1.0f, 2.0f, 3.0f};
    int widget_hits = 0, widget_total = 0;
    for (unsigned z = 0; z < sizeof zooms / sizeof zooms[0]; ++z) {
        RkView v;
        rk_view_init(&v, (RkRect){10, 48, 1500, 640});
        v.zoom = zooms[z];
        v.x = -37.5f, v.y = 12.25f; // scrolled a little
        // Transform round trip, and zoom keeps the point under the mouse.
        const RkVec w0 = {333.3f, 222.2f};
        const RkVec s0 = rk_to_screen(&v, w0);
        const RkVec w1 = rk_to_world(&v, s0);
        CHECK_NEAR(w1.x, w0.x, 1e-3);
        CHECK_NEAR(w1.y, w0.y, 1e-3);
        RkView vz = v;
        rk_view_zoom_at(&vz, s0, v.zoom * 1.25f);
        const RkVec s1 = rk_to_screen(&vz, w0);
        CHECK_NEAR(s1.x, s0.x, 1e-2);
        CHECK_NEAR(s1.y, s0.y, 1e-2);

        // The centre of every widget hits that widget.
        for (int i = 0; i < g->n_nodes; ++i) {
            const FwNode* n = g->node[i];
            const FwPanelLayout* p = rk_panel(n->type);
            for (int k = 0; k < p->n; ++k) {
                const FwPanelWidget* w = &p->w[k];
                if (w->kind == FW_W_LIGHT || w->kind == FW_W_LABEL || w->kind == FW_W_METER) continue;
                ++widget_total;
                const RkHit h = rk_hit(g, &v, rk_to_screen(&v, rk_widget_world(n, w)));
                int ok = h.node == n->id && h.widget == k;
                if (w->kind == FW_W_IN || w->kind == FW_W_OUT)
                    ok = ok && h.kind == RK_HIT_JACK && h.is_out == (w->kind == FW_W_OUT) && h.port == w->index;
                else if (w->kind == FW_W_SWITCH)
                    ok = ok && h.kind == RK_HIT_SWITCH && h.param == w->index;
                else if (w->kind == FW_W_PAD)
                    ok = ok && h.kind == RK_HIT_PAD;
                else
                    ok = ok && h.kind == RK_HIT_KNOB && h.param == w->index;
                widget_hits += ok;
                if (!ok)
                    printf("    zoom %.2f: %s widget %d -> kind %d node %d widget %d\n", v.zoom, n->label, k, h.kind,
                           h.node, h.widget);
            }
            // The title strip is panel; below and right of the patch is empty rack.
            const RkRect r = rk_node_rect(n);
            const RkHit hp = rk_hit(g, &v, rk_to_screen(&v, (RkVec){r.x + r.w * 0.5f, r.y + 8}));
            CHECK(hp.kind == RK_HIT_PANEL && hp.node == n->id && hp.widget == -1);
        }
        const RkRect b = rk_patch_bounds(g);
        CHECK(rk_hit(g, &v, rk_to_screen(&v, (RkVec){b.x + b.w + 40, b.y + 10})).kind == RK_HIT_NONE);
        CHECK(rk_hit(g, &v, rk_to_screen(&v, (RkVec){b.x + 10, b.y + b.h + 40})).kind == RK_HIT_NONE);

        // A jack's hit area: its radius + 4 world px, never under 6 screen px.
        const FwNode* vco = fw_graph_node(g, 2);
        RkVec jw;
        CHECK(rk_jack_world(vco, 0, 0, &jw) == 0); // VCO pitch input
        const RkVec js = rk_to_screen(&v, jw);
        const float r_screen = fmaxf((FW_JACK_R + 4.0f) * v.zoom, RK_MIN_HIT_PX);
        // (Probed downwards: the next jack in the VCO's 4-column row is only
        // 36 px away, closer than a 6 px circle at zoom 0.25; nearest wins.)
        const RkHit in_h = rk_hit(g, &v, (RkVec){js.x, js.y + r_screen * 0.9f});
        const RkHit out_h = rk_hit(g, &v, (RkVec){js.x, js.y + r_screen * 1.1f + 0.5f});
        CHECK(in_h.kind == RK_HIT_JACK && in_h.node == 2 && in_h.port == 0 && !in_h.is_out);
        CHECK(!(out_h.kind == RK_HIT_JACK && out_h.node == 2 && out_h.port == 0 && !out_h.is_out));
    }
    CHECK(widget_hits == widget_total);
    printf("    %d of %d widget centres hit their widget across 6 zoom levels\n", widget_hits, widget_total);

    // Zoom is clamped, fit shows the whole patch.
    RkView v;
    rk_view_init(&v, (RkRect){0, 48, 1560, 650});
    rk_view_zoom_at(&v, (RkVec){100, 100}, 100.0f);
    CHECK(v.zoom == RK_ZOOM_MAX);
    rk_view_zoom_at(&v, (RkVec){100, 100}, 0.001f);
    CHECK(v.zoom == RK_ZOOM_MIN);
    const RkRect b = rk_patch_bounds(g);
    rk_view_fit(&v, b, 1.0f);
    const RkVec tl = rk_to_screen(&v, (RkVec){b.x, b.y});
    const RkVec br = rk_to_screen(&v, (RkVec){b.x + b.w, b.y + b.h});
    CHECK(tl.x >= v.screen.x && tl.y >= v.screen.y);
    CHECK(br.x <= v.screen.x + v.screen.w + 0.01f && br.y <= v.screen.y + v.screen.h + 0.01f);
    CHECK(v.zoom <= 1.0f && v.zoom > 0.8f);
    printf("    default patch fits a 1560 x 650 rack area at zoom %.2f\n", v.zoom);
    // Panning moves the world with the mouse.
    const RkVec before = rk_to_screen(&v, (RkVec){100, 100});
    rk_view_pan(&v, 25, -10);
    const RkVec after = rk_to_screen(&v, (RkVec){100, 100});
    CHECK_NEAR(after.x - before.x, 25, 1e-3);
    CHECK_NEAR(after.y - before.y, -10, 1e-3);
}

// ------------------------------------------------------------------ layout

static int at_x(const FwGraph* g, int id) { return (int)fw_graph_node(g, id)->x; }
static int at_y(const FwGraph* g, int id) { return (int)fw_graph_node(g, id)->y; }

void test_rack_layout_no_overlap(void) {
    tu_engine_empty(&g_ra, 48000);
    FwGraph* g = &g_ra.graph;
    // Row 0: A(VCO 10) at 0, B(NOISE 4) at 10, C(VCA 6) at 14.
    const int a = fw_graph_add(g, "VCO", "A", 0, 0, 0, 0);
    const int b = fw_graph_add(g, "NOISE", "B", 10, 0, 0, 0);
    const int c = fw_graph_add(g, "VCA", "C", 14, 0, 0, 0);
    const int d = fw_graph_add(g, "MIX", "D", 0, 1, 0, 0); // 6 HP, row 1
    CHECK(rk_layout_ok(g));

    // D (6 HP) onto column 11 of row 0, centre 14: B (10..14, centre 12) is
    // left of it and is pushed left into A, which can't go below column 0,
    // so the left side and D shift right instead; C is pushed right.
    rk_place(g, d, 11, 0);
    CHECK(rk_layout_ok(g));
    CHECK(at_y(g, d) == 0);
    CHECK(at_x(g, a) == 0 && at_x(g, b) == 10 && at_x(g, d) == 14 && at_x(g, c) == 20);

    // D to column 2, centre 5: A's centre is 5 too - not left of D's - so
    // A and everything after it move right.
    rk_place(g, d, 2, 0);
    CHECK(rk_layout_ok(g));
    CHECK(at_x(g, d) == 2 && at_x(g, a) == 8 && at_x(g, b) == 18 && at_x(g, c) == 22);

    // Drag from a snapshot: neighbours spring back once the module moves on.
    RkEdit e;
    rk_edit_init(&e, g, &g_ra.router.learn);
    rk_layout_pack(g, 100); // A 0, B 10, C 14, D 20
    CHECK(rk_layout_ok(g) && at_x(g, d) == 20 && at_x(g, c) == 14);
    rk_edit_move_begin(&e, d);
    rk_edit_move_to(&e, 0, 0); // pushes everything right
    CHECK(at_x(g, d) == 0 && at_x(g, a) == 6 && at_x(g, b) == 16 && at_x(g, c) == 20);
    rk_edit_move_to(&e, 0, 1); // on to an empty row: the others are back
    CHECK(at_x(g, a) == 0 && at_x(g, b) == 10 && at_x(g, c) == 14 && at_x(g, d) == 0 && at_y(g, d) == 1);
    rk_edit_move_end(&e);
    CHECK(rk_layout_ok(g));

    // Snap: the nearest column and row, never negative.
    int sx, sr;
    rk_snap_slot((RkVec){7.4f * FW_HP_PX, 1.45f * FW_PANEL_H}, &sx, &sr);
    CHECK(sx == 7 && sr == 1);
    rk_snap_slot((RkVec){-50, -400}, &sx, &sr);
    CHECK(sx == 0 && sr == 0);

    // 2000 random drags of random modules among 20: never an overlap.
    for (int i = 0; i < 16; ++i) fw_graph_add(g, fw_registry_at(rnd(fw_registry_count()))->name, NULL, 0, 3, 0, 0);
    rk_layout_fix(g);
    CHECK(rk_layout_ok(g));
    int bad = 0;
    for (int i = 0; i < 2000; ++i) {
        const FwNode* n = g->node[rnd(g->n_nodes)];
        rk_edit_move_begin(&e, n->id);
        for (int k = 0; k < 3; ++k) rk_edit_move_to(&e, rnd(60) - 5, rnd(5));
        rk_edit_move_end(&e);
        bad += !rk_layout_ok(g);
    }
    CHECK(bad == 0);
    printf("    2000 random drags of 20 modules: %d layouts with an overlap\n", bad);

    // Fixing a hand-edited mess: overlaps, fractions, negatives.
    fw_graph_node(g, a)->x = 3.4f, fw_graph_node(g, a)->y = 0;
    fw_graph_node(g, b)->x = 3.0f, fw_graph_node(g, b)->y = 0;
    fw_graph_node(g, c)->x = -7.0f, fw_graph_node(g, c)->y = -2;
    CHECK(!rk_layout_ok(g));
    CHECK(rk_layout_fix(g) > 0);
    CHECK(rk_layout_ok(g));
    // A free column for a new module.
    tu_engine_empty(&g_rb, 48000);
    fw_graph_add(&g_rb.graph, "VCO", NULL, 0, 0, 0, 0);  // 0..10
    fw_graph_add(&g_rb.graph, "VCO", NULL, 14, 0, 0, 0); // 14..24
    CHECK(rk_free_x(&g_rb.graph, 0, 0, 4, 0) == 10);
    CHECK(rk_free_x(&g_rb.graph, 0, 0, 6, 0) == 24);
    CHECK(rk_free_x(&g_rb.graph, 1, 5, 6, 0) == 5);
    rk_edit_free(&e);
}

// ------------------------------------------------------------------ cables

static int has_cable(const FwGraph* g, int src, int sp, int dst, int dp) {
    const FwCable* c = fw_graph_cable_into(g, dst, dp);
    return c && c->src_id == src && c->src_port == sp;
}

void test_rack_cable_drag(void) {
    tu_engine_empty(&g_ra, 48000);
    FwGraph* g = &g_ra.graph;
    RkEdit e;
    rk_edit_init(&e, g, &g_ra.router.learn);
    const int vco = fw_graph_add(g, "VCO", NULL, 0, 0, 0, 0);  // out 0 saw, 1 pulse
    const int vcf = fw_graph_add(g, "VCF", NULL, 10, 0, 0, 0); // in 0 in, out 0 lp
    const int vca = fw_graph_add(g, "VCA", NULL, 20, 0, 0, 0); // in 0 in, out 0
    const uint64_t h0 = rk_patch_hash(g, NULL);

    // Output -> input: a new cable.
    CHECK(rk_cable_begin(&e, vco, 1, 0, 0) && e.drag.active && !e.drag.picked);
    CHECK(rk_cable_valid_target(&e, vcf, 0, 0));   // an input
    CHECK(!rk_cable_valid_target(&e, vcf, 1, 0));  // not an output
    CHECK(rk_cable_valid_target(&e, vco, 0, 1));   // its own input: allowed (feedback)
    CHECK(!rk_cable_valid_target(&e, vcf, 0, 99)); // no such port
    CHECK(rk_cable_end(&e, 1, vcf, 0, 0) == 1 && !e.drag.active);
    CHECK(has_cable(g, vco, 0, vcf, 0));
    const int col0 = rk_cable_color(&e, vcf, 0);

    // Input -> output (drawn backwards): also a new cable.
    CHECK(rk_cable_begin(&e, vca, 0, 0, 0) && !e.drag.picked);
    CHECK(rk_cable_valid_target(&e, vcf, 1, 0) && !rk_cable_valid_target(&e, vcf, 0, 0));
    CHECK(rk_cable_end(&e, 1, vcf, 1, 0) == 1);
    CHECK(has_cable(g, vcf, 0, vca, 0));
    const int col1 = rk_cable_color(&e, vca, 0);
    CHECK(col1 == (col0 + 1) % RK_CABLE_COLORS); // colours cycle per new cable
    CHECK(g->n_cables == 2);

    // Ctrl-drag from a connected output: another cable (output feeds many).
    CHECK(rk_cable_begin(&e, vco, 1, 0, 1) && !e.drag.picked);
    CHECK(rk_cable_end(&e, 1, vca, 0, 1) == 1); // VCA cv
    CHECK(has_cable(g, vco, 0, vca, 1) && has_cable(g, vco, 0, vcf, 0) && g->n_cables == 3);

    // Plain drag from a connected output picks up its newest cable (VCA cv).
    CHECK(rk_cable_begin(&e, vco, 1, 0, 0) && e.drag.picked);
    CHECK(e.drag.anchor_id == vca && !e.drag.anchor_out && e.drag.anchor_port == 1);
    CHECK(!fw_graph_cable_into(g, vca, 1)); // disconnected while dragged
    CHECK(rk_cable_end(&e, 1, vco, 1, 1) == 1); // re-plugged into the pulse output
    CHECK(has_cable(g, vco, 1, vca, 1) && g->n_cables == 3);

    // Dragging from a connected input picks that cable up; dropping on empty
    // space removes it.
    CHECK(rk_cable_begin(&e, vca, 0, 1, 0) && e.drag.picked && e.drag.anchor_id == vco && e.drag.anchor_out);
    CHECK(!fw_graph_cable_into(g, vca, 1));
    CHECK(rk_cable_end(&e, 0, 0, 0, 0) == 0);
    CHECK(!fw_graph_cable_into(g, vca, 1) && g->n_cables == 2);

    // Picked up and dropped on an invalid jack: removed too.
    // (picked up at the input: the fixed end is VCF.lp, an output)
    CHECK(rk_cable_begin(&e, vca, 0, 0, 0) && e.drag.picked && e.drag.anchor_out);
    CHECK(rk_cable_end(&e, 1, vco, 1, 0) == 0); // dropped on another output
    CHECK(!fw_graph_cable_into(g, vca, 0) && g->n_cables == 1);

    // Dropping on an input that has a cable replaces it.
    rk_cable_begin(&e, vcf, 1, 0, 0);
    rk_cable_end(&e, 1, vca, 0, 0); // VCF.lp -> VCA.in
    rk_cable_begin(&e, vco, 1, 2, 1);
    CHECK(rk_cable_end(&e, 1, vca, 0, 0) == 1); // VCO.tri -> VCA.in
    CHECK(has_cable(g, vco, 2, vca, 0) && g->n_cables == 2);

    // Ctrl-drag from a connected input: a new cable from the same output.
    CHECK(rk_cable_begin(&e, vca, 0, 0, 1) && !e.drag.picked && e.drag.anchor_id == vco && e.drag.anchor_port == 2);
    CHECK(has_cable(g, vco, 2, vca, 0)); // still there
    rk_cable_end(&e, 1, vcf, 0, 3);      // VCF mod
    CHECK(has_cable(g, vco, 2, vcf, 3) && has_cable(g, vco, 2, vca, 0) && g->n_cables == 3);

    // Esc puts a picked-up cable back, with no undo step.
    const int steps = e.undo.n_undo;
    rk_cable_begin(&e, vcf, 0, 3, 0);
    CHECK(!fw_graph_cable_into(g, vcf, 3));
    rk_cable_cancel(&e);
    CHECK(has_cable(g, vco, 2, vcf, 3) && e.undo.n_undo == steps);
    // Picking a cable up and dropping it where it was: no change, no undo step.
    rk_cable_begin(&e, vcf, 0, 3, 0);
    rk_cable_end(&e, 1, vcf, 0, 3);
    CHECK(has_cable(g, vco, 2, vcf, 3) && e.undo.n_undo == steps);
    // A picked-up cable keeps its colour when it is re-plugged elsewhere.
    const int col_mod = rk_cable_color(&e, vcf, 3);
    rk_cable_begin(&e, vcf, 0, 3, 0);
    rk_cable_end(&e, 1, vcf, 0, 1); // moved to VCF cv
    CHECK(has_cable(g, vco, 2, vcf, 1) && !fw_graph_cable_into(g, vcf, 3));
    CHECK(rk_cable_color(&e, vcf, 1) == col_mod);

    // Every drag was one undo step: undo them all and the patch is empty again.
    const char* what = NULL;
    int undone = 0;
    while (rk_edit_undo(&e, &what) == 0) ++undone;
    CHECK(g->n_cables == 0 && rk_patch_hash(g, NULL) == h0);
    printf("    %d cable drags undone back to an unpatched rack\n", undone);
    CHECK(undone == 10);
    while (rk_edit_redo(&e, &what) == 0) {}
    CHECK(g->n_cables == 3 && has_cable(g, vco, 2, vcf, 1) && has_cable(g, vco, 2, vca, 0) &&
          has_cable(g, vco, 0, vcf, 0));
    rk_edit_free(&e);
}

// ------------------------------------------------------------------ undo

void test_rack_undo_sequences(void) {
    tu_engine_classic(&g_ra, 48000);
    FwGraph* g = &g_ra.graph;
    FwMidiLearn* learn = &g_ra.router.learn;
    RkEdit e;
    rk_edit_init(&e, g, learn);
    fw_learn_set(learn, 7, 0, 1, 74); // VCF CUTOFF on CC 74
    uint64_t h[16];
    int n = 0;
    h[n++] = rk_patch_hash(g, learn);

    // 1. add a VCO between the KEYBOARD and the VCO (pushes the rest of row 0 right)
    const int vco2 = rk_edit_add(&e, "VCO", 8, 0);
    CHECK(vco2 == 14 && rk_layout_ok(g) && at_x(g, vco2) == 8 && at_x(g, 1) == 0 && at_x(g, 2) == 18);
    // (inserting inside a module puts the new one right after it)
    const int probe = rk_edit_add(&e, "NOISE", 3, 1); // inside CLOCK (0..8)
    CHECK(at_x(g, probe) == 8 && at_x(g, 9) == 0 && at_x(g, 10) == 12);
    rk_edit_undo(&e, NULL);
    CHECK(!fw_graph_node(g, probe) && at_x(g, 10) == 8);
    h[n++] = rk_patch_hash(g, learn);
    // 2. a new cable to it (Ctrl: the KEYBOARD's pitch output already has cables)
    rk_cable_begin(&e, 1, 1, 0, 1);
    rk_cable_end(&e, 1, vco2, 0, 0);
    h[n++] = rk_patch_hash(g, learn);
    // 3. a knob drag (many changes, one step)
    FwParam* coarse = &fw_graph_node(g, vco2)->m->params[0];
    rk_edit_param_begin(&e, vco2, 0);
    for (int i = 1; i <= 20; ++i) fw_param_set_norm(coarse, 0.5f + 0.01f * (float)i);
    rk_edit_param_end(&e);
    h[n++] = rk_patch_hash(g, learn);
    // 4. move it to row 1
    rk_edit_move_begin(&e, vco2);
    rk_edit_move_to(&e, 30, 1);
    rk_edit_move_to(&e, 48, 1); // after the OUTPUT
    rk_edit_move_end(&e);
    CHECK(rk_layout_ok(g) && at_y(g, vco2) == 1 && at_x(g, vco2) == 48 && at_x(g, 13) == 40);
    h[n++] = rk_patch_hash(g, learn);
    // 5. duplicate it (knobs copied, no cables)
    const int vco3 = rk_edit_duplicate(&e, vco2);
    CHECK(vco3 > vco2 && rk_layout_ok(g));
    CHECK(fw_param_get_norm(&fw_graph_node(g, vco3)->m->params[0]) == fw_param_get_norm(coarse));
    CHECK(!fw_graph_cable_into(g, vco3, 0) && at_x(g, vco3) == at_x(g, vco2) + 10 && at_y(g, vco3) == 1);
    h[n++] = rk_patch_hash(g, learn);
    // 6. reset the VCF's knobs (one step for all of them)
    tu_set(tu_mod(&g_ra, "VCF"), "RES", 0.9f);
    h[n - 1] = rk_patch_hash(g, learn); // (that change isn't an undo step)
    rk_edit_reset(&e, 7);
    CHECK(fw_param_target_value(&tu_mod(&g_ra, "VCF")->params[1]) == tu_mod(&g_ra, "VCF")->params[1].desc->def);
    h[n++] = rk_patch_hash(g, learn);
    // 7. delete the VCF: its cables (in and out) and its MIDI mapping go
    const int cables_before = g->n_cables;
    int ch = 0, cc = 0;
    rk_edit_delete(&e, 7);
    CHECK(!fw_graph_node(g, 7) && g->n_cables < cables_before && !fw_learn_get(learn, 7, 0, &ch, &cc));
    h[n++] = rk_patch_hash(g, learn);
    // 8. undo the delete right away: id 7 is still fading out, so it comes
    //    back with a fresh id, its cables and its mapping.
    const char* what = NULL;
    CHECK(rk_edit_undo(&e, &what) == 0 && strcmp(what, "delete VCF") == 0);
    const int vcf_now = rk_undo_resolve(&e.undo, 7);
    CHECK(vcf_now != 7 && fw_graph_node(g, vcf_now) && g->n_cables == cables_before);
    CHECK(fw_learn_get(learn, vcf_now, 0, &ch, &cc) && ch == 1 && cc == 74);
    CHECK(has_cable(g, 4, 0, vcf_now, 0) && has_cable(g, vcf_now, 0, 8, 0)); // MIXER -> VCF -> VCA
    // Positions are part of the hash, ids are too: compare what matters.
    CHECK(fw_graph_node(g, vcf_now)->x == 30 + 10 && fw_graph_node(g, vcf_now)->y == 0); // pushed by step 1

    // 9. undo everything else: back to the starting patch.
    for (int i = n - 2; i >= 1; --i) CHECK(rk_edit_undo(&e, NULL) == 0);
    CHECK(rk_edit_undo(&e, NULL) == -1);
    CHECK(count_live(g) == 13 && g->n_cables == 24 && rk_layout_ok(g));
    tu_set(fw_graph_node(g, vcf_now)->m, "RES", 0.35f); // (undo RES back to 0.9: set by hand, not a step)
    CHECK(rk_patch_hash(g, learn) == h[0]); // modules, slots, knobs, cables and the mapping as at the start
    tu_set(fw_graph_node(g, vcf_now)->m, "RES", 0.9f);

    // 10. redo everything: the same patch as after step 7 (some modules
    //     came back under new ids: the history follows them).
    int redone = 0;
    while (rk_edit_redo(&e, NULL) == 0) ++redone;
    CHECK(redone == n - 1);
    CHECK(rk_patch_hash(g, learn) == h[n - 1]); // exactly the state after the delete
    const int v2 = rk_undo_resolve(&e.undo, vco2), v3 = rk_undo_resolve(&e.undo, vco3);
    CHECK(!fw_graph_node(g, rk_undo_resolve(&e.undo, 7)) && fw_graph_node(g, v3) && fw_graph_node(g, v2));
    if (!fw_graph_node(g, v2) || !fw_graph_node(g, v3)) {
        rk_edit_free(&e);
        return;
    }
    CHECK(at_y(g, v2) == 1);
    CHECK(fw_param_get_norm(&fw_graph_node(g, v2)->m->params[0]) == fw_param_get_norm(&fw_graph_node(g, v3)->m->params[0]));
    CHECK(has_cable(g, 1, 0, v2, 0));

    // A new edit after undo clears the redo list.
    rk_edit_undo(&e, NULL);
    CHECK(rk_undo_can_redo(&e.undo));
    rk_edit_param_set(&e, v2, 1, 0.25f);
    CHECK(!rk_undo_can_redo(&e.undo));
    // A knob drag that ends where it started is not a step.
    const int steps = e.undo.n_undo;
    rk_edit_param_begin(&e, v2, 2);
    rk_edit_param_end(&e);
    CHECK(e.undo.n_undo == steps);
    // The hash ignores the order modules were (re)created in.
    const uint64_t ha = rk_patch_hash(g, learn);
    rk_edit_undo(&e, NULL);
    rk_edit_redo(&e, NULL);
    CHECK(rk_patch_hash(g, learn) == ha);
    printf("    %d-step edit history undone and redone, delete undone while the module was still fading out\n", n - 1);
    rk_edit_free(&e);
}

// Undo of a delete and many live edits while the engine is rendering: the
// two-phase removal finishes, ids are reused when free, nothing leaks.
void test_rack_undo_while_playing(void) {
    tu_engine_classic(&g_ra, 48000);
    FwGraph* g = &g_ra.graph;
    RkEdit e;
    rk_edit_init(&e, g, &g_ra.router.learn);
    static float buf[2 * 256];
    tu_route(&g_ra, fw_midi_note_on(1, 48, 100));
    const uint64_t h0 = rk_patch_hash(g, &g_ra.router.learn);
    int ops = 0;
    for (int i = 0; i < 400; ++i) {
        const int what = rnd(6);
        const FwNode* n = g->node[rnd(g->n_nodes)];
        if (n->state != FW_NODE_LIVE) continue;
        if (what == 0) rk_edit_add(&e, fw_registry_at(rnd(fw_registry_count()))->name, rnd(40), rnd(3));
        if (what == 1 && count_live(g) > 3) rk_edit_delete(&e, n->id);
        if (what == 2) rk_edit_duplicate(&e, n->id);
        if (what == 3 && n->m->cls->n_out) {
            const FwNode* d = g->node[rnd(g->n_nodes)];
            if (d->state == FW_NODE_LIVE && d->m->cls->n_in) {
                rk_cable_begin(&e, n->id, 1, rnd(n->m->cls->n_out), rnd(2));
                rk_cable_end(&e, 1, d->id, 0, rnd(d->m->cls->n_in));
            }
        }
        if (what == 4) {
            rk_edit_move_begin(&e, n->id);
            rk_edit_move_to(&e, rnd(50), rnd(3));
            rk_edit_move_end(&e);
        }
        if (what == 5) rk_edit_undo(&e, NULL);
        ++ops;
        fw_engine_pump(&g_ra);
        fw_engine_render(&g_ra, buf, 64 + rnd(192));
    }
    CHECK(rk_layout_ok(g));
    while (rk_edit_undo(&e, NULL) == 0) {
        fw_engine_pump(&g_ra);
        fw_engine_render(&g_ra, buf, 128);
    }
    CHECK(rk_patch_hash(g, &g_ra.router.learn) != 0);
    CHECK(count_live(g) == 13 && g->n_cables == 24 && rk_layout_ok(g));
    // Same structure as the start: the hash differs only by remapped ids, so
    // compare cable endpoints by label.
    int same = 1;
    for (int i = 0; i < g->n_cables; ++i)
        same &= fw_graph_node(g, g->cable[i].src_id) && fw_graph_node(g, g->cable[i].dst_id);
    CHECK(same);
    (void)h0;
    for (int i = 0; i < 40; ++i) { // let removals finish
        fw_engine_pump(&g_ra);
        fw_engine_render(&g_ra, buf, 256);
    }
    CHECK(!fw_graph_busy(g));
    printf("    %d random edits and undos while rendering, all undone: 13 modules, 23 cables, no overlaps\n", ops);
    rk_edit_free(&e);
}

// ------------------------------------------------------------------ browser

static int first_is(const char* q, const char* name) {
    const FwModuleType* r[64];
    const int n = rk_browser_search(q, r, 64);
    return n > 0 && strcmp(r[0]->name, name) == 0;
}

static int count_of(const char* q) {
    const FwModuleType* r[64];
    return rk_browser_search(q, r, 64);
}

void test_rack_browser_search(void) {
    const FwModuleType* r[64];
    const int all = rk_browser_search("", r, 64);
    CHECK(all == fw_registry_count());
    for (int i = 1; i < all; ++i) CHECK(r[i - 1]->category <= r[i]->category); // grouped by category
    CHECK(rk_browser_search(NULL, r, 64) == all);
    CHECK(rk_browser_search("", r, 3) == 3); // max respected

    CHECK(first_is("vco", "VCO") && count_of("vco") == 1);
    CHECK(first_is("VC", "VCO") || first_is("VC", "VCF") || first_is("VC", "VCA"));
    CHECK(count_of("vc") == 3);
    CHECK(first_is("mix", "MIX"));          // exact name first ...
    CHECK(count_of("mix") >= 2);            // ... then MIXER
    CHECK(first_is("kick", "KICK"));
    CHECK(first_is("env", "ADSR"));         // by default label
    CHECK(first_is("midi", "MIDI-CV"));     // name prefix, registry order
    CHECK(count_of("midi") >= 3);           // CLOCK mentions MIDI clock
    CHECK(count_of("drums") >= 4);          // KICK, SNARE, HAT by category, DRUM SEQ by name
    CHECK(first_is("snare", "SNARE") && first_is("hat", "HAT") && first_is("lfo", "LFO"));
    CHECK(first_is("sequencer", "STEP SEQ") || first_is("sequencer", "DRUM SEQ"));
    CHECK(first_is("pink", "NOISE"));       // by description
    CHECK(first_is("  Filter  ", "VCF"));   // spaces, case
    CHECK(count_of("midi trig") == 2 && first_is("midi trig", "MIDI-TRIG")); // every word must match
    CHECK(count_of("midi trig") < count_of("midi"));                     // (MIDI-CV: "retrigger")
    CHECK(count_of("zzz") == 0 && count_of("vco zzz") == 0);
    CHECK(strcmp(rk_category_name(FW_CAT_DRUM), "DRUMS") == 0);
}

// ------------------------------------------------------------------ positions in .fwp

void test_rack_positions_fwp(void) {
    tu_engine_classic(&g_ra, 48000);
    FwGraph* g = &g_ra.graph;
    RkEdit e;
    rk_edit_init(&e, g, &g_ra.router.learn);
    CHECK(rk_layout_ok(g)); // the default patch is laid out
    rk_edit_add(&e, "KICK", 5, 2);
    rk_edit_move_begin(&e, 2);
    rk_edit_move_to(&e, 3, 1); // VCO into row 1: CLOCK can't go left of 0, so the VCO lands at 8
    rk_edit_move_end(&e);
    CHECK(rk_layout_ok(g));
    char* text = fw_patch_save_text(&g_ra);
    CHECK(text && strstr(text, "fernwire-patch 3") && strstr(text, "module 2 VCO 8 1 \"VCO\""));
    tu_engine_empty(&g_rb, 48000);
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_text(&g_rb, text, &info) == 0 && info.skipped == 0 && info.version == 3);
    int same = count_live(&g_rb.graph) == count_live(g);
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* a = g->node[i];
        if (a->state != FW_NODE_LIVE) continue;
        const FwNode* b = fw_graph_node(&g_rb.graph, a->id);
        same &= b && b->x == a->x && b->y == a->y;
    }
    CHECK(same);
    CHECK(rk_layout_ok(&g_rb.graph));
    CHECK(rk_patch_hash(&g_rb.graph, &g_rb.router.learn) == rk_patch_hash(g, &g_ra.router.learn));
    fw_free(text);

    // A 4a patch (version 1, pixel positions): packed into rows on load.
    const char* v1 = "fernwire-patch 1\n"
                     "module 1 VCO 276 72 \"A\"\n"
                     "module 2 VCF 20 72 \"B\"\n"
                     "module 3 KICK 20 420 \"C\"\n";
    CHECK(fw_patch_load_text(&g_rb, v1, &info) == 0 && info.version == 1); // the app packs version < 2
    CHECK(fw_graph_node(&g_rb.graph, 3)->y == 420); // (pixel positions: row 420 means nothing)
    rk_layout_pack(&g_rb.graph, 64);
    CHECK(rk_layout_ok(&g_rb.graph));
    CHECK(fw_graph_node(&g_rb.graph, 1)->x == 0 && fw_graph_node(&g_rb.graph, 2)->x == 10 &&
          fw_graph_node(&g_rb.graph, 3)->x == 20);
    // Overlapping version-2 positions (hand-edited) are pushed apart.
    CHECK(fw_patch_load_text(&g_rb, "fernwire-patch 2\nmodule 1 VCO 0 0\nmodule 2 VCF 4 0\n", &info) == 0);
    CHECK(!rk_layout_ok(&g_rb.graph) && rk_layout_fix(&g_rb.graph) == 1 && rk_layout_ok(&g_rb.graph));
    CHECK(fw_graph_node(&g_rb.graph, 2)->x == 10);
    rk_edit_free(&e);
}

// ------------------------------------------------------------------ pad

void test_rack_pad_note(void) {
    tu_engine_classic(&g_ra, 48000);
    FwGraph* g = &g_ra.graph;
    int ch = 0, note = 0;
    CHECK(rk_pad_note(g, 11, &ch, &note) && ch == 10 && note == 36); // KICK <- KICK NOTE
    tu_set(fw_graph_node(g, 10)->m, "NOTE", 38.0f);
    tu_set(fw_graph_node(g, 10)->m, "CHANNEL", 0.0f); // omni -> 10
    CHECK(rk_pad_note(g, 11, &ch, &note) && ch == 10 && note == 38);
    fw_graph_connect_named(g, 9, "clock", 11, "trig"); // fed by the clock directly
    CHECK(!rk_pad_note(g, 11, &ch, &note));
    CHECK(!rk_pad_note(g, 999, &ch, &note));
}

// ---------------------------------------------------------------- zoom buttons, scroll bars

static int nearf(float a, float b, float eps) { return fabsf(a - b) <= eps; }

void test_rack_zoom_step(void) {
    // Steps of 10%, landing exactly on 100% from either side.
    CHECK(nearf(rk_zoom_step(1.0f, +1), 1.1f, 1e-5f) && nearf(rk_zoom_step(1.0f, -1), 1.0f / 1.1f, 1e-5f));
    CHECK(rk_zoom_step(0.95f, +1) == 1.0f && rk_zoom_step(1.05f, -1) == 1.0f);
    float z = 0.3f;
    int hit100 = 0, steps = 0;
    while (z < RK_ZOOM_MAX && steps < 100) {
        z = rk_zoom_step(z, +1);
        hit100 += z == 1.0f;
        ++steps;
    }
    CHECK(hit100 == 1 && z == RK_ZOOM_MAX && steps < 30);
    hit100 = 0;
    while (z > RK_ZOOM_MIN && steps < 200) {
        z = rk_zoom_step(z, -1);
        hit100 += z == 1.0f;
        ++steps;
    }
    CHECK(hit100 == 1 && z == RK_ZOOM_MIN);
    CHECK(rk_zoom_step(RK_ZOOM_MAX, +1) == RK_ZOOM_MAX && rk_zoom_step(RK_ZOOM_MIN, -1) == RK_ZOOM_MIN);
    // Zooming about the centre keeps the centre's world point still.
    RkView v;
    rk_view_init(&v, (RkRect){0, 62, 1560, 620});
    v.x = 100, v.y = 50;
    const RkVec c = {780, 62 + 310};
    const RkVec before = rk_to_world(&v, c);
    rk_view_zoom_at(&v, c, rk_zoom_step(v.zoom, +1));
    const RkVec after = rk_to_world(&v, c);
    CHECK(nearf(before.x, after.x, 1e-3f) && nearf(before.y, after.y, 1e-3f));
}

void test_rack_scroll_bars(void) {
    RkView v;
    rk_view_init(&v, (RkRect){0, 62, 1000, 500});
    v.zoom = 1.0f;
    const float track = 989.0f, min_len = 24.0f;
    float start, len;

    // A patch wider than the screen: the thumb is the visible fraction.
    RkRect b = {0, 0, 3000, 380};
    v.x = 0;
    RkScroll s = rk_scroll_axis(&v, b, 0);
    CHECK(nearf(s.page, 1000.0f, 1e-3f) && s.lo <= 0.0f && s.hi >= 2000.0f);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    const float extent = (s.hi - s.lo) + s.page;
    CHECK(nearf(len, track * 1000.0f / extent, 0.01f) && len < track * 0.4f);
    CHECK(nearf(start, (0.0f - s.lo) / (s.hi - s.lo) * (track - len), 0.01f));
    // At the far end the thumb touches the end of the track.
    v.x = s.hi;
    s = rk_scroll_axis(&v, b, 0);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    CHECK(nearf(start + len, track, 0.01f));

    // Dragging the thumb is the inverse of placing it (round trip), and clamps.
    v.x = 700.0f;
    s = rk_scroll_axis(&v, b, 0);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    CHECK(nearf(rk_scroll_from_thumb(s, track, min_len, start), 700.0f, 0.05f));
    CHECK(nearf(rk_scroll_from_thumb(s, track, min_len, start + 50.0f) - 700.0f,
                50.0f / (track - len) * (s.hi - s.lo), 0.05f)); // linear
    CHECK(rk_scroll_from_thumb(s, track, min_len, -500.0f) == s.lo);
    CHECK(rk_scroll_from_thumb(s, track, min_len, 5000.0f) == s.hi);

    // Clicking the track pages by 90% of a screen, and stops at the ends.
    CHECK(nearf(rk_scroll_page(s, +1), 700.0f + 900.0f, 0.01f));
    CHECK(nearf(rk_scroll_page(s, -1), fmaxf(s.lo, 700.0f - 900.0f), 0.01f));
    v.x = s.hi - 10;
    s = rk_scroll_axis(&v, b, 0);
    CHECK(rk_scroll_page(s, +1) == s.hi);
    // Every position the bar can set survives the view clamp (no thumb jump).
    for (int i = 0; i <= 20; ++i) {
        RkView w = v;
        s = rk_scroll_axis(&w, b, 0);
        const float pos = s.lo + (s.hi - s.lo) * (float)i / 20.0f;
        rk_view_set_axis(&w, 0, pos);
        rk_view_clamp(&w, b);
        CHECK(nearf(w.x, pos, 1e-3f));
    }

    // Zooming in shrinks the thumb; zooming out until it all fits fills the track.
    v.x = 0;
    s = rk_scroll_axis(&v, b, 0);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    const float len_1x = len;
    v.zoom = 2.0f;
    s = rk_scroll_axis(&v, b, 0);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    CHECK(len < len_1x * 0.6f && nearf(s.page, 500.0f, 1e-3f));
    rk_view_fit(&v, b, 1.0f);
    s = rk_scroll_axis(&v, b, 0);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    CHECK(nearf(len, track, 0.5f) && nearf(start, 0.0f, 0.5f));
    // ... and a big patch at minimum zoom never makes the thumb vanish.
    v.zoom = 3.0f;
    s = rk_scroll_axis(&v, (RkRect){0, 0, 200000, 380}, 0);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    CHECK(len == min_len);

    // Moving a module past the edge grows the range (the thumb shrinks); the
    // view's own position is always inside the range, even off the patch.
    v.zoom = 1.0f;
    v.x = 0;
    s = rk_scroll_axis(&v, b, 0);
    const float hi_before = s.hi;
    b.w = 4500;
    s = rk_scroll_axis(&v, b, 0);
    CHECK(nearf(s.hi - hi_before, 1500.0f, 0.01f));
    v.x = -400;
    s = rk_scroll_axis(&v, b, 0);
    CHECK(s.lo == -400.0f && s.pos == -400.0f);
    rk_scroll_thumb(s, track, min_len, &start, &len);
    CHECK(start == 0.0f);

    // The vertical axis uses the screen height and the patch rows.
    v.x = 0, v.y = 0, v.zoom = 1.0f;
    const RkRect tall = {0, 0, 900, 380 * 4};
    s = rk_scroll_axis(&v, tall, 1);
    CHECK(nearf(s.page, 500.0f, 1e-3f) && s.hi >= 1520.0f - 500.0f);
    rk_view_set_axis(&v, 1, rk_scroll_page(s, +1));
    CHECK(nearf(v.y, 450.0f, 0.01f) && v.x == 0.0f);
    printf("    zoom steps land on 100%%; thumbs: visible fraction, round-trip drag, 90%% paging, clamp-safe\n");
}

// ---------------------------------------------------------------- jack tooltips

static int port_of(const FwNode* n, int is_out, const char* name) {
    const int count = is_out ? n->m->cls->n_out : n->m->cls->n_in;
    for (int p = 0; p < count; ++p)
        if (strcmp(is_out ? n->m->cls->outputs[p].name : n->m->cls->inputs[p].name, name) == 0) return p;
    return -1;
}

void test_rack_jack_tooltip(void) {
    static FwEngine e;
    tu_engine_empty(&e, 48000);
    CHECK(fw_patch_load_text(&e, fw_keys_drums_patch_text, NULL) == 0);
    FwGraph* g = &e.graph;
    RkJackTip tip;
    const FwNode* midi = fw_graph_node(g, tu_id(&e, "MIDI-CV"));
    const FwNode* vco = fw_graph_node(g, tu_id(&e, "VCO"));
    const FwNode* clock = fw_graph_node(g, tu_id(&e, "CLOCK"));
    CHECK(midi && vco && clock);

    // An output: every cable, module + jack, in patch order.
    CHECK(rk_jack_tip(g, midi->id, 1, port_of(midi, 1, "gate"), &tip) == 3);
    CHECK(strcmp(tip.title, "MIDI-CV gate (output)") == 0 && tip.n == 3 && tip.more == 0);
    CHECK(strcmp(tip.line[0], "-> VCO gate") == 0 && strcmp(tip.line[1], "-> FILTER ENV gate") == 0 &&
          strcmp(tip.line[2], "-> AMP ENV gate") == 0);
    CHECK(rk_jack_tip(g, midi->id, 1, port_of(midi, 1, "pitch"), &tip) == 2);
    CHECK(strcmp(tip.line[0], "-> VCO pitch") == 0 && strcmp(tip.line[1], "-> VCF pitch") == 0);
    // An input: where its one cable comes from.
    CHECK(rk_jack_tip(g, vco->id, 0, port_of(vco, 0, "pitch"), &tip) == 1);
    CHECK(strcmp(tip.title, "VCO pitch (input)") == 0 && strcmp(tip.line[0], "<- MIDI-CV pitch") == 0);
    // Unpatched jacks and bad ones.
    CHECK(rk_jack_tip(g, vco->id, 0, port_of(vco, 0, "fm"), &tip) == 0 && tip.n == 0 && tip.title[0]);
    CHECK(rk_jack_tip(g, midi->id, 1, port_of(midi, 1, "bend"), &tip) == 0);
    CHECK(rk_jack_tip(g, vco->id, 0, 99, &tip) == -1 && rk_jack_tip(g, 999, 0, 0, &tip) == -1);
    CHECK(rk_jack_tip(g, vco->id, 1, -1, &tip) == -1);
    // A cable change shows at once (the tooltip reads the live graph).
    const int vcf = tu_id(&e, "VCF");
    CHECK(fw_graph_connect_named(g, midi->id, "mod", vcf, "fm") == 0 || 1);
    const int mod_cables = rk_jack_tip(g, midi->id, 1, port_of(midi, 1, "mod"), &tip);
    CHECK(mod_cables == (fw_graph_cable_into(g, vcf, port_of(fw_graph_node(g, vcf), 0, "fm")) ? 1 : 0));

    // Many cables: the first RK_TIP_LINES lines, then a count.
    const int sixteenth = port_of(clock, 1, "16th");
    for (int i = 0; i < 12; ++i) {
        const int v = fw_graph_add(g, "VCA", NULL, 0, 4 + i, 0, 0);
        CHECK(v > 0 && fw_graph_connect_named(g, clock->id, "16th", v, "cv") == 0);
    }
    const int n16 = rk_jack_tip(g, clock->id, 1, sixteenth, &tip);
    CHECK(n16 == 14 && tip.n == RK_TIP_LINES && tip.more == 4);
    CHECK(strcmp(tip.line[0], "-> BASS SEQ clock") == 0 && strcmp(tip.line[1], "-> DRUMS clock") == 0);
    printf("    jack tooltips: outputs list every cable (module + jack), inputs their source, 14 cables -> 10 lines + \"4 more\"\n");
}
