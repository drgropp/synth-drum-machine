// Milestone 10: the THEME setting (rack/theme.h) and the layout / size
// logic behind the ANALOG look: panel families and their colours, knob
// sizes picked per param in the registry, and the geometry (hit areas,
// widget rects) that follows the size.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/vco.h"
#include "engine/registry.h"
#include "io/midi_settings.h"
#include "rack/theme.h"
#include "rack/view.h"
#include "test.h"
#include "tu_engine.h"

void test_theme_setting(void) {
    CHECK(RK_THEME_DEFAULT == RK_THEME_ANALOG);
    CHECK(strcmp(rk_theme_name(RK_THEME_ANALOG), "ANALOG") == 0 && strcmp(rk_theme_name(RK_THEME_FLAT), "FLAT") == 0);
    CHECK(rk_theme_parse("FLAT") == RK_THEME_FLAT && rk_theme_parse("flat") == RK_THEME_FLAT && rk_theme_parse(" Flat\r\n") == RK_THEME_FLAT);
    CHECK(rk_theme_parse("ANALOG") == RK_THEME_ANALOG && rk_theme_parse("analog") == RK_THEME_ANALOG);
    CHECK(rk_theme_parse(NULL) == RK_THEME_DEFAULT && rk_theme_parse("") == RK_THEME_DEFAULT);
    CHECK(rk_theme_parse("FLATTER") == RK_THEME_DEFAULT && rk_theme_parse("chrome") == RK_THEME_DEFAULT);
    CHECK(rk_theme_next(RK_THEME_ANALOG) == RK_THEME_FLAT && rk_theme_next(RK_THEME_FLAT) == RK_THEME_ANALOG);
    for (int t = 0; t < RK_THEME_COUNT; ++t) CHECK((int)rk_theme_parse(rk_theme_name((RkTheme)t)) == t); // names round-trip
    // The settings file: missing = the default; saved = kept, next to the other settings.
    const char* p = "build/test_theme_settings.txt";
    remove(p);
    CHECK(rk_theme_load(p) == RK_THEME_ANALOG);
    CHECK(rk_theme_load(NULL) == RK_THEME_ANALOG && rk_theme_save(NULL, RK_THEME_FLAT) != 0);
    CHECK(fw_midi_settings_save(p, "My Keys", "ECO") == 0);
    CHECK(fw_settings_set(p, "window", "100 80 1280 720 0") == 0);
    CHECK(rk_theme_load(p) == RK_THEME_ANALOG); // (no theme line yet)
    CHECK(rk_theme_save(p, RK_THEME_FLAT) == 0 && rk_theme_load(p) == RK_THEME_FLAT);
    char v[64], dev[64], q[16];
    CHECK(fw_settings_get(p, RK_THEME_KEY, v, sizeof v) == 0 && strcmp(v, "FLAT") == 0);
    CHECK(fw_settings_get(p, "window", v, sizeof v) == 0 && strcmp(v, "100 80 1280 720 0") == 0);
    CHECK(fw_midi_settings_load(p, dev, sizeof dev, q, sizeof q) == 0 && strcmp(dev, "My Keys") == 0);
    CHECK(rk_theme_save(p, RK_THEME_ANALOG) == 0 && rk_theme_load(p) == RK_THEME_ANALOG);
    CHECK(fw_midi_settings_save(p, "Other Keys", "HIGH") == 0 && rk_theme_load(p) == RK_THEME_ANALOG); // MIDI save keeps it
    CHECK(fw_settings_set(p, RK_THEME_KEY, "neon") == 0 && rk_theme_load(p) == RK_THEME_ANALOG); // unknown: the default
    remove(p);
}

static const FwPanelWidget* knob_widget(const FwModuleType* t, int param) {
    const FwPanelLayout* p = rk_panel(t);
    for (int k = 0; k < p->n; ++k)
        if ((p->w[k].kind == FW_W_KNOB || p->w[k].kind == FW_W_KNOB_SMALL) && p->w[k].index == param) return &p->w[k];
    return NULL;
}

void test_theme_layout(void) {
    // Families: every type has one, with a colour; the families asked for are all used.
    int used[FW_FAM_COUNT] = {0};
    for (int i = 0; i < fw_registry_count(); ++i) {
        const FwModuleType* t = fw_registry_at(i);
        const FwFamily f = fw_family_of(t);
        CHECK(f > FW_FAM_AUTO && f < FW_FAM_COUNT);
        ++used[f];
        CHECK(rk_theme_accent(RK_THEME_ANALOG, t) == rk_family_color(f));
        CHECK(rk_theme_accent(RK_THEME_FLAT, t) == t->color); // FLAT: the look before
    }
    for (int f = FW_FAM_OSC; f < FW_FAM_COUNT; ++f) CHECK(used[f] > 0 && rk_family_color((FwFamily)f) != 0);
    for (int f = FW_FAM_OSC; f < FW_FAM_COUNT; ++f)
        for (int g = f + 1; g < FW_FAM_COUNT; ++g) CHECK(rk_family_color((FwFamily)f) != rk_family_color((FwFamily)g));
    const struct { const char* type; FwFamily f; } want[] = {
        {"VCO", FW_FAM_OSC},       {"NOISE", FW_FAM_OSC},      {"VCF", FW_FAM_FILTER},  {"LADDER", FW_FAM_FILTER},
        {"ADSR", FW_FAM_ENV},      {"LFO", FW_FAM_ENV},        {"KICK", FW_FAM_DRUM},   {"DRUM SEQ", FW_FAM_DRUM},
        {"DELAY", FW_FAM_FX},      {"REVERB", FW_FAM_FX},      {"MIXER", FW_FAM_UTILITY}, {"OUTPUT", FW_FAM_UTILITY},
        {"QUANTIZER", FW_FAM_UTILITY}, {"EPIANO", FW_FAM_INSTRUMENT}, {"GAMEPAD", FW_FAM_INSTRUMENT},
    };
    for (unsigned i = 0; i < sizeof want / sizeof want[0]; ++i) {
        const FwModuleType* t = fw_registry_find(want[i].type);
        CHECK(t && fw_family_of(t) == want[i].f);
        if (t && fw_family_of(t) != want[i].f) printf("    %s: family %s\n", want[i].type, rk_family_name(fw_family_of(t)));
    }
    // Knob sizes: three, in order; the ring outside the knob, the label below it.
    CHECK(fw_panel_knob_r(FW_KNOB_LARGE) > fw_panel_knob_r(FW_KNOB_MEDIUM) && fw_panel_knob_r(FW_KNOB_MEDIUM) > fw_panel_knob_r(FW_KNOB_TRIM));
    CHECK(fw_panel_knob_r(FW_KNOB_MEDIUM) == FW_KNOB_R && fw_panel_knob_r(FW_KNOB_TRIM) == FW_KNOB_SMALL_R); // as before
    for (int s = FW_KNOB_LARGE; s <= FW_KNOB_TRIM; ++s) {
        float t0, t1;
        fw_panel_knob_ring((FwKnobSize)s, &t0, &t1);
        CHECK(t0 > fw_panel_knob_r((FwKnobSize)s) && t1 > t0);
    }
    // Every registry pick names a knob on that type's panel; unpicked knobs keep the widget's size.
    int picks = 0, large = 0, medium = 0, trim = 0;
    for (int i = 0; i < fw_registry_count(); ++i) {
        const FwModuleType* t = fw_registry_at(i);
        for (const FwKnobPick* k = t->knobs; k && k->param >= 0; ++k, ++picks) {
            const FwPanelWidget* w = knob_widget(t, k->param);
            CHECK(k->param < t->cls->n_params && w != NULL && k->size >= FW_KNOB_LARGE && k->size <= FW_KNOB_TRIM);
            if (w) CHECK(fw_panel_knob_size(t, w) == k->size);
        }
        const FwPanelLayout* p = rk_panel(t);
        for (int k = 0; k < p->n; ++k) {
            const FwPanelWidget* w = &p->w[k];
            if (w->kind != FW_W_KNOB && w->kind != FW_W_KNOB_SMALL) continue;
            const FwKnobSize s = fw_panel_knob_size(t, w);
            large += s == FW_KNOB_LARGE, medium += s == FW_KNOB_MEDIUM, trim += s == FW_KNOB_TRIM;
            CHECK(fw_panel_knob_size(NULL, w) == (w->kind == FW_W_KNOB ? FW_KNOB_MEDIUM : FW_KNOB_TRIM));
            float x, y, wd, ht;
            fw_panel_widget_rect(t, w, &x, &y, &wd, &ht);
            CHECK(wd == 2 * fw_panel_knob_r(s) && ht == wd && x == w->x - wd / 2);
        }
    }
    printf("    knobs on all panels: %d LARGE, %d MEDIUM, %d TRIM (%d picked in the registry)\n", large, medium, trim, picks);
    CHECK(picks >= 4 && large == picks && medium > 0 && trim > 0);
    const FwModuleType* vco = fw_registry_find("VCO");
    CHECK(fw_panel_knob_size(vco, knob_widget(vco, FW_VCO_P_COARSE)) == FW_KNOB_LARGE);
    CHECK(fw_panel_knob_size(vco, knob_widget(vco, FW_VCO_P_FINE)) == FW_KNOB_MEDIUM);
    CHECK(fw_panel_knob_size(vco, knob_widget(vco, FW_VCO_P_DRIFT)) == FW_KNOB_TRIM);
    // A pick of AUTO falls back to the widget.
    FwModuleType t2 = *vco;
    const FwKnobPick autos[] = {{FW_VCO_P_COARSE, FW_KNOB_AUTO}, {-1, FW_KNOB_AUTO}};
    t2.knobs = autos;
    CHECK(fw_panel_knob_size(&t2, knob_widget(&t2, FW_VCO_P_COARSE)) == FW_KNOB_MEDIUM);
    // Hit-testing follows the size: 20 px out from COARSE's centre is on the LARGE knob,
    // which a MEDIUM one wouldn't reach.
    static FwEngine e;
    tu_engine_empty(&e, 48000);
    const int id = fw_graph_add(&e.graph, "VCO", NULL, 0, 0, 0, 0);
    const FwNode* n = fw_graph_node(&e.graph, id);
    RkView v;
    rk_view_init(&v, (RkRect){0, 0, 1600, 900});
    v.zoom = 1.0f, v.x = 0, v.y = 0;
    const FwPanelWidget* cw = knob_widget(vco, FW_VCO_P_COARSE);
    const RkVec c = rk_widget_world(n, cw);
    RkHit h = rk_hit(&e.graph, &v, rk_to_screen(&v, (RkVec){c.x, c.y + 20.5f}));
    CHECK(h.kind == RK_HIT_KNOB && h.node == id && h.param == FW_VCO_P_COARSE);
    const FwPanelWidget* fw_ = knob_widget(vco, FW_VCO_P_FINE);
    const RkVec f = rk_widget_world(n, fw_);
    h = rk_hit(&e.graph, &v, rk_to_screen(&v, (RkVec){f.x, f.y + 20.5f}));
    CHECK(!(h.kind == RK_HIT_KNOB && h.param == FW_VCO_P_FINE)); // MEDIUM: 18 px reach
    fw_engine_free(&e);
}
