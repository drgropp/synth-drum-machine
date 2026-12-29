#include "app/rack_ui.h"

#include "app/analog.h"
#include "app/fastdraw.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/hat.h"
#include "dsp/kick.h"
#include "dsp/output.h"
#include "dsp/quantizer.h"
#include "dsp/pitch_readout.h"
#include "dsp/free_time.h"
#include "dsp/tuning_mod.h"
#include "dsp/snare.h"
#include "dsp/step_seq.h"
#include "io/scale_file.h"
#include "midi/midi.h"
#include "midi/gamepad.h"
#include "midi/pads.h"
#include "rack/browser.h"
#include "rack/jack_info.h"
#include "rack/layout.h"
#include "rack/pads.h"
#include "rack/theme.h"
#include "rlgl.h"
#define CABLE_SS 2 // cable layer supersampling

#define DRAG_PIXELS_FULL 220.0f // screen pixels of drag for a knob's whole range
#define DOUBLE_CLICK_S 0.35
#define WHEEL_GROUP_S 0.6        // wheel ticks closer than this are one undo step
#define MENU_W 190.0f
#define MENU_ITEM_H 20.0f
#define BROWSER_W 320.0f
#define BROWSER_ROW_H 22.0f
#define ZOOM_STEP 1.1f

static const Color k_cable_colors[RK_CABLE_COLORS] = {
    {126, 196, 120, 255}, // fern
    {240, 186, 70, 255},  // amber
    {224, 122, 95, 255},  // coral
    {127, 184, 224, 255}, // sky
    {176, 140, 224, 255}, // violet
    {214, 90, 140, 255},  // rose
};

Color rack_ui_cable_color(int i) { return k_cable_colors[((i % RK_CABLE_COLORS) + RK_CABLE_COLORS) % RK_CABLE_COLORS]; }

static Vector2 v2(RkVec p) { return (Vector2){p.x, p.y}; }
static RkVec rk(Vector2 p) { return (RkVec){p.x, p.y}; }
static Color hex(uint32_t c) { return (Color){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, 255}; }
// The ANALOG look for this module (every module, in the ANALOG theme).
static bool analog_on(const RackUi* r, const FwNode* n) {
    (void)n;
    return r->theme == RK_THEME_ANALOG;
}
static Color node_accent(const RackUi* r, const FwNode* n) {
    return hex(rk_theme_accent(analog_on(r, n) ? RK_THEME_ANALOG : RK_THEME_FLAT, n->type));
}
static bool ctrl_down(void) { return IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL); }
static bool shift_down(void) { return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT); }

static void set_status(RackUi* r, const char* text) {
    snprintf(r->status, sizeof r->status, "%s", text);
    r->status_time = GetTime();
}

// ---------------------------------------------------------------- lifecycle

void rack_ui_init(RackUi* r, FwEngine* e, MidiUi* midi, Rectangle area) {
    memset(r, 0, sizeof *r);
    r->engine = e;
    r->midi = midi;
    r->cable_opacity = 0.85f;
    r->hover_cable = -1;
    r->tip_key = -1;
    rk_view_init(&r->view, (RkRect){area.x, area.y, area.width, area.height});
    rk_edit_init(&r->edit, &e->graph, &e->router.learn);
}

static void cache_unload(RackCache* c) {
    if (c->rt.id) UnloadRenderTexture(c->rt);
    if (c->txt.id) UnloadRenderTexture(c->txt);
    c->rt.id = c->txt.id = 0;
}

static void cache_clear(RackUi* r) {
    for (int i = 0; i < r->n_cache; ++i) cache_unload(&r->cache[i]);
    r->n_cache = 0;
}

static bool g_an_ready;

void rack_ui_free(RackUi* r) {
    cache_clear(r);
    if (g_an_ready) an_shutdown(), g_an_ready = false;
    if (r->cable_rt.id) UnloadRenderTexture(r->cable_rt);
    free(r->cache);
    rk_edit_free(&r->edit);
}

void rack_ui_set_area(RackUi* r, Rectangle a) { r->view.screen = (RkRect){a.x, a.y, a.width, a.height}; }

void rack_ui_fit(RackUi* r) {
    const RkRect b = rk_patch_bounds(&r->engine->graph);
    rk_view_fit(&r->view, b.w > 0 ? b : (RkRect){0, 0, 60 * FW_HP_PX, FW_PANEL_H}, 1.0f);
    r->fit_x = r->view.x, r->fit_y = r->view.y, r->fit_zoom = r->view.zoom;
}

bool rack_ui_is_fitted(const RackUi* r) {
    return r->fit_zoom > 0 && r->view.x == r->fit_x && r->view.y == r->fit_y && r->view.zoom == r->fit_zoom;
}

void rack_ui_patch_loaded(RackUi* r, int version) {
    FwGraph* g = &r->engine->graph;
    if (version < 2) rk_layout_pack(g, 64); // 4a patches: pixel positions
    rk_layout_fix(g);
    rk_edit_reset_history(&r->edit);
    cache_clear(r);
    memset(r->lights, 0, sizeof r->lights);
    memset(r->pads_takes, 0, sizeof r->pads_takes);
    r->selected = 0;
    r->mode = RACK_IDLE;
    r->menu_open = r->browser_open = r->step_menu_open = false;
    rack_ui_fit(r);
}

bool rack_ui_popup_open(const RackUi* r) { return r->menu_open || r->step_menu_open || r->browser_open; }
bool rack_ui_typing(const RackUi* r) { return r->browser_open; }

// ---------------------------------------------------------------- lights table

static RackLight* light_slot(RackUi* r, int key) {
    unsigned h = ((unsigned)key * 2654435761u) & (RACK_LIGHTS - 1);
    for (int probe = 0; probe < RACK_LIGHTS; ++probe) {
        RackLight* l = &r->lights[(h + (unsigned)probe) & (RACK_LIGHTS - 1)];
        if (l->key == key) return l;
        if (l->key == 0) {
            memset(l, 0, sizeof *l);
            l->key = key;
            l->last = -1.0f;
            return l;
        }
    }
    memset(r->lights, 0, sizeof r->lights); // full (a long session): start over
    return light_slot(r, key);
}

// ---------------------------------------------------------------- panel art

typedef struct {
    float s; // world -> texture pixels
} Art;

static void art_text(const Art* a, const char* t, float cx, float y, float size, Color c) {
    const int px = (int)(size * a->s);
    if (px < 5 || !t) return;
    const int w = MeasureText(t, px);
    DrawText(t, (int)(cx * a->s - w / 2.0f), (int)(y * a->s), px, c);
}

static const char* widget_text(const FwNode* n, const FwPanelWidget* w) {
    if (w->text) return w->text;
    const FwModuleClass* c = n->m->cls;
    switch (w->kind) {
    case FW_W_KNOB:
    case FW_W_KNOB_SMALL:
    case FW_W_SWITCH: return c->params[w->index].name;
    case FW_W_IN: return c->inputs[w->index].name;
    case FW_W_OUT: return c->outputs[w->index].name;
    default: return NULL;
    }
}

static void draw_art(const FwNode* n, float s, int w_px, int h_px) {
    const Art a = {s};
    const FwPanelLayout* p = rk_panel(n->type);
    const Color accent = hex(n->type->color);
    const Rectangle body = {1, 1, (float)w_px - 2, (float)h_px - 2};
    DrawRectangleRec(body, UI_PANEL);
    DrawRectangleLinesEx(body, fmaxf(1.0f, s * 0.75f), UI_PANEL_EDGE);
    DrawRectangle((int)(7 * s), (int)(9 * s), (int)fmaxf(2, 3 * s), (int)(13 * s), accent);
    // Title: shrink to fit narrow panels.
    const float width = p->hp * FW_HP_PX;
    float ts = 10;
    while (ts > 7 && MeasureText(n->label, (int)(ts * s)) > (width - 18) * s) ts -= 1;
    DrawText(n->label, (int)(13 * s), (int)(10 * s), (int)(ts * s), UI_TEXT);
    if (p->tag) {
        const char* tag = p->tag(n->m);
        const int tw = MeasureText(tag, (int)(8 * s));
        if (MeasureText(n->label, (int)(ts * s)) + tw + 24 * s < width * s)
            DrawText(tag, (int)((width - 7) * s - tw), (int)(12 * s), (int)(8 * s), UI_TEXT_DIM);
    }
    // Bottom rail marks (where the panel would screw on).
    DrawCircle((int)(7 * s), (int)((FW_PANEL_H - 6) * s), 2.2f * s, (Color){20, 22, 21, 255});
    DrawCircle((int)((width - 7) * s), (int)((FW_PANEL_H - 6) * s), 2.2f * s, (Color){20, 22, 21, 255});

    for (int k = 0; k < p->n; ++k) {
        const FwPanelWidget* w = &p->w[k];
        const Vector2 c = {w->x * s, w->y * s};
        const char* t = widget_text(n, w);
        switch (w->kind) {
        case FW_W_KNOB:
        case FW_W_KNOB_SMALL: {
            const FwKnobSize ks = fw_panel_knob_size(n->type, w);
            const float kr = fw_panel_knob_r(ks);
            float t0, t1;
            fw_panel_knob_ring(ks, &t0, &t1);
            DrawRing(c, t0 * s, t1 * s, 135, 405, 40, (Color){50, 55, 52, 255});
            DrawCircleV(c, (kr + 2) * s, (Color){12, 14, 13, 255});
            DrawCircleV(c, kr * s, (Color){46, 51, 48, 255});
            DrawCircleV((Vector2){c.x, c.y - kr * 0.15f * s}, kr * 0.8f * s, (Color){52, 57, 54, 255});
            art_text(&a, t, w->x, w->y + t1 + 3, 8, UI_TEXT_DIM);
            break;
        }
        case FW_W_SWITCH: art_text(&a, t, w->x, w->y + FW_SWITCH_H / 2 + 4, 8, UI_TEXT_DIM); break;
        case FW_W_OUT: {
            const Rectangle box = {(w->x - FW_OUT_BOX_W / 2) * s, (w->y - FW_OUT_BOX_TOP) * s, FW_OUT_BOX_W * s,
                                   (FW_OUT_BOX_TOP + FW_OUT_BOX_BOTTOM) * s};
            DrawRectangleRounded(box, 0.18f, 4, (Color){20, 23, 21, 255});
            DrawRectangleRoundedLinesEx(box, 0.18f, 4, fmaxf(1.0f, s * 0.75f), (Color){78, 86, 80, 255});
            art_text(&a, t, w->x, w->y - FW_OUT_BOX_TOP + 3, 8, UI_TEXT);
        }
            __attribute__((fallthrough)); // the jack itself
        case FW_W_IN:
            DrawCircleV(c, (FW_JACK_R + 1) * s, (Color){14, 16, 15, 255});
            DrawCircleV(c, FW_JACK_R * s, (Color){120, 128, 122, 255});
            DrawCircleV(c, FW_JACK_R * 0.72f * s, (Color){70, 76, 72, 255});
            DrawCircleV(c, FW_JACK_R * 0.45f * s, (Color){6, 7, 6, 255});
            if (w->kind == FW_W_IN) art_text(&a, t, w->x, w->y - FW_JACK_R - 11, 8, UI_TEXT_DIM);
            break;
        case FW_W_LIGHT:
            DrawCircleV(c, (FW_LIGHT_R + 1.5f) * s, (Color){12, 13, 12, 255});
            art_text(&a, t, w->x, w->y + FW_LIGHT_R + 4, 7, UI_TEXT_DIM);
            break;
        case FW_W_LABEL: art_text(&a, t, w->x, w->y - 4, 8, UI_TEXT_DIM); break;
        case FW_W_METER:
            DrawRectangle((int)(w->x * s), (int)(w->y * s), (int)(w->w * s), (int)(w->h * s), (Color){10, 11, 10, 255});
            art_text(&a, "L", w->x + w->w * 0.25f, w->y + w->h + 3, 8, UI_TEXT_DIM);
            art_text(&a, "R", w->x + w->w * 0.75f, w->y + w->h + 3, 8, UI_TEXT_DIM);
            break;
        case FW_W_GRID:
            DrawRectangle((int)((w->x - 3) * s), (int)((w->y - 3) * s), (int)((w->w + 6) * s), (int)((w->h + 6) * s),
                          (Color){12, 14, 13, 255});
            if (w->index == FW_GRID_STEP_SEQ) {
                art_text(&a, "pitch / gate / accent / slide   (right-click a step: ratchet, probability)", w->x + w->w / 2,
                         w->y + w->h + 6, 7, UI_TEXT_DIM);
            } else if (w->index == FW_GRID_PADS) {
                art_text(&a, "click: hit (higher = harder)   numpad: play, Ctrl = accent   right-click: MIDI learn, track",
                         w->x + w->w / 2 + 70, w->y + w->h + 6, 7, UI_TEXT_DIM);
            } else {
                art_text(&a, "click: hit, drag: paint   right-click: accent, track length / mute / probability",
                         w->x + w->w / 2, w->y + w->h + 6, 7, UI_TEXT_DIM);
            }
            break;
        case FW_W_GAMEPAD: {
            const Rectangle br = {w->x * s, w->y * s, w->w * s, w->h * s};
            DrawRectangleRounded(br, 0.12f, 4, (Color){14, 16, 15, 255});
            DrawRectangleRoundedLinesEx(br, 0.12f, 4, fmaxf(1.0f, s * 0.75f), (Color){60, 66, 62, 255});
            if (w->index == FW_GPW_LSTICK || w->index == FW_GPW_RSTICK) {
                const Vector2 sc = {br.x + br.width / 2, br.y + br.height / 2};
                DrawCircleLinesV(sc, br.width / 2 - 3 * s, (Color){70, 78, 72, 255});
                DrawLineV((Vector2){sc.x - 4 * s, sc.y}, (Vector2){sc.x + 4 * s, sc.y}, (Color){70, 78, 72, 255});
                DrawLineV((Vector2){sc.x, sc.y - 4 * s}, (Vector2){sc.x, sc.y + 4 * s}, (Color){70, 78, 72, 255});
                art_text(&a, w->index == FW_GPW_LSTICK ? "LEFT STICK" : "RIGHT STICK", w->x + w->w / 2, w->y + w->h + 3, 7, UI_TEXT_DIM);
            } else if (w->index == FW_GPW_L2 || w->index == FW_GPW_R2) {
                art_text(&a, w->index == FW_GPW_L2 ? "L2" : "R2", w->x + w->w / 2, w->y + w->h + 3, 7, UI_TEXT_DIM);
            }
            break;
        }
        case FW_W_SCALE: {
            const Rectangle br = {w->x * s, w->y * s, w->w * s, w->h * s};
            DrawRectangleRounded(br, 0.2f, 4, (Color){20, 23, 21, 255});
            DrawRectangleRoundedLinesEx(br, 0.2f, 4, fmaxf(1.0f, s * 0.75f), (Color){78, 86, 80, 255});
            art_text(&a, w->index == FW_SCW_RESEED ? "GROOVE" : w->index == FW_SCW_KBM ? "KEY MAPPING" : n->m->cls == &fw_tuning_class ? "TUNING" : "SCALE",
                     w->x + w->w / 2, w->y + w->h + 3, 8, UI_TEXT_DIM);
            break;
        }
        case FW_W_READOUT: {
            const Rectangle br = {w->x * s, w->y * s, w->w * s, w->h * s};
            DrawRectangleRounded(br, 0.08f, 4, (Color){12, 14, 13, 255});
            DrawRectangleRoundedLinesEx(br, 0.08f, 4, fmaxf(1.0f, s * 0.75f), (Color){60, 66, 62, 255});
            break;
        }
        case FW_W_PAD: {
            const Rectangle pr = {w->x * s, w->y * s, w->w * s, w->h * s};
            DrawRectangleRounded(pr, 0.15f, 6, (Color){50, 47, 41, 255});
            DrawRectangleRoundedLinesEx(pr, 0.15f, 6, fmaxf(1.0f, s), UI_PANEL_EDGE);
            art_text(&a, t ? t : "HIT", w->x + w->w / 2, w->y + w->h / 2 - 7, 12, UI_TEXT);
            break;
        }
        }
    }
}

// The cached texture of a node at the current zoom (rendered if needed).
static RackCache* cache_for(RackUi* r, const FwNode* n) {
    RackCache* c = NULL;
    for (int i = 0; i < r->n_cache; ++i)
        if (r->cache[i].id == n->id && r->cache[i].node == n) c = &r->cache[i];
    if (!c) {
        if (r->n_cache == r->cap_cache) {
            const int cap = r->cap_cache ? 2 * r->cap_cache : 64;
            RackCache* p = realloc(r->cache, sizeof *p * (size_t)cap);
            if (!p) return NULL;
            r->cache = p;
            r->cap_cache = cap;
        }
        c = &r->cache[r->n_cache++];
        memset(c, 0, sizeof *c);
        c->id = n->id;
        c->node = n;
    }
    c->seen = true;
    const float zoom = r->view.zoom;
    // The tag (a model name) follows a switch: the cached art must too.
    const FwPanelLayout* lay = rk_panel(n->type);
    const char* tag = lay->tag ? lay->tag(n->m) : "";
    const bool tag_same = strncmp(c->tag, tag, sizeof c->tag - 1) == 0;
    const int theme = analog_on(r, n) ? RK_THEME_ANALOG : RK_THEME_FLAT;
    if (c->rt.id && c->zoom == zoom && tag_same && c->theme == theme) return c;
    snprintf(c->tag, sizeof c->tag, "%s", tag);
    c->theme = theme;
    const int ss = 2; // supersampled (there's no MSAA): smooth edges and text
    const float s = zoom * (float)ss;
    const int w = (int)ceilf(rk_panel(n->type)->hp * FW_HP_PX * s), h = (int)ceilf(FW_PANEL_H * s);
    if (!c->rt.id || c->w != w || c->h != h) {
        if (c->rt.id) UnloadRenderTexture(c->rt);
        c->rt = LoadRenderTexture(w, h);
        SetTextureFilter(c->rt.texture, TEXTURE_FILTER_BILINEAR);
        c->w = w, c->h = h;
    }
    BeginTextureMode(c->rt);
    ClearBackground(BLANK);
    if (theme == RK_THEME_ANALOG)
        an_panel_art(n, s, w, h, node_accent(r, n));
    else
        draw_art(n, s, w, h);
    EndTextureMode();
    if (theme == RK_THEME_ANALOG) { // the text, at 1x: one texel per screen pixel
        const int tw = (int)ceilf(rk_panel(n->type)->hp * FW_HP_PX * zoom) + 1, th = (int)ceilf(FW_PANEL_H * zoom) + 1;
        if (!c->txt.id || c->tw != tw || c->th != th) {
            if (c->txt.id) UnloadRenderTexture(c->txt);
            c->txt = LoadRenderTexture(tw, th);
            SetTextureFilter(c->txt.texture, TEXTURE_FILTER_POINT);
            c->tw = tw, c->th = th;
        }
        BeginTextureMode(c->txt);
        ClearBackground(BLANK);
        // Straight alpha in, premultiplied out (as the cable layer).
        rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA, RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD, RL_FUNC_ADD);
        BeginBlendMode(BLEND_CUSTOM_SEPARATE);
        an_panel_text(n, zoom, node_accent(r, n));
        EndBlendMode();
        EndTextureMode();
    } else if (c->txt.id) {
        UnloadRenderTexture(c->txt);
        c->txt.id = 0;
    }
    c->zoom = zoom;
    ++r->caches_rendered;
    return c;
}

// Drop textures of modules that are gone (and, after a zoom change, of
// modules not on screen: they are re-rendered when they come back).
static void cache_prune(RackUi* r, bool zoom_changed) {
    int k = 0;
    for (int i = 0; i < r->n_cache; ++i) {
        RackCache* c = &r->cache[i];
        const FwNode* n = fw_graph_node(&r->engine->graph, c->id);
        const bool keep = n == c->node && (c->seen || !zoom_changed);
        if (!keep) {
            cache_unload(c);
            continue;
        }
        c->seen = false;
        r->cache[k++] = *c;
    }
    r->n_cache = k;
}

// ---------------------------------------------------------------- moving parts

#define KNOB_START 135.0f
#define KNOB_SWEEP 270.0f

static Vector2 polar(Vector2 c, float rad, float deg) {
    const float a = deg * (3.14159265f / 180.0f);
    return (Vector2){c.x + cosf(a) * rad, c.y + sinf(a) * rad};
}

static bool is_hover(const RackUi* r, int id, int widget) {
    return r->hover.node == id && r->hover.widget == widget;
}

// Where a choice name over a knob starts: centred over it, but kept inside the panel.
static float choice_x(const RackUi* r, const FwNode* n, float cx, float tw) {
    const RkRect pr = rk_node_rect(n);
    const float z = r->view.zoom, left = rk_to_screen(&r->view, (RkVec){pr.x, pr.y}).x;
    const float lo = left + 2 * z, hi = left + (pr.w - 2) * z - tw;
    float x = cx - tw / 2;
    return x > hi ? hi : x < lo ? lo : x;
}

static void draw_knob(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k, Vector2 c) {
    const float z = r->view.zoom;
    const FwKnobSize ks = fw_panel_knob_size(n->type, w);
    const float kr = fw_panel_knob_r(ks);
    float t0, t1;
    fw_panel_knob_ring(ks, &t0, &t1);
    FwParam* p = &n->m->params[w->index];
    const FwParamDesc* d = p->desc;
    const float pos = fw_param_get_norm(p);
    const bool active = r->mode == RACK_KNOB && r->knob_id == n->id && r->knob_param == w->index;
    const bool hot = active || is_hover(r, n->id, k);
    const Color accent = node_accent(r, n);
    float from = 0.0f;
    if (d->min < 0.0f && d->max > 0.0f && d->curve != FW_CURVE_EXP) from = fw_param_unmap(d, 0.0f);
    if (analog_on(r, n)) {
        an_knob(n, w, c, z, pos, from, accent, hot);
        float a0, a1;
        fw_panel_knob_ring(fw_panel_knob_size(n->type, w), &a0, &a1);
        midi_ui_knob_overlay(r->midi, n->id, w->index, c, fw_panel_knob_r(fw_panel_knob_size(n->type, w)) * z);
        if (w->show_choice && !hot && z >= 0.6f) {
            char buf[24];
            fw_param_format(d, fw_param_target_value(p), buf, sizeof buf);
            const int fs = (int)lroundf(7.5f * z);
            an_text(buf, choice_x(r, n, c.x, an_text_width(buf, fs)), c.y - (a1 + 3) * z - fs, fs, accent);
        }
        if (hot) { // a small hardware display over the knob
            char buf[32];
            fw_param_format(d, fw_param_target_value(p), buf, sizeof buf);
            an_value_tag(c, a1 * z, buf, accent);
        }
        return;
    }
    if (hot) fd_circle(c, kr * z, Fade(WHITE, 0.07f));
    const float a0 = KNOB_START + KNOB_SWEEP * fminf(from, pos), a1 = KNOB_START + KNOB_SWEEP * fmaxf(from, pos);
    if (a1 - a0 > 0.5f) fd_ring(c, t0 * z, t1 * z, a0, a1, accent);
    const float ang = KNOB_START + KNOB_SWEEP * pos;
    fd_line(polar(c, kr * 0.2f * z, ang), polar(c, (kr - 2) * z, ang), fmaxf(1.5f, 2.6f * z), UI_TEXT);
    midi_ui_knob_overlay(r->midi, n->id, w->index, c, kr * z);
    if (w->show_choice && !hot && z >= 0.6f) { // which choice, over the knob (MOD DEST: TONE)
        char buf[24];
        fw_param_format(d, fw_param_target_value(p), buf, sizeof buf);
        const int fs = (int)(7 * z);
        DrawText(buf, (int)choice_x(r, n, c.x, (float)MeasureText(buf, fs)), (int)(c.y - (t1 + 3) * z - fs), fs, accent);
    }
    if (hot) { // the value, in a little tag over the knob
        char buf[32];
        fw_param_format(d, fw_param_target_value(p), buf, sizeof buf);
        const int tw = MeasureText(buf, 10);
        const Rectangle tag = {c.x - tw / 2.0f - 4, c.y - (t1 * z) - 18, (float)tw + 8, 15};
        DrawRectangleRec(tag, (Color){12, 14, 13, 235});
        DrawText(buf, (int)tag.x + 4, (int)tag.y + 3, 10, accent);
    }
}

static void draw_switch(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k, Vector2 c) {
    const float z = r->view.zoom;
    const bool on = fw_param_get_norm(&n->m->params[w->index]) > 0.5f;
    const Rectangle sr = {c.x - FW_SWITCH_W / 2 * z, c.y - FW_SWITCH_H / 2 * z, FW_SWITCH_W * z, FW_SWITCH_H * z};
    const Color accent = node_accent(r, n);
    const bool analog = analog_on(r, n);
    if (analog) {
        an_switch(c, z, on, is_hover(r, n->id, k), accent);
    } else {
        DrawRectangleRounded(sr, 0.5f, 8, on ? Fade(accent, 0.85f) : (Color){46, 51, 48, 255});
        DrawRectangleRoundedLinesEx(sr, 0.5f, 8, 1.0f, is_hover(r, n->id, k) ? UI_TEXT_DIM : UI_PANEL_EDGE);
        const float kx = on ? sr.x + sr.width - sr.height / 2 : sr.x + sr.height / 2;
        fd_circle((Vector2){kx, sr.y + sr.height / 2}, fmaxf(1.0f, sr.height / 2 - 2.5f * z), on ? UI_BG : UI_TEXT_DIM);
    }
    midi_ui_knob_overlay(r->midi, n->id, w->index, c, FW_SWITCH_W / 2 * z);
    const char* unit = n->m->params[w->index].desc->unit;
    if (unit && unit[0] == '|' && z >= 0.6f) { // a choice: say which (LISTEN: PLAY / OWN)
        char name[16];
        fw_param_format(n->m->params[w->index].desc, fw_param_target_value(&n->m->params[w->index]), name, sizeof name);
        if (analog) {
            const int fs = (int)lroundf(7.5f * z);
            an_text(name, c.x - an_text_width(name, fs) / 2, sr.y - fs - 3 * z, fs, on ? accent : (Color){176, 174, 162, 255});
        } else {
            const int fs = (int)(7 * z);
            DrawText(name, (int)(c.x - MeasureText(name, fs) / 2.0f), (int)(sr.y - fs - 2 * z), fs, on ? accent : UI_TEXT_DIM);
        }
    }
}

static float light_level(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k, double now) {
    const float v = w->light ? w->light(n->m) : 0.0f;
    if (w->mode == FW_LIGHT_LEVEL) return v;
    RackLight* l = light_slot(r, (n->id << 8) | k);
    if (l->last >= 0 && v != l->last) l->flash_until = now + 0.09;
    l->last = v;
    return l->flash_until > now ? (float)((l->flash_until - now) / 0.09) : 0.0f;
}

static void draw_light(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k, Vector2 c, double now) {
    const float z = r->view.zoom;
    const float v = fminf(1.0f, fmaxf(0.0f, light_level(r, n, w, k, now)));
    const Color col = w->color ? hex(w->color) : node_accent(r, n);
    if (analog_on(r, n)) {
        an_light(c, z, v, col);
        return;
    }
    const Color off = {34, 36, 34, 255};
    const Color mix = {(unsigned char)(off.r + (col.r - off.r) * v), (unsigned char)(off.g + (col.g - off.g) * v),
                       (unsigned char)(off.b + (col.b - off.b) * v), 255};
    if (v > 0.05f) fd_circle(c, FW_LIGHT_R * 2.4f * z, Fade(col, 0.22f * v));
    fd_circle(c, FW_LIGHT_R * z, mix);
}

static void draw_meter(RackUi* r, const FwNode* n, const FwPanelWidget* w, double now) {
    RackLight* l = light_slot(r, (n->id << 8) | 255);
    float pk[2] = {0, 0}, pre = 0;
    fw_output_take_peaks((FwOutput*)n->m, &pk[0], &pk[1], &pre);
    const float fall = powf(10.0f, -26.0f * GetFrameTime() / 20.0f); // 26 dB/s
    for (int c = 0; c < 2; ++c) {
        l->meter[c] = fmaxf(pk[c], l->meter[c] * fall);
        if (pk[c] >= l->hold[c] || now > l->hold_time[c]) {
            l->hold[c] = pk[c];
            l->hold_time[c] = now + 1.5;
        }
    }
    if (pre > FW_OUT_KNEE) l->limit_until = now + 0.25;
    const RkRect pr = rk_node_rect(n);
    const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + w->x, pr.y + w->y});
    const float z = r->view.zoom, bw = (w->w / 2 - 6) * z;
    if (analog_on(r, n)) {
        an_meter((Rectangle){tl.x + 4 * z, tl.y + 2 * z, bw, (w->h - 4) * z}, l->meter[0], l->hold[0], z);
        an_meter((Rectangle){tl.x + w->w * z / 2 + 2 * z, tl.y + 2 * z, bw, (w->h - 4) * z}, l->meter[1], l->hold[1], z);
        if (now < l->limit_until) DrawRectangle((int)tl.x, (int)tl.y, (int)(w->w * z), (int)fmaxf(2, 3 * z), (Color){240, 70, 56, 255});
        return;
    }
    ui_meter((Rectangle){tl.x + 4 * z, tl.y + 2 * z, bw, (w->h - 4) * z}, l->meter[0], l->hold[0]);
    ui_meter((Rectangle){tl.x + w->w * z / 2 + 2 * z, tl.y + 2 * z, bw, (w->h - 4) * z}, l->meter[1], l->hold[1]);
    if (now < l->limit_until) DrawRectangle((int)tl.x, (int)tl.y, (int)(w->w * z), (int)fmaxf(2, 3 * z), UI_REC);
}

static void draw_pad(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k, double now) {
    RackLight* l = light_slot(r, (n->id << 8) | k);
    const FwModuleClass* cls = n->m->cls;
    const float hits = cls == &fw_snare_class ? (float)fw_snare_hits((const FwSnare*)n->m)
                       : cls == &fw_hat_class ? (float)fw_hat_hits((const FwHat*)n->m)
                                              : (float)fw_kick_hits((const FwKick*)n->m);
    if (l->last >= 0 && hits != l->last) l->flash_until = now + 0.16;
    l->last = hits;
    const RkRect pr = rk_node_rect(n);
    const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + w->x, pr.y + w->y});
    const Rectangle sr = {tl.x, tl.y, w->w * r->view.zoom, w->h * r->view.zoom};
    if (l->flash_until > now) DrawRectangleRounded(sr, 0.15f, 6, Fade(UI_WARN, 0.7f * (float)((l->flash_until - now) / 0.16)));
    if (is_hover(r, n->id, k) || (r->mode == RACK_PAD && r->knob_id == n->id))
        DrawRectangleRoundedLinesEx(sr, 0.15f, 6, 1.5f, UI_TEXT_DIM);
}

// ---------------------------------------------------------------- step grids

static void draw_grid(RackUi* r, const FwNode* n, const FwPanelWidget* w) {
    const RkRect pr = rk_node_rect(n);
    const float z = r->view.zoom;
    const int rows = rk_grid_rows(w->index);
    const bool analog = analog_on(r, n);
    const Color on_col = analog ? (Color){110, 222, 110, 255} : UI_FERN, acc_col = analog ? (Color){244, 184, 64, 255} : UI_WARN,
                slide_col = {127, 184, 224, 255};
    for (int row = 0; row < rows; ++row) {
        const int play = rk_grid_playhead(n->m, w->index, row);
        for (int col = 0; col < RK_GRID_COLS; ++col) {
            float x, y, wd, ht;
            rk_grid_cell_rect(w, row, col, &x, &y, &wd, &ht);
            const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + x, pr.y + y});
            const Rectangle c = {tl.x + 1.0f * z, tl.y + 1.0f * z, (wd - 2.0f) * z, (ht - 2.0f) * z};
            const RkCellView v = rk_grid_cell_view(n->m, w->index, row, col);
            const bool beat = col % 4 == 0;
            if (analog) { // lit hardware keys; STEP SEQ's pitch row: LED columns
                const float alpha = (v.in_length ? 1.0f : 0.35f) * (v.muted ? 0.35f : 1.0f) * (0.35f + 0.65f * v.prob / 100.0f);
                const Rectangle k = {c.x + 0.8f * z, c.y + 0.8f * z, c.width - 1.6f * z, c.height - 1.6f * z};
                if (w->index == FW_GRID_DRUM_SEQ) {
                    an_step_key(k, z, beat, v.in_length, v.accent ? acc_col : on_col, v.on ? alpha : 0.0f, col == play);
                } else if (row == 0) {
                    an_pitch_leds(c, z, v.pitch, FW_STEP_PITCH_MAX, v.on, alpha, on_col, col == play);
                    if (z >= 0.9f && v.on) {
                        const char* t = TextFormat("%+d", v.pitch);
                        const int fs = (int)lroundf(8 * z);
                        an_text(t, c.x + c.width / 2 - an_text_width(t, fs) / 2, c.y + 1 * z, fs, (Color){226, 222, 206, 255});
                    }
                } else {
                    const int lit = row == 1 ? v.on : row == 2 ? v.accent : v.slide;
                    an_step_key(k, z, beat, v.in_length, row == 1 ? on_col : row == 2 ? acc_col : slide_col,
                                lit ? (row == 1 ? alpha : 1.0f) : 0.0f, col == play);
                    if (row == 1 && v.ratchet > 1)
                        for (int q = 0; q < v.ratchet; ++q)
                            DrawCircleV((Vector2){k.x + k.width * (q + 0.5f) / v.ratchet, k.y + k.height - 3 * z}, 1.6f * z, (Color){12, 14, 13, 255});
                }
                if (v.nudge && (w->index == FW_GRID_DRUM_SEQ || row == 1)) {
                    const float cx = c.x + c.width / 2, len = (float)v.nudge / (float)-FW_SEQ_NUDGE_MIN * (c.width / 2);
                    const float th = fmaxf(1.5f, 2.0f * z), y0 = c.y + c.height - th - 1.0f * z;
                    const Color nc = {236, 214, 120, 255};
                    DrawRectangleRec((Rectangle){len < 0 ? cx + len : cx, y0, fabsf(len) + 1.0f, th}, nc);
                    DrawRectangleRec((Rectangle){cx + len - (len < 0 ? 0.0f : th), y0 - 3.0f * z, th, th + 3.0f * z}, nc);
                }
                continue;
            }
            Color bg = beat ? (Color){44, 49, 46, 255} : (Color){34, 38, 36, 255};
            if (!v.in_length) bg = (Color){22, 24, 23, 255};
            DrawRectangleRec(c, bg);
            const float alpha = (v.in_length ? 1.0f : 0.35f) * (v.muted ? 0.35f : 1.0f) * (0.35f + 0.65f * v.prob / 100.0f);
            if (w->index == FW_GRID_DRUM_SEQ) {
                if (v.on) {
                    DrawRectangleRec(c, Fade(v.accent ? acc_col : on_col, alpha));
                    if (v.accent) DrawRectangleLinesEx(c, fmaxf(1.0f, 1.5f * z), Fade(WHITE, 0.6f * alpha));
                }
            } else if (row == 0) {
                // Pitch bar from the middle line.
                const float mid = c.y + c.height / 2;
                const float hgt = (float)v.pitch / FW_STEP_PITCH_MAX * (c.height / 2);
                const Color bc = Fade(v.on ? on_col : UI_TEXT_DIM, v.on ? alpha : 0.4f);
                if (hgt >= 0) DrawRectangleRec((Rectangle){c.x + 2 * z, mid - hgt - 1, c.width - 4 * z, hgt + 2}, bc);
                else DrawRectangleRec((Rectangle){c.x + 2 * z, mid - 1, c.width - 4 * z, -hgt + 2}, bc);
                DrawRectangleRec((Rectangle){c.x, mid - 0.5f, c.width, 1}, (Color){70, 76, 72, 255});
                if (z >= 0.9f && v.on) {
                    const char* t = TextFormat("%+d", v.pitch);
                    const int fs = (int)(7 * z);
                    DrawText(t, (int)(c.x + c.width / 2 - MeasureText(t, fs) / 2.0f), (int)(c.y + 2 * z), fs, UI_TEXT_DIM);
                }
            } else {
                const int lit = row == 1 ? v.on : row == 2 ? v.accent : v.slide;
                if (lit) DrawRectangleRec(c, Fade(row == 1 ? on_col : row == 2 ? acc_col : slide_col, row == 1 ? alpha : 1.0f));
                if (row == 1 && v.ratchet > 1) // ratchet: one dot a note
                    for (int k = 0; k < v.ratchet; ++k)
                        DrawCircleV((Vector2){c.x + c.width * (k + 0.5f) / v.ratchet, c.y + c.height - 3 * z}, 1.6f * z,
                                    (Color){12, 14, 13, 255});
            }
            // Micro-timing: a mark from the middle toward the side the step moves (gate row / drum cell).
            if (v.nudge && (w->index == FW_GRID_DRUM_SEQ || row == 1)) {
                const float cx = c.x + c.width / 2, len = (float)v.nudge / (float)-FW_SEQ_NUDGE_MIN * (c.width / 2);
                const float th = fmaxf(1.5f, 2.0f * z), y0 = c.y + c.height - th - 1.0f * z;
                const Color nc = {236, 214, 120, 255};
                DrawRectangleRec((Rectangle){len < 0 ? cx + len : cx, y0, fabsf(len) + 1.0f, th}, nc);
                DrawRectangleRec((Rectangle){cx + len - (len < 0 ? 0.0f : th), y0 - 3.0f * z, th, th + 3.0f * z}, nc);
            }
            if (col == play) DrawRectangleLinesEx(c, fmaxf(1.0f, 2.0f * z), WHITE);
        }
    }
}

// ---------------------------------------------------------------- PADS

static RackPadsLights* pads_lights(RackUi* r, int id) {
    RackPadsLights* free_slot = NULL;
    for (int i = 0; i < RACK_PADS_MAX; ++i) {
        if (r->pads_lights[i].id == id) return &r->pads_lights[i];
        if (!free_slot && (!r->pads_lights[i].id || !fw_graph_node(&r->engine->graph, r->pads_lights[i].id)))
            free_slot = &r->pads_lights[i];
    }
    if (!free_slot) free_slot = &r->pads_lights[0];
    memset(free_slot, 0, sizeof *free_slot);
    free_slot->id = id;
    for (int k = 0; k < 16; ++k) free_slot->last[k] = ~0u; // first look: no flash
    return free_slot;
}

static void draw_pads(RackUi* r, const FwNode* n, const FwPanelWidget* w, double now) {
    const FwPads* p = (const FwPads*)n->m;
    RackPadsLights* l = pads_lights(r, n->id);
    const RkRect pr = rk_node_rect(n);
    const float z = r->view.zoom;
    const int learning = fw_pads_learning(p);
    const bool keys = r->key_pads_id == n->id;
    for (int pad = 0; pad < FW_PADS_N; ++pad) {
        const unsigned hits = fw_pads_hits(p, pad);
        if (l->last[pad] != ~0u && hits != l->last[pad]) {
            l->until[pad] = now + 0.18;
            l->vel[pad] = fw_pads_last_velocity(p, pad);
        }
        l->last[pad] = hits;
        int row, col;
        rk_pads_cell(pad, &row, &col);
        float x, y, wd, ht;
        rk_grid_cell_rect(w, row, col, &x, &y, &wd, &ht);
        const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + x, pr.y + y});
        const Rectangle c = {tl.x + 2.5f * z, tl.y + 2.5f * z, (wd - 5.0f) * z, (ht - 5.0f) * z};
        const bool jack = pad < FW_PADS_JACKS;
        const bool held_ = (r->mode == RACK_PADS && r->pads_id == n->id && r->pads_pad == pad) || (keys && (r->key_pads_down >> pad) & 1u);
        if (analog_on(r, n)) {
            const float fl = l->until[pad] > now ? (float)((l->until[pad] - now) / 0.18) * (0.35f + 0.65f * l->vel[pad] / 127.0f) : 0.0f;
            an_pad(c, z, jack, fl, l->vel[pad] >= RK_PADS_ACCENT_VEL ? (Color){244, 184, 64, 255} : (Color){227, 155, 79, 255},
                   learning == pad ? 2 : held_ ? 1 : 0, 0.5f + 0.5f * sinf((float)now * 9.0f));
            if (z < 0.55f) continue;
            const int fk = (int)lroundf(12 * z), fs = (int)lroundf(fmaxf(7.0f, 8.0f * z));
            const Color txt = {226, 222, 206, 255}, dim = {176, 174, 162, 255};
            an_text(rk_pads_key_label(pad), c.x + 4 * z, c.y + 3 * z, fk, keys ? txt : dim);
            char lab[40];
            rk_pads_label(&r->engine->graph, n->id, pad, lab, sizeof lab);
            if (learning == pad) snprintf(lab, sizeof lab, "play a note");
            if (lab[0]) {
                float tw = an_text_width(lab, fs);
                while (tw > c.width - 4 * z && strlen(lab) > 3) {
                    lab[strlen(lab) - 3] = '\0';
                    strcat(lab, "..");
                    tw = an_text_width(lab, fs);
                }
                an_text(lab, c.x + c.width / 2 - tw / 2, c.y + c.height / 2 - fs / 2.0f + 2 * z, fs, txt);
            }
            char note[12];
            const uint32_t word = fw_data_get(&p->m, pad);
            fw_midi_note_name(fw_pads_note(word), note, sizeof note);
            an_text(note, c.x + c.width - an_text_width(note, fs) - 4 * z, c.y + c.height - fs - 3 * z, fs, dim);
            if (fw_pads_track(word))
                an_text(TextFormat("T%d", fw_pads_track(word)), c.x + 4 * z, c.y + c.height - fs - 3 * z, fs, (Color){110, 222, 110, 220});
            continue;
        }
        DrawRectangleRounded(c, 0.12f, 6, jack ? (Color){52, 50, 46, 255} : (Color){42, 42, 40, 255});
        if (l->until[pad] > now) { // lit: brighter for a harder hit
            const float a = (float)((l->until[pad] - now) / 0.18) * (0.35f + 0.65f * l->vel[pad] / 127.0f);
            DrawRectangleRounded(c, 0.12f, 6, Fade(l->vel[pad] >= RK_PADS_ACCENT_VEL ? UI_WARN : (Color){227, 155, 79, 255}, a));
        }
        const bool held = (r->mode == RACK_PADS && r->pads_id == n->id && r->pads_pad == pad) ||
                          (keys && (r->key_pads_down >> pad) & 1u);
        if (learning == pad) {
            const float pulse = 0.5f + 0.5f * sinf((float)now * 9.0f);
            DrawRectangleRoundedLinesEx(c, 0.12f, 6, 2.0f * z, Fade((Color){127, 184, 224, 255}, 0.4f + 0.6f * pulse));
        } else {
            DrawRectangleRoundedLinesEx(c, 0.12f, 6, fmaxf(1.0f, z), held ? WHITE : (Color){78, 76, 70, 255});
        }
        if (z < 0.55f) continue;
        // Key label (big, top-left), what it plays (middle), note (bottom-right).
        const int fk = (int)(12 * z), fs = (int)fmaxf(6.0f, 7.5f * z);
        DrawText(rk_pads_key_label(pad), (int)(c.x + 4 * z), (int)(c.y + 3 * z), fk, keys ? UI_TEXT : UI_TEXT_DIM);
        char lab[40];
        rk_pads_label(&r->engine->graph, n->id, pad, lab, sizeof lab);
        if (learning == pad) snprintf(lab, sizeof lab, "play a note");
        if (lab[0]) {
            int tw = MeasureText(lab, fs);
            while (tw > c.width - 4 * z && strlen(lab) > 3) { // too long: cut, with ..
                lab[strlen(lab) - 3] = '\0';
                strcat(lab, "..");
                tw = MeasureText(lab, fs);
            }
            DrawText(lab, (int)(c.x + c.width / 2 - tw / 2.0f), (int)(c.y + c.height / 2 - fs / 2.0f + 2 * z), fs, UI_TEXT);
        }
        char note[12];
        const uint32_t word = fw_data_get(&p->m, pad);
        fw_midi_note_name(fw_pads_note(word), note, sizeof note);
        const int nw = MeasureText(note, fs);
        DrawText(note, (int)(c.x + c.width - nw - 4 * z), (int)(c.y + c.height - fs - 3 * z), fs, UI_TEXT_DIM);
        if (fw_pads_track(word)) DrawText(TextFormat("T%d", fw_pads_track(word)), (int)(c.x + 4 * z),
                                          (int)(c.y + c.height - fs - 3 * z), fs, Fade(UI_FERN, 0.8f));
    }
}

// Every frame: what the pads played goes into the DRUM SEQ when RECORD is
// on, MIDI learn results are stored, Esc stops learning.
static void pads_service(RackUi* r, bool keys_free) {
    FwGraph* g = &r->engine->graph;
    for (int i = 0; i < g->n_nodes; ++i) {
        FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE || n->m->cls != &fw_pads_class) continue;
        FwPads* p = (FwPads*)n->m;
        RkPadsTake* take = NULL; // this module's record pass
        for (int k = 0; k < RACK_PADS_MAX && !take; ++k)
            if (r->pads_takes[k].id == n->id) take = &r->pads_takes[k];
        for (int k = 0; k < RACK_PADS_MAX && !take; ++k)
            if (!r->pads_takes[k].id || !fw_graph_node(g, r->pads_takes[k].id)) take = &r->pads_takes[k];
        if (!take) take = &r->pads_takes[0];
        int missed = 0;
        RkPadsRecorded last = {0}, why = {0};
        const int wrote = rk_pads_service(&r->edit, take, n->id, &last, &why, &missed);
        if (wrote)
            set_status(r, TextFormat("Recorded track %d step %d%s, pattern %c%s  (Ctrl+Z to undo)", last.track + 1, last.step + 1,
                                     last.accent ? " accent" : "", 'A' + last.pattern,
                                     last.nudge ? TextFormat(", %+.1f%% of a step off the grid (FREE)", last.nudge * 100.0 / FW_SEQ_NUDGE_ONE) : ""));
        else if (missed)
            set_status(r, TextFormat("%s RECORD: not recorded, %s", n->label, rk_pads_rec_reason_text(why.reason)));
        int pad, note;
        if (rk_pads_apply_learned(&r->edit, n->id, &pad, &note)) {
            char name[8];
            fw_midi_note_name(note, name, sizeof name);
            set_status(r, TextFormat("%s pad %d now plays on note %d (%s)  (Ctrl+Z to undo)", n->label, pad + 1, note, name));
        }
        if (keys_free && fw_pads_learning(p) >= 0 && IsKeyPressed(KEY_ESCAPE)) {
            fw_pads_learn_arm(p, -1);
            set_status(r, "MIDI learn cancelled");
        }
    }
}

int rack_ui_pads_key(RackUi* r, int pad, bool down, bool accent) {
    FwNode* n = fw_graph_find_type(&r->engine->graph, "PADS");
    if (!n || pad < 0 || pad >= FW_PADS_N) {
        r->key_pads_id = 0, r->key_pads_down = 0;
        return 0;
    }
    if (n->id != r->key_pads_id) r->key_pads_id = n->id, r->key_pads_down = 0;
    FwPads* p = (FwPads*)n->m;
    if (down) {
        fw_pads_press(p, pad, rk_pads_key_velocity(fw_param_target_value(&n->m->params[FW_PADS_P_KEY_VEL]), accent));
        r->key_pads_down |= 1u << pad;
    } else {
        fw_pads_release(p, pad);
        r->key_pads_down &= ~(1u << pad);
    }
    return 1;
}

void rack_ui_pads_keys_release(RackUi* r) {
    FwNode* n = r->key_pads_id ? fw_graph_node(&r->engine->graph, r->key_pads_id) : NULL;
    if (n && n->m->cls == &fw_pads_class)
        for (int k = 0; k < FW_PADS_N; ++k)
            if ((r->key_pads_down >> k) & 1u) fw_pads_release((FwPads*)n->m, k);
    r->key_pads_down = 0;
}

static void list_scales(RackUi* r) {
    if (r->n_scales) return;
    for (int i = 0; i < fw_scale_builtin_count() && r->n_scales < RACK_SCALES_MAX; ++i) r->scales[r->n_scales++] = *fw_scale_builtin(i);
    if (!DirectoryExists("scales")) return;
    FilePathList files = LoadDirectoryFilesEx("scales", ".scl", false);
    for (unsigned i = 0; i < files.count && r->n_scales < RACK_SCALES_MAX; ++i) {
        char err[96];
        if (fw_scale_load_file(files.paths[i], &r->scales[r->n_scales], err, sizeof err) == 0) ++r->n_scales;
    }
    UnloadDirectoryFiles(files);
}

static void list_tunings(RackUi* r) {
    if (r->n_tunings) return;
    FwTuningSpec d;
    fw_tuning_spec_default(&d);
    r->tunings[r->n_tunings++] = d.scale; // 12-TET
    FwKbm none;
    fw_kbm_default(&none);
    snprintf(none.name, sizeof none.name, "no mapping");
    r->kbms[r->n_kbms++] = none;
    if (!DirectoryExists("scales")) return;
    FilePathList files = LoadDirectoryFilesEx("scales", ".scl", false);
    for (unsigned i = 0; i < files.count && r->n_tunings < RACK_SCALES_MAX; ++i) {
        char err[96];
        if (fw_scale_load_file(files.paths[i], &r->tunings[r->n_tunings], err, sizeof err) != 0) continue;
        int dup = 0; // (a file named like one already listed, e.g. "12-TET": once is enough)
        for (int k = 0; k < r->n_tunings; ++k) dup |= strcmp(r->tunings[k].name, r->tunings[r->n_tunings].name) == 0;
        if (!dup) ++r->n_tunings;
    }
    UnloadDirectoryFiles(files);
    files = LoadDirectoryFilesEx("scales", ".kbm", false);
    for (unsigned i = 0; i < files.count && r->n_kbms < RACK_SCALES_MAX; ++i) {
        char err[96];
        if (fw_kbm_load_file(files.paths[i], &r->kbms[r->n_kbms], err, sizeof err) == 0) ++r->n_kbms;
    }
    UnloadDirectoryFiles(files);
}

const FwScale* rack_ui_tunings(RackUi* r, int* n) {
    list_tunings(r);
    *n = r->n_tunings;
    return r->tunings;
}

const FwKbm* rack_ui_kbms(RackUi* r, int* n) {
    list_tunings(r);
    *n = r->n_kbms;
    return r->kbms;
}

// The scale / mapping a chooser shows (from the module's data words).
static const char* chooser_name(const FwNode* n, int which, char* buf, int len) {
    uint32_t w[FW_TUNING_WORDS] = {0};
    const int nd = fw_data_count(n->m) < FW_TUNING_WORDS ? fw_data_count(n->m) : FW_TUNING_WORDS;
    for (int i = 0; i < nd; ++i) w[i] = fw_data_get(n->m, i);
    FwScale s;
    if (which != FW_SCW_KBM) {
        snprintf(buf, (size_t)len, "%s", fw_scale_from_words(w, &s) == 0 ? s.name : "?");
        return buf;
    }
    FwKbm k;
    int has;
    if (fw_tuning_from_words(w, &s, &has, &k) != 0 || !has) snprintf(buf, (size_t)len, "no mapping");
    else snprintf(buf, (size_t)len, "%s", k.name[0] ? k.name : "mapping");
    return buf;
}

// FREE TIME's display: the latency the lookahead adds.
static void draw_ft_latency(RackUi* r, const FwNode* n, const FwPanelWidget* w) {
    const RkRect nr = rk_node_rect(n);
    const float z = r->view.zoom;
    const RkVec tl = rk_to_screen(&r->view, (RkVec){nr.x + w->x, nr.y + w->y});
    const FwFreeTime* f = (const FwFreeTime*)n->m;
    const char* t = TextFormat("LATENCY %.1f ms", fw_free_time_latency_ms(f));
    if (analog_on(r, n)) {
        int fs = (int)lroundf(9 * z);
        while (fs > 6 && an_text_width(t, fs) > (w->w - 8) * z) --fs;
        an_display_text(t, tl.x + w->w * z / 2, tl.y + 2 * z, fs, true);
        const int lit = fw_free_time_early_clipped(f);
        const char* c = "EARLY CLIPPED";
        int cs = (int)lroundf(8 * z);
        while (cs > 5 && an_text_width(c, cs) + 10 * z > (w->w - 8) * z) --cs;
        const float cw = an_text_width(c, cs) + 10 * z, cx = tl.x + (w->w * z - cw) / 2, cy = tl.y + (w->h - 3) * z - cs;
        an_light((Vector2){cx + 3 * z, cy + cs / 2.0f}, z * 0.65f, lit ? 1.0f : 0.0f, (Color){240, 70, 56, 255});
        an_text(c, cx + 10 * z, cy, cs, lit ? (Color){255, 120, 96, 255} : (Color){110, 80, 52, 255});
        return;
    }
    int fs = (int)(8 * z);
    while (fs > 5 && MeasureText(t, fs) > (w->w - 8) * z) --fs;
    DrawText(t, (int)(tl.x + (w->w * z - MeasureText(t, fs)) / 2), (int)(tl.y + 2 * z), fs, UI_WARN);
    // EARLY CLIPPED: a hit wanted earlier than LOOKAHEAD allows (lit for a second after one).
    const int lit = fw_free_time_early_clipped(f);
    const char* c = "EARLY CLIPPED";
    int cs = (int)(7 * z);
    while (cs > 4 && MeasureText(c, cs) + 10 * z > (w->w - 8) * z) --cs;
    const float cw = MeasureText(c, cs) + 10 * z, cx = tl.x + (w->w * z - cw) / 2, cy = tl.y + (w->h - 4) * z - cs;
    DrawCircleV((Vector2){cx + 3 * z, cy + cs / 2.0f}, 2.5f * z, lit ? (Color){240, 80, 60, 255} : (Color){60, 40, 38, 255});
    DrawText(c, (int)(cx + 10 * z), (int)cy, cs, lit ? (Color){240, 110, 90, 255} : (Color){78, 70, 66, 255});
}

static void draw_readout(RackUi* r, const FwNode* n, const FwPanelWidget* w) {
    if (n->m->cls == &fw_free_time_class) {
        draw_ft_latency(r, n, w);
        return;
    }
    const FwPitchReading pr = fw_pitch_readout_get((const FwPitchReadout*)n->m);
    const RkRect nr = rk_node_rect(n);
    const float z = r->view.zoom;
    const RkVec tl = rk_to_screen(&r->view, (RkVec){nr.x + w->x, nr.y + w->y});
    const float cx = tl.x + w->w * z / 2;
    if (analog_on(r, n)) { // the backlit display
        const int PX10 = (int)lroundf(10 * z), PX9 = (int)lroundf(9 * z);
        if (!pr.patched) {
            an_display_text("patch a pitch", cx, tl.y + 58 * z, PX10, false);
            return;
        }
        char name[16];
        float cents;
        fw_pitch_name(pr.volts, pr.a_hz, name, sizeof name, &cents);
        const bool in_tune = fabsf(cents) < 3.0f;
        an_display_text(name, cx, tl.y + 6 * z, (int)lroundf(26 * z), true);
        an_display_text(TextFormat("%+.1f ct", cents), cx, tl.y + 36 * z, (int)lroundf(11 * z), in_tune);
        // A row of LEDs, -50 .. +50 cents: lit at the reading, the middle one green when in tune.
        const int nled = 11;
        const float bx = tl.x + 8 * z, bw = (w->w - 16) * z, by = tl.y + 54 * z;
        const int at = (int)lroundf((0.5f + fmaxf(-0.5f, fminf(0.5f, cents / 100.0f))) * (nled - 1));
        for (int i = 0; i < nled; ++i) {
            const Color col = i == nled / 2 ? (Color){110, 222, 110, 255} : (Color){255, 190, 96, 255};
            an_light((Vector2){bx + bw * i / (nled - 1), by}, z * 0.55f, i == at ? 1.0f : 0.0f, col);
        }
        an_display_text(TextFormat("%.2f Hz", fw_pitch_hz(pr.volts)), cx, tl.y + 70 * z, PX9, false);
        an_display_text(TextFormat("A = %.1f Hz", pr.a_hz), cx, tl.y + 84 * z, PX9, false);
        an_display_text(pr.degree >= 0 ? TextFormat("degree %d of %d", pr.degree, pr.n_degrees) : "no notes mapped", cx, tl.y + 104 * z,
                        (int)lroundf(11 * z), true);
        an_display_text(TextFormat("%+.1f ct off it", pr.deg_cents), cx, tl.y + 122 * z, PX9, fabsf(pr.deg_cents) < 3.0f);
        return;
    }
    if (!pr.patched) {
        const char* t = "patch a pitch";
        DrawText(t, (int)(cx - MeasureText(t, (int)(8 * z)) / 2), (int)(tl.y + 60 * z), (int)(8 * z), UI_TEXT_DIM);
        return;
    }
    char name[16];
    float cents;
    fw_pitch_name(pr.volts, pr.a_hz, name, sizeof name, &cents);
    const int big = (int)(22 * z), mid = (int)(10 * z), small = (int)(8 * z);
    DrawText(name, (int)(cx - MeasureText(name, big) / 2), (int)(tl.y + 10 * z), big, UI_TEXT);
    const Color ok = {158, 224, 138, 255};
    const char* ct = TextFormat("%+.1f ct", cents);
    DrawText(ct, (int)(cx - MeasureText(ct, mid) / 2), (int)(tl.y + 38 * z), mid, fabsf(cents) < 3.0f ? ok : UI_WARN);
    // A needle: -50 .. +50 cents.
    const float bx = tl.x + 8 * z, bw = (w->w - 16) * z, by = tl.y + 56 * z;
    DrawRectangle((int)bx, (int)by, (int)bw, (int)fmaxf(1.0f, 2 * z), (Color){60, 66, 62, 255});
    DrawRectangle((int)(bx + bw / 2), (int)(by - 3 * z), (int)fmaxf(1.0f, z), (int)(8 * z), UI_TEXT_DIM);
    DrawRectangle((int)(bx + bw * (0.5f + cents / 100.0f) - z), (int)(by - 5 * z), (int)fmaxf(2.0f, 2 * z), (int)(12 * z),
                  fabsf(cents) < 3.0f ? ok : UI_WARN);
    const char* hz = TextFormat("%.2f Hz", fw_pitch_hz(pr.volts));
    DrawText(hz, (int)(cx - MeasureText(hz, small) / 2), (int)(tl.y + 72 * z), small, UI_TEXT_DIM);
    const char* at = TextFormat("A = %.1f Hz", pr.a_hz);
    DrawText(at, (int)(cx - MeasureText(at, small) / 2), (int)(tl.y + 86 * z), small, UI_TEXT_DIM);
    const char* dg = pr.degree >= 0 ? TextFormat("degree %d of %d", pr.degree, pr.n_degrees) : "no notes mapped";
    DrawText(dg, (int)(cx - MeasureText(dg, mid) / 2), (int)(tl.y + 108 * z), mid, UI_TEXT);
    const char* dc = TextFormat("%+.1f ct off it", pr.deg_cents);
    DrawText(dc, (int)(cx - MeasureText(dc, small) / 2), (int)(tl.y + 126 * z), small,
             fabsf(pr.deg_cents) < 3.0f ? ok : UI_TEXT_DIM);
}

static void draw_scale(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k) {
    if (w->index == FW_SCW_RESEED) { // FREE TIME: a button
        const RkRect pr = rk_node_rect(n);
        const float z = r->view.zoom;
        const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + w->x, pr.y + w->y});
        if (analog_on(r, n)) {
            const int fs = (int)lroundf(10 * z);
            an_text("RESEED", tl.x + (w->w * z - an_text_width("RESEED", fs)) / 2, tl.y + (w->h * z - fs) / 2, fs, (Color){226, 222, 206, 255});
            if (is_hover(r, n->id, k)) DrawRectangleLinesEx((Rectangle){tl.x, tl.y, w->w * z, w->h * z}, 1.5f, (Color){255, 190, 96, 160});
            return;
        }
        const int fs = (int)(9 * z);
        DrawText("RESEED", (int)(tl.x + (w->w * z - MeasureText("RESEED", fs)) / 2), (int)(tl.y + (w->h * z - fs) / 2), fs,
                 UI_TEXT);
        if (is_hover(r, n->id, k)) DrawRectangleLinesEx((Rectangle){tl.x, tl.y, w->w * z, w->h * z}, 1.5f, UI_TEXT_DIM);
        return;
    }
    char nb[FW_SCALE_NAME + 8];
    const char* name = chooser_name(n, w->index, nb, sizeof nb);
    const RkRect pr = rk_node_rect(n);
    const float z = r->view.zoom;
    const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + w->x, pr.y + w->y});
    if (analog_on(r, n)) { // the backlit display, small arrows either side
        int fs = (int)lroundf(10 * z);
        while (fs > 6 && an_text_width(name, fs) > (w->w - 22) * z) --fs;
        an_display_text(name, tl.x + w->w * z / 2, tl.y + (w->h * z - fs) / 2, fs, true);
        const float ay = tl.y + w->h * z / 2, aw = 3.0f * z;
        const Color ac = is_hover(r, n->id, k) ? (Color){255, 190, 96, 255} : (Color){160, 112, 58, 255};
        DrawTriangle((Vector2){tl.x + 5 * z, ay}, (Vector2){tl.x + 5 * z + aw, ay + aw}, (Vector2){tl.x + 5 * z + aw, ay - aw}, ac);
        DrawTriangle((Vector2){tl.x + (w->w - 5) * z, ay}, (Vector2){tl.x + (w->w - 5) * z - aw, ay - aw}, (Vector2){tl.x + (w->w - 5) * z - aw, ay + aw}, ac);
        return;
    }
    int fs = (int)(9 * z);
    while (fs > 5 && MeasureText(name, fs) > (w->w - 20) * z) --fs;
    DrawText(name, (int)(tl.x + (w->w * z - MeasureText(name, fs)) / 2), (int)(tl.y + (w->h * z - fs) / 2), fs, UI_TEXT);
    DrawText("<", (int)(tl.x + 4 * z), (int)(tl.y + (w->h * z - fs) / 2), fs, UI_TEXT_DIM);
    DrawText(">", (int)(tl.x + (w->w - 9) * z), (int)(tl.y + (w->h * z - fs) / 2), fs, UI_TEXT_DIM);
    if (is_hover(r, n->id, k))
        DrawRectangleLinesEx((Rectangle){tl.x, tl.y, w->w * z, w->h * z}, 1.5f, UI_TEXT_DIM);
}

// GAMEPAD's display: the controller's name, the sticks (where the CV is,
// after deadzone / invert / range; the deadzone as a ring), L2 / R2.
#define RK_MENU_GAMEPAD (-10) // step_menu_kind of the controller picker
static void draw_gamepad(RackUi* r, const FwNode* n, const FwPanelWidget* w, int k) {
    const FwGamepad* g = (const FwGamepad*)n->m;
    const RkRect pr = rk_node_rect(n);
    const float z = r->view.zoom;
    const RkVec tl = rk_to_screen(&r->view, (RkVec){pr.x + w->x, pr.y + w->y});
    const Rectangle box = {tl.x, tl.y, w->w * z, w->h * z};
    const int connected = atomic_load_explicit(&((FwGamepad*)g)->connected, memory_order_relaxed);
    const Color lit = {240, 186, 70, 255};
    switch (w->index) {
    case FW_GPW_NAME: {
        const char* t = TextFormat("%s   (click: choose the controller)", g->status);
        if (analog_on(r, n)) {
            int fs = (int)lroundf(10 * z);
            while (fs > 6 && an_text_width(t, fs) > (w->w - 10) * z) --fs;
            an_text(t, tl.x + 5 * z, tl.y + (w->h * z - fs) / 2, fs, connected ? (Color){255, 190, 96, 255} : (Color){160, 112, 58, 255});
            if (is_hover(r, n->id, k)) DrawRectangleLinesEx(box, 1.5f, (Color){255, 190, 96, 160});
            break;
        }
        int fs = (int)(9 * z);
        while (fs > 5 && MeasureText(t, fs) > (w->w - 8) * z) --fs;
        DrawText(t, (int)(tl.x + 4 * z), (int)(tl.y + (w->h * z - fs) / 2), fs, connected ? UI_FERN : UI_TEXT_DIM);
        if (is_hover(r, n->id, k)) DrawRectangleLinesEx(box, 1.5f, UI_TEXT_DIM);
        break;
    }
    case FW_GPW_LSTICK:
    case FW_GPW_RSTICK: {
        const int st = w->index == FW_GPW_RSTICK;
        const float range = fw_param_target_value(&n->m->params[st ? FW_GP_P_R_RANGE : FW_GP_P_L_RANGE]);
        const float dead = fw_param_target_value(&n->m->params[st ? FW_GP_P_R_DEAD : FW_GP_P_L_DEAD]);
        const float x = range > 1e-3f ? fw_gamepad_out(g, 2 * st) / range : 0.0f;
        const float y = range > 1e-3f ? fw_gamepad_out(g, 2 * st + 1) / range : 0.0f;
        const Vector2 c = {box.x + box.width / 2, box.y + box.height / 2};
        const float rad = box.width / 2 - 3 * z;
        if (dead > 0.0f) DrawCircleLinesV(c, rad * dead, (Color){70, 78, 72, 255});
        const Vector2 dot = {c.x + x * rad, c.y - y * rad};
        DrawLineEx(c, dot, fmaxf(1.0f, z), (Color){120, 110, 80, 255});
        DrawCircleV(dot, 3.5f * z, connected ? lit : UI_TEXT_DIM);
        break;
    }
    case FW_GPW_L2:
    case FW_GPW_R2: {
        const float v = fw_gamepad_out(g, w->index == FW_GPW_R2 ? FW_GP_AXIS_R2 : FW_GP_AXIS_L2) / FW_GATE_HIGH_V;
        const float h = fminf(fmaxf(v, 0.0f), 1.0f) * (box.height - 2 * z);
        DrawRectangleRec((Rectangle){box.x + z, box.y + box.height - z - h, box.width - 2 * z, h}, connected ? lit : UI_TEXT_DIM);
        if (w->index == FW_GPW_R2) // the accent threshold
            DrawLineEx((Vector2){box.x - 2 * z, box.y + box.height / 2}, (Vector2){box.x + box.width + 2 * z, box.y + box.height / 2},
                       fmaxf(1.0f, z * 0.75f), UI_REC);
        break;
    }
    default: break;
    }
}

// The controller picker: auto + the connected controllers.
static void open_gamepad_menu(RackUi* r, const FwNode* n) {
    r->n_step_items = 0;
    if (!r->gamepad) return;
    RkMenuItem* it = &r->step_items[r->n_step_items++];
    snprintf(it->label, sizeof it->label, "Auto (the first connected)");
    it->action = RK_ACT_CLEAR, it->value = -1, it->checked = r->gamepad->want[0] == '\0';
    char names[RK_MENU_MAX][FW_GP_NAME];
    const int k = fw_gp_input_list(r->gamepad, names, RK_MENU_MAX - 2);
    for (int i = 0; i < k; ++i) {
        snprintf(r->gp_names[i], FW_GP_NAME, "%s", names[i]);
        it = &r->step_items[r->n_step_items++];
        snprintf(it->label, sizeof it->label, "%d: %.26s", (i + 1) % 10, names[i]);
        it->action = RK_ACT_CLEAR, it->value = i, it->checked = strcmp(r->gamepad->want, names[i]) == 0;
    }
    if (k == 0) {
        it = &r->step_items[r->n_step_items++];
        snprintf(it->label, sizeof it->label, "(no controller connected)");
        it->action = RK_ACT_CLEAR, it->value = -2, it->checked = 0;
    }
    r->step_menu_open = true;
    r->step_menu_id = n->id, r->step_menu_kind = RK_MENU_GAMEPAD;
    r->step_menu_pos = r->mouse;
}

// Next (+1) or previous (-1) tuning or mapping on a TUNING: one undo step.
static void step_tuning(RackUi* r, const FwNode* n, int which, int dir) {
    list_tunings(r);
    uint32_t w[FW_TUNING_WORDS];
    for (int i = 0; i < FW_TUNING_WORDS; ++i) w[i] = fw_data_get(n->m, i);
    FwScale s;
    FwKbm k;
    int has;
    if (fw_tuning_from_words(w, &s, &has, &k) != 0) s = r->tunings[0], has = 0;
    const char* what;
    int next, count;
    if (which == FW_SCW_KBM) {
        int at = 0;
        for (int i = 1; has && i < r->n_kbms; ++i)
            if (strcmp(r->kbms[i].name, k.name) == 0) at = i;
        count = r->n_kbms;
        next = ((at + dir) % count + count) % count;
        has = next > 0;
        if (has) k = r->kbms[next];
        what = has ? k.name : "no mapping";
    } else {
        int at = -1;
        for (int i = 0; i < r->n_tunings; ++i)
            if (strcmp(r->tunings[i].name, s.name) == 0) at = i;
        count = r->n_tunings;
        next = ((at < 0 ? 0 : at + dir) % count + count) % count;
        s = r->tunings[next];
        what = s.name;
    }
    fw_tuning_to_words(&s, has ? &k : NULL, w);
    rk_edit_data_begin(&r->edit, which == FW_SCW_KBM ? "change key mapping" : "change tuning");
    for (int i = 0; i < FW_TUNING_WORDS; ++i) rk_edit_data_put(&r->edit, n->id, i, w[i]);
    rk_edit_data_end(&r->edit);
    set_status(r, TextFormat("%s: %s  (%d of %d; Ctrl+Z to undo)", n->label, what, next + 1, count));
}

// Next (+1) or previous (-1) scale on a QUANTIZER: one undo step.
static void step_scale(RackUi* r, const FwNode* n, int dir) {
    if (n->m->cls == &fw_free_time_class) { // RESEED: a new groove word (one undo step)
        (void)dir;
        const uint32_t g = fw_seed_mix(fw_data_get(n->m, 0) ^ (uint32_t)(GetTime() * 1000.0), (uint32_t)n->id);
        rk_edit_data_begin(&r->edit, "reseed groove");
        rk_edit_data_put(&r->edit, n->id, 0, g);
        rk_edit_data_end(&r->edit);
        set_status(r, TextFormat("%s: new groove %08X  (saved with the patch; Ctrl+Z to undo)", n->label, (unsigned)g));
        return;
    }
    if (n->m->cls == &fw_tuning_class) {
        const FwPanelLayout* pl = rk_panel(n->type);
        const int which = r->hover.widget >= 0 && r->hover.widget < pl->n ? pl->w[r->hover.widget].index : FW_SCW_SCALE;
        step_tuning(r, n, which, dir);
        return;
    }
    list_scales(r);
    FwScale cur;
    int at = -1;
    if (fw_quantizer_get_scale((const FwQuantizer*)n->m, &cur) == 0)
        for (int i = 0; i < r->n_scales; ++i)
            if (strcmp(r->scales[i].name, cur.name) == 0) at = i;
    const int next = ((at < 0 ? 0 : at + dir) % r->n_scales + r->n_scales) % r->n_scales;
    uint32_t words[FW_SCALE_WORDS];
    fw_scale_to_words(&r->scales[next], words);
    rk_edit_data_begin(&r->edit, "change scale");
    for (int i = 0; i < FW_SCALE_WORDS; ++i) rk_edit_data_put(&r->edit, n->id, i, words[i]);
    rk_edit_data_end(&r->edit);
    set_status(r, TextFormat("%s: scale %s  (%d of %d; Ctrl+Z to undo)", n->label, r->scales[next].name, next + 1, r->n_scales));
}

// ---------------------------------------------------------------- cables

static bool jack_screen(const RackUi* r, int id, int is_out, int port, Vector2* out) {
    const FwNode* n = fw_graph_node(&r->engine->graph, id);
    RkVec w;
    if (!n || rk_jack_world(n, is_out, port, &w) != 0) return false;
    *out = v2(rk_to_screen(&r->view, w));
    return true;
}

// Control points of a sagging cable from a to b.
static void cable_ctrl(const RackUi* r, Vector2 a, Vector2 b, Vector2* c1, Vector2* c2) {
    const float dist = hypotf(b.x - a.x, b.y - a.y);
    const float k = r->theme == RK_THEME_ANALOG ? 1.15f : 1.0f; // ANALOG: heavier cables hang a little lower
    const float sag = k * fminf(40.0f * r->view.zoom + dist * 0.28f, 260.0f * r->view.zoom);
    *c1 = (Vector2){a.x + (b.x - a.x) * 0.2f, a.y + sag};
    *c2 = (Vector2){b.x - (b.x - a.x) * 0.2f, b.y + sag};
}

static Vector2 bezier(Vector2 a, Vector2 c1, Vector2 c2, Vector2 b, float t) {
    const float u = 1 - t;
    return (Vector2){u * u * u * a.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * b.x,
                     u * u * u * a.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * b.y};
}

static float seg_dist(Vector2 p, Vector2 a, Vector2 b) {
    const float vx = b.x - a.x, vy = b.y - a.y, wx = p.x - a.x, wy = p.y - a.y;
    const float l2 = vx * vx + vy * vy;
    float t = l2 > 0 ? (wx * vx + wy * vy) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypotf(wx - t * vx, wy - t * vy);
}

static int find_hover_cable(const RackUi* r) {
    const FwGraph* g = &r->engine->graph;
    int best = -1;
    float best_d = fmaxf(5.0f, 4.0f * r->view.zoom);
    for (int i = 0; i < g->n_cables; ++i) {
        Vector2 a, b, c1, c2;
        if (!jack_screen(r, g->cable[i].src_id, 1, g->cable[i].src_port, &a) ||
            !jack_screen(r, g->cable[i].dst_id, 0, g->cable[i].dst_port, &b))
            continue;
        cable_ctrl(r, a, b, &c1, &c2);
        Vector2 prev = a;
        for (int s = 1; s <= 20; ++s) {
            const Vector2 p = bezier(a, c1, c2, b, s / 20.0f);
            const float d = seg_dist(r->mouse, prev, p);
            if (d < best_d) best_d = d, best = i;
            prev = p;
        }
    }
    return best;
}

static bool cable_touches_hover(const RackUi* r, const FwCable* c) {
    if (r->hover.kind != RK_HIT_JACK) return false;
    return r->hover.is_out ? c->src_id == r->hover.node && c->src_port == r->hover.port
                           : c->dst_id == r->hover.node && c->dst_port == r->hover.port;
}

// The channels a cable carries now (7a: poly cables), from its source's
// output (an atomic the audio thread writes).
static int cable_channels(const RackUi* r, const FwCable* c) {
    const FwNode* n = fw_graph_node(&r->engine->graph, c->src_id);
    return n && n->m ? fw_out_channels(n->m, c->src_port) : 1;
}

static void draw_cables(RackUi* r) {
    const FwGraph* g = &r->engine->graph;
    const float z = r->view.zoom;
    const bool analog = r->theme == RK_THEME_ANALOG;
    const float thin = analog ? fmaxf(2.6f, 5.8f * z) : fmaxf(2.0f, 4.2f * z);
    const unsigned char alpha = (unsigned char)(255 * r->cable_opacity);
    if (analog) { // jacket, core, gloss, plug bodies (analog.c), then the channel counts
        for (int pass = 0; pass <= AN_CABLE_PASSES; ++pass)
            for (int i = 0; i < g->n_cables; ++i) {
                const FwCable* c = &g->cable[i];
                Vector2 a, b, c1, c2;
                if (!jack_screen(r, c->src_id, 1, c->src_port, &a) || !jack_screen(r, c->dst_id, 0, c->dst_port, &b)) continue;
                const bool hot = i == r->hover_cable || cable_touches_hover(r, c);
                const int ch = cable_channels(r, c);
                const float thick = (ch > 1 ? thin * 2.0f : thin) * (hot ? 1.25f : 1.0f);
                Color col = rack_ui_cable_color(rk_cable_color(&r->edit, c->dst_id, c->dst_port));
                col.a = hot ? 255 : alpha;
                cable_ctrl(r, a, b, &c1, &c2);
                if (pass < AN_CABLE_PASSES) {
                    an_cable_pass(pass, a, c1, c2, b, thick, z, col, r->cable_opacity);
                } else if (ch > 1) {
                    const Vector2 m = bezier(a, c1, c2, b, 0.5f);
                    char buf[4];
                    snprintf(buf, sizeof buf, "%d", ch);
                    const float rr = fmaxf(7.0f, 9.0f * z);
                    fd_circle(m, rr, (Color){12, 12, 14, col.a});
                    fd_ring(m, rr - 1.4f * z, rr, 0.0f, 360.0f, col);
                    const int fs = (int)fmaxf(8.0f, 10.0f * z);
                    DrawText(buf, (int)(m.x - MeasureText(buf, fs) / 2.0f), (int)(m.y - fs / 2.0f), fs, col);
                }
            }
        return;
    }
    // Four passes over all cables (shadows, cables, plugs, poly channel
    // counts): no state change between draws, so raylib sends each pass as
    // one batch. A poly cable (more than one channel) is drawn thicker, its
    // channel count at its middle.
    for (int pass = 0; pass < 4; ++pass) {
        for (int i = 0; i < g->n_cables; ++i) {
            const FwCable* c = &g->cable[i];
            Vector2 a, b, c1, c2;
            if (!jack_screen(r, c->src_id, 1, c->src_port, &a) || !jack_screen(r, c->dst_id, 0, c->dst_port, &b))
                continue;
            const bool hot = i == r->hover_cable || cable_touches_hover(r, c);
            const int ch = cable_channels(r, c);
            const float thick = ch > 1 ? thin * 1.9f : thin;
            Color col = rack_ui_cable_color(rk_cable_color(&r->edit, c->dst_id, c->dst_port));
            col.a = hot ? 255 : alpha;
            cable_ctrl(r, a, b, &c1, &c2);
            if (pass == 0) {
                const Vector2 o = {1.5f * z, 3.0f * z};
                fd_bezier((Vector2){a.x + o.x, a.y + o.y}, (Vector2){c1.x + o.x, c1.y + o.y},
                                             (Vector2){c2.x + o.x, c2.y + o.y}, (Vector2){b.x + o.x, b.y + o.y},
                                             thick, (Color){0, 0, 0, (unsigned char)(90 * r->cable_opacity)});
            } else if (pass == 1) {
                fd_bezier(a, c1, c2, b, hot ? thick * 1.35f : thick, col);
            } else if (pass == 2) {
                for (int e = 0; e < 2; ++e) {
                    const Vector2 p = e ? b : a;
                    fd_circle(p, 6.0f * z, (Color){col.r / 2, col.g / 2, col.b / 2, col.a});
                    fd_circle(p, 4.6f * z, col);
                    fd_circle(p, 2.0f * z, (Color){10, 10, 10, col.a});
                }
            } else if (ch > 1) {
                const Vector2 m = bezier(a, c1, c2, b, 0.5f);
                char buf[4];
                snprintf(buf, sizeof buf, "%d", ch);
                const int fs = (int)fmaxf(8.0f, 10.0f * z);
                fd_circle(m, fmaxf(6.0f, 8.0f * z), (Color){12, 12, 14, col.a});
                fd_ring(m, fmaxf(6.0f, 8.0f * z) - 1.2f * z, fmaxf(6.0f, 8.0f * z), 0.0f, 360.0f, col);
                DrawText(buf, (int)(m.x - MeasureText(buf, fs) / 2.0f), (int)(m.y - fs / 2.0f), fs, col);
            }
        }
    }
}

static uint64_t mix64(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0xff51afd7ed558ccdull;
}

static uint64_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

// Everything the cable picture depends on.
static uint64_t cable_key(const RackUi* r) {
    const FwGraph* g = &r->engine->graph;
    uint64_t h = mix64(0, g->version);
    h = mix64(h, (uint64_t)g->n_cables);
    for (int i = 0; i < g->n_nodes; ++i)
        h = mix64(h, ((uint64_t)(unsigned)g->node[i]->id << 32) ^ ((uint64_t)fbits(g->node[i]->x) << 12) ^ fbits(g->node[i]->y) ^
                         ((uint64_t)g->node[i]->state << 60));
    h = mix64(h, fbits(r->view.x) | (fbits(r->view.y) << 32));
    h = mix64(h, fbits(r->view.zoom) | ((uint64_t)fbits(r->cable_opacity) << 32));
    h = mix64(h, fbits(r->view.screen.w) | ((uint64_t)fbits(r->view.screen.h) << 32));
    h = mix64(h, fbits(r->view.screen.x) | ((uint64_t)fbits(r->view.screen.y) << 32));
    h = mix64(h, (uint64_t)(r->hover_cable + 1) ^ ((uint64_t)r->theme << 40));
    for (int i = 0; i < g->n_cables; ++i) h = mix64(h, (uint64_t)cable_channels(r, &g->cable[i])); // poly cables
    if (r->hover.kind == RK_HIT_JACK)
        h = mix64(h, ((uint64_t)(unsigned)r->hover.node << 8) | ((uint64_t)r->hover.is_out << 7) | (uint64_t)r->hover.port);
    return h;
}

static void render_cable_layer(RackUi* r) {
    const RkRect a = r->view.screen;
    const int w = (int)a.w * CABLE_SS, h = (int)a.h * CABLE_SS;
    if (w <= 0 || h <= 0) return;
    // The texture grows in steps of 512 px and only shrinks below half its
    // size, so dragging the window's edge re-draws the cables but doesn't
    // reallocate the texture every frame.
    const int tw = r->cable_rt.id ? r->cable_rt.texture.width : 0, th = r->cable_rt.id ? r->cable_rt.texture.height : 0;
    if (w > tw || h > th || 2 * w < tw || 2 * h < th) {
        if (r->cable_rt.id) UnloadRenderTexture(r->cable_rt);
        r->cable_rt = LoadRenderTexture((w + 511) / 512 * 512, (h + 511) / 512 * 512);
        ++r->cable_reallocs;
        SetTextureFilter(r->cable_rt.texture, TEXTURE_FILTER_BILINEAR);
        r->cable_key = 0;
    }
    r->cable_w = w, r->cable_h = h;
    const uint64_t key = cable_key(r);
    if (key == r->cable_key) return;
    r->cable_key = key;
    ++r->cable_renders;
    BeginTextureMode(r->cable_rt);
    ClearBackground(BLANK);
    // Straight alpha in, premultiplied out: colour = src * a + dst * (1 - a),
    // alpha = a + dst_alpha * (1 - a).
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA, RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD, RL_FUNC_ADD);
    BeginBlendMode(BLEND_CUSTOM_SEPARATE);
    rlPushMatrix();
    rlScalef(CABLE_SS, CABLE_SS, 1);
    rlTranslatef(-a.x, -a.y, 0);
    draw_cables(r);
    rlPopMatrix();
    EndBlendMode();
    EndTextureMode();
}

static void draw_cable_layer(const RackUi* r) {
    if (!r->cable_rt.id) return;
    const RkRect a = r->view.screen;
    BeginBlendMode(BLEND_ALPHA_PREMULTIPLY);
    // (Render textures are stored upside down: the top-left part in use is
    // the last cable_h rows, read flipped.)
    const float th = (float)r->cable_rt.texture.height;
    DrawTexturePro(r->cable_rt.texture, (Rectangle){0, th - (float)r->cable_h, (float)r->cable_w, -(float)r->cable_h},
                   (Rectangle){a.x, a.y, (float)r->cable_w / CABLE_SS, (float)r->cable_h / CABLE_SS}, (Vector2){0, 0}, 0,
                   WHITE);
    EndBlendMode();
}

static void draw_drag(RackUi* r, double now) {
    const RkCableDrag* d = &r->edit.drag;
    if (r->mode != RACK_CABLE || !d->active) return;
    const FwGraph* g = &r->engine->graph;
    const float z = r->view.zoom;
    const Color col = rack_ui_cable_color(d->color >= 0 ? d->color : r->edit.colors.next);
    // Valid jacks light up.
    const float pulse = 0.55f + 0.45f * sinf((float)now * 8.0f);
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        const FwPanelLayout* p = rk_panel(n->type);
        for (int k = 0; k < p->n; ++k) {
            const FwPanelWidget* w = &p->w[k];
            if (w->kind != FW_W_IN && w->kind != FW_W_OUT) continue;
            if (!rk_cable_valid_target(&r->edit, n->id, w->kind == FW_W_OUT, w->index)) continue;
            const Vector2 c = v2(rk_to_screen(&r->view, rk_widget_world(n, w)));
            if (!CheckCollisionPointRec(c, (Rectangle){r->view.screen.x, r->view.screen.y, r->view.screen.w, r->view.screen.h}))
                continue;
            const bool on = is_hover(r, n->id, k);
            fd_ring(c, (FW_JACK_R + 2) * z, (FW_JACK_R + (on ? 6.0f : 4.0f)) * z, 0, 360,
                    Fade(col, on ? 1.0f : 0.5f + 0.4f * pulse));
        }
    }
    Vector2 a;
    if (!jack_screen(r, d->anchor_id, d->anchor_out, d->anchor_port, &a)) return;
    Vector2 b = r->mouse, c1, c2;
    if (d->anchor_out)
        cable_ctrl(r, a, b, &c1, &c2);
    else
        cable_ctrl(r, b, a, &c2, &c1);
    fd_bezier(a, c1, c2, b, fmaxf(2.0f, 4.2f * z), col);
    fd_circle(a, 4.6f * z, col);
    fd_circle(b, 5.2f * z, col);
}

// ---------------------------------------------------------------- drawing

static void draw_scrollbars(const RackUi* r);

void rack_ui_draw(RackUi* r) {
    if (!g_an_ready) an_init(), g_an_ready = true;
    FwGraph* g = &r->engine->graph;
    const RkRect area = r->view.screen;
    const double now = GetTime();
    const bool zoom_changed = r->cache_zoom != r->view.zoom;
    r->cache_zoom = r->view.zoom;
    // Render the textures that need it first (each is a render-target switch).
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        const RkRect wr = rk_node_rect(n);
        const RkVec a = rk_to_screen(&r->view, (RkVec){wr.x, wr.y});
        const RkRect sr = {a.x, a.y, wr.w * r->view.zoom, wr.h * r->view.zoom};
        if (sr.x > area.x + area.w || sr.y > area.y + area.h || sr.x + sr.w < area.x || sr.y + sr.h < area.y) continue;
        cache_for(r, n);
    }
    render_cable_layer(r);
    if (r->theme == RK_THEME_ANALOG) an_rack_prepare(area, &r->view);
    BeginScissorMode((int)area.x, (int)area.y, (int)area.w, (int)area.h);
    if (r->theme == RK_THEME_ANALOG) an_rack(area, &r->view);
    const float row_h = FW_PANEL_H * r->view.zoom;
    if (r->theme != RK_THEME_ANALOG) {
    DrawRectangle((int)area.x, (int)area.y, (int)area.w, (int)area.h, (Color){15, 17, 16, 255});
    // Rails: one band per row.
    const RkVec top = rk_to_world(&r->view, (RkVec){area.x, area.y});
    const int first_row = (int)floorf(top.y / FW_PANEL_H);
    for (int row = first_row < 0 ? 0 : first_row; row <= first_row + (int)(area.h / row_h) + 1; ++row) {
        const RkVec s = rk_to_screen(&r->view, (RkVec){0, row * FW_PANEL_H});
        DrawRectangle((int)area.x, (int)s.y, (int)area.w, (int)row_h, row % 2 ? (Color){19, 21, 20, 255} : (Color){17, 19, 18, 255});
        DrawRectangle((int)area.x, (int)s.y, (int)area.w, (int)fmaxf(1, 3 * r->view.zoom), (Color){30, 33, 31, 255});
        DrawRectangle((int)area.x, (int)(s.y + row_h - fmaxf(1, 3 * r->view.zoom)), (int)area.w, (int)fmaxf(1, 3 * r->view.zoom),
                      (Color){30, 33, 31, 255});
    }
    }
    // Panels: cached art, then the moving parts.
    for (int i = 0; i < r->n_cache; ++i) {
        RackCache* c = &r->cache[i];
        if (!c->seen) continue;
        const FwNode* n = c->node;
        const RkRect wr = rk_node_rect(n);
        const RkVec a = rk_to_screen(&r->view, (RkVec){wr.x, wr.y});
        DrawTexturePro(c->rt.texture, (Rectangle){0, 0, (float)c->w, -(float)c->h},
                       (Rectangle){a.x, a.y, wr.w * r->view.zoom, wr.h * r->view.zoom}, (Vector2){0, 0}, 0, WHITE);
    }
    // ANALOG: the text layers, texel for pixel (one batch: same blend, and
    // raylib joins draws of different textures only by flushing, so this
    // pass is separate from the art's).
    BeginBlendMode(BLEND_ALPHA_PREMULTIPLY);
    for (int i = 0; i < r->n_cache; ++i) {
        RackCache* c = &r->cache[i];
        if (!c->seen || !c->txt.id) continue;
        const RkRect wr = rk_node_rect(c->node);
        const RkVec a = rk_to_screen(&r->view, (RkVec){wr.x, wr.y});
        DrawTexturePro(c->txt.texture, (Rectangle){0, 0, (float)c->tw, -(float)c->th},
                       (Rectangle){floorf(a.x + 0.5f), floorf(a.y + 0.5f), (float)c->tw, (float)c->th}, (Vector2){0, 0}, 0, WHITE);
    }
    EndBlendMode();
    for (int i = 0; i < r->n_cache; ++i) {
        const RackCache* c = &r->cache[i];
        if (!c->seen) continue;
        const FwNode* n = c->node;
        const FwPanelLayout* p = rk_panel(n->type);
        for (int k = 0; k < p->n; ++k) {
            const FwPanelWidget* w = &p->w[k];
            const Vector2 ctr = v2(rk_to_screen(&r->view, rk_widget_world(n, w)));
            switch (w->kind) {
            case FW_W_KNOB:
            case FW_W_KNOB_SMALL: draw_knob(r, n, w, k, ctr); break;
            case FW_W_SWITCH: draw_switch(r, n, w, k, ctr); break;
            case FW_W_LIGHT: draw_light(r, n, w, k, ctr, now); break;
            case FW_W_METER: draw_meter(r, n, w, now); break;
            case FW_W_PAD: draw_pad(r, n, w, k, now); break;
            case FW_W_GRID:
                if (w->index == FW_GRID_PADS) draw_pads(r, n, w, now);
                else draw_grid(r, n, w);
                break;
            case FW_W_SCALE: draw_scale(r, n, w, k); break;
            case FW_W_READOUT: draw_readout(r, n, w); break;
            case FW_W_GAMEPAD: draw_gamepad(r, n, w, k); break;
            case FW_W_IN:
            case FW_W_OUT:
                if (is_hover(r, n->id, k) && r->mode != RACK_CABLE)
                    fd_ring(ctr, (FW_JACK_R + 1) * r->view.zoom, (FW_JACK_R + 3) * r->view.zoom, 0, 360, UI_TEXT_DIM);
                break;
            default: break;
            }
        }
        if (n->id == r->selected) {
            const RkRect wr = rk_node_rect(n);
            const RkVec a = rk_to_screen(&r->view, (RkVec){wr.x, wr.y});
            DrawRectangleLinesEx((Rectangle){a.x, a.y, wr.w * r->view.zoom, wr.h * r->view.zoom}, 2.0f, UI_FERN);
        }
    }
    draw_cable_layer(r);
    draw_drag(r, now);
    draw_scrollbars(r);
    EndScissorMode();
    cache_prune(r, zoom_changed);
}

// ---------------------------------------------------------------- popups

static int menu_hit(const RackUi* r, Rectangle* rect) {
    *rect = (Rectangle){r->menu_pos.x, r->menu_pos.y, MENU_W, 22 + 3 * MENU_ITEM_H + 4};
    if (rect->x + rect->width > GetScreenWidth()) rect->x = GetScreenWidth() - rect->width - 4;
    if (rect->y + rect->height > GetScreenHeight()) rect->y = GetScreenHeight() - rect->height - 4;
    for (int i = 0; i < 3; ++i)
        if (CheckCollisionPointRec(r->mouse, (Rectangle){rect->x, rect->y + 22 + i * MENU_ITEM_H, rect->width, MENU_ITEM_H}))
            return i;
    return -1;
}

static int step_menu_hit(const RackUi* r, Rectangle* out) {
    Rectangle m = {r->step_menu_pos.x, r->step_menu_pos.y, MENU_W + 20, 22 + r->n_step_items * MENU_ITEM_H + 4};
    if (m.x + m.width > GetScreenWidth()) m.x = GetScreenWidth() - m.width - 4;
    if (m.y + m.height > GetScreenHeight()) m.y = GetScreenHeight() - m.height - 4;
    if (out) *out = m;
    for (int i = 0; i < r->n_step_items; ++i)
        if (CheckCollisionPointRec(r->mouse, (Rectangle){m.x, m.y + 22 + i * MENU_ITEM_H, m.width, MENU_ITEM_H})) return i;
    return -1;
}

// How many list rows fit in the window.
static int browser_fit(int rows) {
    int fit = (int)((GetScreenHeight() - 72) / BROWSER_ROW_H);
    if (fit < 3) fit = 3;
    return rows < fit ? rows : fit;
}

static void browser_clamp_scroll(RackUi* r, int rows) {
    const int max = rows - browser_fit(rows);
    if (r->browser_scroll > max) r->browser_scroll = max;
    if (r->browser_scroll < 0) r->browser_scroll = 0;
}

static Rectangle browser_rect(const RackUi* r, int rows) {
    Rectangle b = {r->browser_pos.x, r->browser_pos.y, BROWSER_W, 64 + browser_fit(rows) * BROWSER_ROW_H};
    if (b.x + b.width > GetScreenWidth() - 4) b.x = GetScreenWidth() - 4 - b.width;
    if (b.y + b.height > GetScreenHeight() - 4) b.y = GetScreenHeight() - 4 - b.height;
    if (b.y < 4) b.y = 4;
    return b;
}

// Browser rows: results, with category headers when the query is empty.
typedef struct {
    int result; // -1 = header
    FwCategory cat;
} BrowserRow;

static int browser_rows(const RackUi* r, BrowserRow* rows) {
    int n = 0;
    const bool grouped = r->query[0] == '\0';
    for (int i = 0; i < r->n_results; ++i) {
        if (grouped && (i == 0 || r->results[i]->category != r->results[i - 1]->category))
            rows[n++] = (BrowserRow){-1, r->results[i]->category};
        rows[n++] = (BrowserRow){i, r->results[i]->category};
    }
    return n;
}

void rack_ui_set_query(RackUi* r, const char* q) {
    snprintf(r->query, sizeof r->query, "%s", q);
    r->n_results = rk_browser_search(r->query, r->results, RACK_BROWSER_MAX);
    r->browser_scroll = 0;
    if (r->browser_sel >= r->n_results) r->browser_sel = r->n_results ? r->n_results - 1 : 0;
}

void rack_ui_open_browser(RackUi* r, Vector2 at) {
    r->browser_open = true;
    r->browser_pos = at;
    r->browser_world = rk_to_world(&r->view, rk(at));
    r->browser_sel = 0;
    rack_ui_set_query(r, "");
    r->menu_open = false;
}

static void browser_add(RackUi* r, const FwModuleType* t) {
    const int x = (int)floorf(fmaxf(0.0f, r->browser_world.x) / FW_HP_PX);
    const int row = (int)floorf(fmaxf(0.0f, r->browser_world.y) / FW_PANEL_H);
    const int id = rk_edit_add(&r->edit, t->name, x, row);
    r->browser_open = false;
    if (id > 0) {
        r->selected = id;
        set_status(r, TextFormat("Added %s  (Ctrl+Z to undo)", t->name));
    }
}

static void browser_input(RackUi* r) {
    for (int c = GetCharPressed(); c; c = GetCharPressed()) {
        const size_t len = strlen(r->query);
        if (c >= 32 && c < 127 && len + 1 < sizeof r->query) {
            char q[sizeof r->query];
            snprintf(q, sizeof q, "%s%c", r->query, (char)c);
            rack_ui_set_query(r, q);
            r->browser_sel = 0;
        }
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && r->query[0]) {
        char q[sizeof r->query];
        snprintf(q, sizeof q, "%s", r->query);
        q[strlen(q) - 1] = '\0';
        rack_ui_set_query(r, q);
    }
    if (IsKeyPressed(KEY_DOWN) || IsKeyPressedRepeat(KEY_DOWN)) r->browser_sel = (r->browser_sel + 1) % (r->n_results ? r->n_results : 1);
    if (IsKeyPressed(KEY_UP) || IsKeyPressedRepeat(KEY_UP))
        r->browser_sel = (r->browser_sel + (r->n_results ? r->n_results : 1) - 1) % (r->n_results ? r->n_results : 1);
    if (IsKeyPressed(KEY_ESCAPE)) {
        r->browser_open = false;
        return;
    }
    if (IsKeyPressed(KEY_ENTER) && r->n_results) {
        browser_add(r, r->results[r->browser_sel]);
        return;
    }
    BrowserRow rows[2 * RACK_BROWSER_MAX];
    const int n = browser_rows(r, rows);
    // The arrow keys keep the selection in view; the wheel scrolls freely.
    if (IsKeyPressed(KEY_DOWN) || IsKeyPressedRepeat(KEY_DOWN) || IsKeyPressed(KEY_UP) || IsKeyPressedRepeat(KEY_UP)) {
        for (int i = 0; i < n; ++i) {
            if (rows[i].result != r->browser_sel) continue;
            const int top = i > 0 && rows[i - 1].result < 0 ? i - 1 : i; // show its header too
            if (top < r->browser_scroll) r->browser_scroll = top;
            if (i >= r->browser_scroll + browser_fit(n)) r->browser_scroll = i - browser_fit(n) + 1;
        }
    }
    const float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) r->browser_scroll -= wheel > 0.0f ? 3 : -3;
    browser_clamp_scroll(r, n);
    const Rectangle b = browser_rect(r, n);
    const bool click = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if ((click || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) && !CheckCollisionPointRec(r->mouse, b)) {
        r->browser_open = false;
        return;
    }
    for (int i = r->browser_scroll; i < r->browser_scroll + browser_fit(n); ++i) {
        if (rows[i].result < 0) continue;
        const Rectangle row = {b.x + 6, b.y + 56 + (i - r->browser_scroll) * BROWSER_ROW_H, b.width - 12, BROWSER_ROW_H};
        if (!CheckCollisionPointRec(r->mouse, row)) continue;
        if (r->mouse.x != r->last_mouse.x || r->mouse.y != r->last_mouse.y) r->browser_sel = rows[i].result;
        if (click) {
            browser_add(r, r->results[rows[i].result]);
            return;
        }
    }
}

#define TIP_DELAY_S 0.25

// Hovering a jack: where its cables go (module + jack), next to the mouse.
static void draw_jack_tip(const RackUi* r) {
    if (r->tip_key < 0 || r->mode != RACK_IDLE || r->input_blocked || rack_ui_popup_open(r)) return;
    if (GetTime() - r->tip_since < TIP_DELAY_S) return;
    RkJackTip tip;
    const int cables = rk_jack_tip(&r->engine->graph, r->hover.node, r->hover.is_out, r->hover.port, &tip);
    if (cables < 0) return;
    const int rows = 1 + (cables ? tip.n + (tip.more > 0) : 1);
    int w = MeasureText(tip.title, 10);
    for (int i = 0; i < tip.n; ++i) w = w > MeasureText(tip.line[i], 10) ? w : MeasureText(tip.line[i], 10);
    Rectangle b = {r->mouse.x + 16, r->mouse.y + 18, (float)w + 20, rows * 14.0f + 10};
    if (b.x + b.width > GetScreenWidth() - 4) b.x = r->mouse.x - b.width - 8;
    if (b.y + b.height > GetScreenHeight() - 4) b.y = r->mouse.y - b.height - 8;
    DrawRectangleRec((Rectangle){b.x + 3, b.y + 3, b.width, b.height}, Fade(BLACK, 0.4f));
    DrawRectangleRec(b, (Color){34, 38, 36, 245});
    DrawRectangleLinesEx(b, 1.0f, UI_PANEL_EDGE);
    DrawText(tip.title, (int)b.x + 10, (int)b.y + 6, 10, UI_TEXT);
    if (!cables) DrawText("not patched", (int)b.x + 10, (int)b.y + 20, 10, UI_TEXT_DIM);
    for (int i = 0; i < tip.n; ++i) DrawText(tip.line[i], (int)b.x + 10, (int)b.y + 20 + i * 14, 10, UI_FERN);
    if (tip.more) DrawText(TextFormat("... and %d more", tip.more), (int)b.x + 10, (int)b.y + 20 + tip.n * 14, 10, UI_TEXT_DIM);
}

void rack_ui_draw_popups(RackUi* r) {
    draw_jack_tip(r);
    if (r->menu_open) {
        Rectangle m;
        const int over = menu_hit(r, &m);
        const FwNode* n = fw_graph_node(&r->engine->graph, r->menu_id);
        DrawRectangleRec((Rectangle){m.x + 3, m.y + 3, m.width, m.height}, Fade(BLACK, 0.4f));
        DrawRectangleRec(m, (Color){40, 44, 42, 255});
        DrawRectangleLinesEx(m, 1.0f, UI_PANEL_EDGE);
        DrawText(n ? TextFormat("%s  (%s)", n->label, n->type->name) : "", (int)m.x + 8, (int)m.y + 6, 10, UI_TEXT_DIM);
        const char* items[3] = {"Reset knobs", "Duplicate", "Delete"};
        const char* keys[3] = {"", "Ctrl+D", "Del"};
        for (int i = 0; i < 3; ++i) {
            const Rectangle it = {m.x, m.y + 22 + i * MENU_ITEM_H, m.width, MENU_ITEM_H};
            if (i == over) DrawRectangleRec(it, (Color){60, 66, 92, 255});
            DrawText(items[i], (int)it.x + 10, (int)it.y + 5, 10, i == 2 ? UI_REC : UI_TEXT);
            DrawText(keys[i], (int)(it.x + it.width - 10 - MeasureText(keys[i], 10)), (int)it.y + 5, 10, UI_TEXT_DIM);
        }
    }
    if (r->step_menu_open) {
        Rectangle m;
        const int over = step_menu_hit(r, &m);
        DrawRectangleRec((Rectangle){m.x + 3, m.y + 3, m.width, m.height}, Fade(BLACK, 0.4f));
        DrawRectangleRec(m, (Color){40, 44, 42, 255});
        DrawRectangleLinesEx(m, 1.0f, UI_PANEL_EDGE);
        const int menu_pad = rk_pads_pad_at(r->step_menu_row, r->step_menu_col);
        const char* title = r->step_menu_kind == RK_MENU_GAMEPAD ? "CONTROLLER (GAMEPAD)"
                            : r->step_menu_kind == FW_GRID_PADS ? TextFormat("PAD %d  (key %s)", menu_pad + 1, rk_pads_key_label(menu_pad))
                            : r->step_menu_kind == FW_GRID_DRUM_SEQ
                                ? TextFormat("TRACK %d, STEP %d", r->step_menu_row + 1, r->step_menu_col + 1)
                                : TextFormat("STEP %d", r->step_menu_col + 1);
        DrawText(title, (int)m.x + 8, (int)m.y + 6, 10, UI_TEXT_DIM);
        for (int i = 0; i < r->n_step_items; ++i) {
            const Rectangle it = {m.x, m.y + 22 + i * MENU_ITEM_H, m.width, MENU_ITEM_H};
            if (i == over) DrawRectangleRec(it, (Color){60, 66, 92, 255});
            if (r->step_items[i].checked) DrawCircleV((Vector2){it.x + 12, it.y + MENU_ITEM_H / 2}, 3.0f, UI_FERN);
            DrawText(r->step_items[i].label, (int)it.x + 22, (int)it.y + 5, 10,
                     r->step_items[i].action == RK_ACT_CLEAR ? UI_REC : UI_TEXT);
        }
    }
    if (r->browser_open) {
        BrowserRow rows[2 * RACK_BROWSER_MAX];
        const int n = browser_rows(r, rows);
        const Rectangle b = browser_rect(r, n);
        DrawRectangleRec((Rectangle){b.x + 4, b.y + 4, b.width, b.height}, Fade(BLACK, 0.45f));
        DrawRectangleRec(b, (Color){34, 38, 36, 255});
        DrawRectangleLinesEx(b, 1.0f, UI_PANEL_EDGE);
        DrawText("ADD MODULE", (int)b.x + 10, (int)b.y + 8, 10, UI_TEXT);
        DrawText("type to search, Enter to add, Esc to close", (int)b.x + 90, (int)b.y + 8, 10, UI_TEXT_DIM);
        const Rectangle field = {b.x + 8, b.y + 24, b.width - 16, 24};
        DrawRectangleRec(field, (Color){20, 23, 21, 255});
        DrawRectangleLinesEx(field, 1.0f, UI_FERN);
        DrawText(TextFormat("%s%s", r->query, fmod(GetTime(), 1.0) < 0.5 ? "|" : ""), (int)field.x + 8, (int)field.y + 7,
                 10, UI_TEXT);
        if (n == 0) DrawText("no module matches", (int)b.x + 14, (int)b.y + 62, 10, UI_TEXT_DIM);
        const int fit = browser_fit(n);
        int first = r->browser_scroll; // the window may have been resized
        if (first > n - fit) first = n - fit;
        if (first < n && fit < n) { // scroll bar
            const float h = fit * BROWSER_ROW_H;
            DrawRectangleRec((Rectangle){b.x + b.width - 5, b.y + 56 + h * first / n, 3, h * fit / n}, UI_FERN);
        }
        for (int i = first; i < first + fit; ++i) {
            const Rectangle row = {b.x + 6, b.y + 56 + (i - first) * BROWSER_ROW_H, b.width - 12, BROWSER_ROW_H};
            if (rows[i].result < 0) {
                DrawText(rk_category_name(rows[i].cat), (int)row.x + 4, (int)row.y + 8, 10, UI_TEXT_DIM);
                continue;
            }
            const FwModuleType* t = r->results[rows[i].result];
            if (rows[i].result == r->browser_sel) DrawRectangleRec(row, (Color){52, 58, 80, 255});
            DrawRectangle((int)row.x + 4, (int)row.y + 5, 3, 12, hex(t->color));
            DrawText(t->name, (int)row.x + 12, (int)row.y + 6, 10, UI_TEXT);
            DrawText(TextFormat("%d HP", rk_panel(t)->hp), (int)row.x + 84, (int)row.y + 6, 10, UI_TEXT_DIM);
            char blurb[48];
            snprintf(blurb, sizeof blurb, "%.40s", t->blurb);
            DrawText(blurb, (int)row.x + 124, (int)row.y + 6, 10, UI_TEXT_DIM);
        }
    }
}

// ---------------------------------------------------------------- editing helpers

void rack_ui_undo(RackUi* r) {
    const char* what = NULL;
    if (r->mode == RACK_CABLE) r->mode = RACK_IDLE;
    if (rk_edit_undo(&r->edit, &what) == 0)
        set_status(r, TextFormat("Undo: %s", what));
    else
        set_status(r, "Nothing to undo");
    if (r->selected && !fw_graph_node(&r->engine->graph, r->selected)) r->selected = 0;
}

void rack_ui_redo(RackUi* r) {
    const char* what = NULL;
    if (r->mode == RACK_CABLE) r->mode = RACK_IDLE;
    if (rk_edit_redo(&r->edit, &what) == 0)
        set_status(r, TextFormat("Redo: %s", what));
    else
        set_status(r, "Nothing to redo");
    if (r->selected && !fw_graph_node(&r->engine->graph, r->selected)) r->selected = 0;
}

static void delete_module(RackUi* r, int id) {
    const FwNode* n = fw_graph_node(&r->engine->graph, id);
    if (!n) return;
    set_status(r, TextFormat("Deleted %s  (Ctrl+Z to undo)", n->label));
    rk_edit_delete(&r->edit, id);
    if (r->selected == id) r->selected = 0;
}

static void duplicate_module(RackUi* r, int id) {
    const int nid = rk_edit_duplicate(&r->edit, id);
    if (nid > 0) {
        r->selected = nid;
        set_status(r, "Duplicated  (Ctrl+Z to undo)");
    }
}

static void end_wheel_group(RackUi* r) {
    if (r->wheel_id) rk_edit_param_end(&r->edit);
    r->wheel_id = 0;
}

static void hover_info(RackUi* r) {
    const FwGraph* g = &r->engine->graph;
    r->hover_text[0] = '\0';
    const FwNode* n = r->hover.node ? fw_graph_node(g, r->hover.node) : NULL;
    if (n && (r->hover.kind == RK_HIT_KNOB || r->hover.kind == RK_HIT_SWITCH)) {
        const FwParam* p = &n->m->params[r->hover.param];
        char buf[32];
        fw_param_format(p->desc, fw_param_target_value(p), buf, sizeof buf);
        snprintf(r->hover_text, sizeof r->hover_text, "%s / %s: %s   (drag, Shift = fine, wheel, double-click = default, right-click = MIDI learn)",
                 n->label, p->desc->name, buf);
    } else if (n && r->hover.kind == RK_HIT_JACK) {
        const char* name = r->hover.is_out ? n->m->cls->outputs[r->hover.port].name : n->m->cls->inputs[r->hover.port].name;
        const FwCable* c = r->hover.is_out ? NULL : fw_graph_cable_into(g, n->id, r->hover.port);
        const FwNode* s = c ? fw_graph_node(g, c->src_id) : NULL;
        if (s)
            snprintf(r->hover_text, sizeof r->hover_text, "%s %s (input) <- %s %s   (drag to move the cable, Ctrl+drag for another)",
                     n->label, name, s->label, s->m->cls->outputs[c->src_port].name);
        else
            snprintf(r->hover_text, sizeof r->hover_text, "%s %s (%s)   (drag to patch%s)", n->label, name,
                     r->hover.is_out ? "output" : "input", r->hover.is_out ? "; Ctrl+drag adds another cable" : "");
    } else if (n && r->hover.kind == RK_HIT_GRID) {
        const RkCellView v = rk_grid_cell_view(n->m, rk_panel(n->type)->w[r->hover.widget].index, r->hover.row, r->hover.col);
        const int pat = rk_seq_pattern(n->m);
        const int kind = rk_panel(n->type)->w[r->hover.widget].index;
        if (kind == FW_GRID_PADS) {
            const int pad = rk_pads_pad_at(r->hover.row, r->hover.col);
            const uint32_t word = fw_data_get(n->m, pad);
            char note[8];
            fw_midi_note_name(fw_pads_note(word), note, sizeof note);
            snprintf(r->hover_text, sizeof r->hover_text, "%s pad %d (key %s, note %d %s%s): click to hit, higher = harder; right-click: learn, track",
                     n->label, pad + 1, rk_pads_key_label(pad), fw_pads_note(word), note,
                     pad < FW_PADS_JACKS ? ", jacks trig/acc" : "");
        } else if (kind == FW_GRID_DRUM_SEQ)
            snprintf(r->hover_text, sizeof r->hover_text, "%s pattern %c, track %d step %d: %s%s, track %d%%%s%s   (click, drag, right-click)",
                     n->label, 'A' + pat, r->hover.row + 1, r->hover.col + 1, v.on ? "on" : "off", v.accent ? " accent" : "",
                     v.prob, v.muted ? " muted" : "",
                     v.nudge ? TextFormat(", nudged %+.1f%% of a step", v.nudge * 100.0 / FW_SEQ_NUDGE_ONE) : "");
        else
            snprintf(r->hover_text, sizeof r->hover_text, "%s pattern %c, step %d: %+d st%s%s%s x%d %d%%%s   (click, drag, right-click)",
                     n->label, 'A' + pat, r->hover.col + 1, v.pitch, v.on ? " gate" : " rest", v.accent ? " accent" : "",
                     v.slide ? " slide" : "", v.ratchet, v.prob,
                     v.nudge ? TextFormat(", nudged %+.1f%%", v.nudge * 100.0 / FW_SEQ_NUDGE_ONE) : "");
    } else if (n && r->hover.kind == RK_HIT_GAMEPAD) {
        snprintf(r->hover_text, sizeof r->hover_text, "%.30s: %.50s   (click: choose the controller)",
                 n->label, ((const FwGamepad*)n->m)->status);
    } else if (n && r->hover.kind == RK_HIT_SCALE && n->m->cls == &fw_free_time_class) {
        snprintf(r->hover_text, sizeof r->hover_text, "%s: RESEED: a new groove (the random timing, velocity and ghosts; saved, Ctrl+Z to undo)",
                 n->label);

    } else if (n && r->hover.kind == RK_HIT_SCALE) {
        snprintf(r->hover_text, sizeof r->hover_text, "%s: click for the next %s, right-click for the previous (scales/*.%s too)",
                 n->label,
                 n->m->cls == &fw_tuning_class && rk_panel(n->type)->w[r->hover.widget].index == FW_SCW_KBM ? "key mapping" : "scale",
                 n->m->cls == &fw_tuning_class && rk_panel(n->type)->w[r->hover.widget].index == FW_SCW_KBM ? "kbm" : "scl");
    } else if (n && r->hover.kind == RK_HIT_PAD) {
        snprintf(r->hover_text, sizeof r->hover_text, "%s: click to hit (higher = harder)", n->label);
    } else if (n) {
        snprintf(r->hover_text, sizeof r->hover_text, "%s (%s, %d HP): %s   (drag to move, right-click for the menu)", n->label,
                 n->type->name, rk_panel(n->type)->hp, n->type->blurb);
    } else if (r->hover_cable >= 0 && r->hover_cable < g->n_cables) {
        const FwCable* c = &g->cable[r->hover_cable];
        const FwNode* s = fw_graph_node(g, c->src_id);
        const FwNode* d = fw_graph_node(g, c->dst_id);
        if (s && d)
            snprintf(r->hover_text, sizeof r->hover_text, "cable %s %s -> %s %s", s->label, s->m->cls->outputs[c->src_port].name,
                     d->label, d->m->cls->inputs[c->dst_port].name);
    }
}

// ---------------------------------------------------------------- input

static void clamp_view(RackUi* r) { rk_view_clamp(&r->view, rk_patch_bounds(&r->engine->graph)); }

static void zoom_by(RackUi* r, Vector2 at, float factor) {
    rk_view_zoom_at(&r->view, rk(at), r->view.zoom * factor);
    clamp_view(r);
}

void rack_ui_zoom_step(RackUi* r, int dir) {
    const RkRect a = r->view.screen;
    rk_view_zoom_at(&r->view, (RkVec){a.x + a.w / 2, a.y + a.h / 2}, rk_zoom_step(r->view.zoom, dir));
    clamp_view(r);
}

// ---------------------------------------------------------------- scroll bars

#define SCROLLBAR_PX 11.0f
#define THUMB_MIN_PX 24.0f

// Track of a bar (screen): horizontal along the bottom of the rack, vertical
// down its right side; they leave the corner free.
static Rectangle bar_track(const RackUi* r, int axis) {
    const RkRect a = r->view.screen;
    if (axis == 0) return (Rectangle){a.x, a.y + a.h - SCROLLBAR_PX, a.w - SCROLLBAR_PX, SCROLLBAR_PX};
    return (Rectangle){a.x + a.w - SCROLLBAR_PX, a.y, SCROLLBAR_PX, a.h - SCROLLBAR_PX};
}

static RkScroll bar_scroll(const RackUi* r, int axis) {
    return rk_scroll_axis(&r->view, rk_patch_bounds(&r->engine->graph), axis);
}

static Rectangle bar_thumb(const RackUi* r, int axis) {
    const Rectangle t = bar_track(r, axis);
    float start, len;
    rk_scroll_thumb(bar_scroll(r, axis), axis ? t.height : t.width, THUMB_MIN_PX, &start, &len);
    return axis ? (Rectangle){t.x, t.y + start, t.width, len} : (Rectangle){t.x + start, t.y, len, t.height};
}

static int bar_at(const RackUi* r, Vector2 p) {
    for (int axis = 0; axis < 2; ++axis)
        if (CheckCollisionPointRec(p, bar_track(r, axis))) return axis;
    const RkRect a = r->view.screen; // the corner between them belongs to the bars too
    if (CheckCollisionPointRec(p, (Rectangle){a.x + a.w - SCROLLBAR_PX, a.y + a.h - SCROLLBAR_PX, SCROLLBAR_PX, SCROLLBAR_PX}))
        return 2;
    return -1;
}

// A press on a bar: grab the thumb, or page toward the click.
static void bar_press(RackUi* r, int axis) {
    const Rectangle th = bar_thumb(r, axis);
    const float m = axis ? r->mouse.y : r->mouse.x, t0 = axis ? th.y : th.x, tl = axis ? th.height : th.width;
    if (m >= t0 && m < t0 + tl) {
        r->mode = RACK_SCROLL;
        r->scroll_axis = axis;
        r->scroll_grab = m - t0;
        return;
    }
    rk_view_set_axis(&r->view, axis, rk_scroll_page(bar_scroll(r, axis), m < t0 ? -1 : 1));
    clamp_view(r);
}

static void bar_drag(RackUi* r) {
    const int axis = r->scroll_axis;
    const Rectangle t = bar_track(r, axis);
    const float start = (axis ? r->mouse.y - t.y : r->mouse.x - t.x) - r->scroll_grab;
    rk_view_set_axis(&r->view, axis, rk_scroll_from_thumb(bar_scroll(r, axis), axis ? t.height : t.width, THUMB_MIN_PX, start));
    clamp_view(r);
}

static void draw_scrollbars(const RackUi* r) {
    const RkRect a = r->view.screen;
    DrawRectangle((int)(a.x + a.w - SCROLLBAR_PX), (int)(a.y + a.h - SCROLLBAR_PX), (int)SCROLLBAR_PX, (int)SCROLLBAR_PX,
                  (Color){22, 25, 23, 255});
    for (int axis = 0; axis < 2; ++axis) {
        const Rectangle t = bar_track(r, axis), th = bar_thumb(r, axis);
        DrawRectangleRec(t, (Color){22, 25, 23, 230});
        const bool active = r->mode == RACK_SCROLL && r->scroll_axis == axis;
        const bool hot = active || r->scroll_hover == axis;
        const Rectangle in = {th.x + 2, th.y + 2, th.width - 4, th.height - 4};
        DrawRectangleRounded(in, 1.0f, 6, active ? (Color){150, 160, 140, 255} : hot ? (Color){110, 118, 106, 255} : (Color){72, 78, 70, 255});
    }
}

static void pad_down(RackUi* r, const FwNode* n) {
    if (n->m->cls == &fw_snare_class || n->m->cls == &fw_hat_class) {
        const FwPanelWidget* w = &rk_panel(n->type)->w[r->hover.widget];
        const RkVec wp = rk_to_world(&r->view, rk(r->mouse));
        const float rel = fminf(fmaxf((wp.y - (rk_node_rect(n).y + w->y)) / w->h, 0.0f), 1.0f);
        const float vel = 1.0f - 0.7f * rel; // higher = harder
        if (n->m->cls == &fw_snare_class) fw_snare_trigger((FwSnare*)n->m, vel);
        else fw_hat_trigger((FwHat*)n->m, vel, w->index);
        r->pad_note = -1; // nothing to release
        r->knob_id = n->id;
        r->mode = RACK_PAD;
        return;
    }
    int ch, note;
    if (!rk_pad_note(&r->engine->graph, n->id, &ch, &note)) {
        ch = midi_ui_kick_channel(r->midi);
        note = midi_ui_kick_note(r->midi);
    }
    const FwPanelLayout* p = rk_panel(n->type);
    const FwPanelWidget* w = &p->w[r->hover.widget];
    const RkVec wp = rk_to_world(&r->view, rk(r->mouse));
    const float rel = (wp.y - (rk_node_rect(n).y + w->y)) / w->h; // 0 top .. 1 bottom
    const int vel = (int)lroundf(127.0f * (1.0f - 0.7f * fminf(fmaxf(rel, 0.0f), 1.0f)));
    fw_engine_send(r->engine, FW_MIDI_SRC_UI, fw_midi_note_on(ch, note, vel < 1 ? 1 : vel));
    r->pad_channel = ch, r->pad_note = note;
    r->knob_id = n->id;
    r->mode = RACK_PAD;
}

void rack_ui_update(RackUi* r, bool blocked, bool typing) {
    FwGraph* g = &r->engine->graph;
    r->last_mouse = r->mouse;
    r->mouse = r->use_fake_mouse ? r->fake_mouse : GetMousePosition();
    const Rectangle area = {r->view.screen.x, r->view.screen.y, r->view.screen.w, r->view.screen.h};
    const bool in_rack = CheckCollisionPointRec(r->mouse, area);
    const double now = GetTime();
    const int bar = in_rack && r->mode == RACK_IDLE ? bar_at(r, r->mouse) : -1;
    r->scroll_hover = bar;
    r->hover = in_rack && bar < 0 ? rk_hit(g, &r->view, rk(r->mouse)) : (RkHit){RK_HIT_NONE, 0, -1, 0, 0, 0, 0, 0};
    r->input_blocked = blocked;
    const int tip_key = r->hover.kind == RK_HIT_JACK ? (r->hover.node << 9) | (r->hover.is_out << 8) | r->hover.port : -1;
    if (tip_key != r->tip_key) {
        r->tip_key = tip_key;
        r->tip_since = now;
    }
    r->hover_cable = in_rack && r->mode == RACK_IDLE && r->hover.kind == RK_HIT_NONE ? find_hover_cable(r) : -1;
    if (r->selected && !fw_graph_node(g, r->selected)) r->selected = 0;
    if (r->wheel_id && now - r->wheel_time > WHEEL_GROUP_S) end_wheel_group(r);
    pads_service(r, !typing && !blocked && !rack_ui_popup_open(r));

    // Popups own the input while open.
    if (r->browser_open) {
        browser_input(r);
        return;
    }
    if (r->menu_open) {
        Rectangle m;
        const int item = menu_hit(r, &m);
        if (IsKeyPressed(KEY_ESCAPE)) r->menu_open = false;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && fw_graph_node(g, r->menu_id)) {
                if (item == 0) {
                    rk_edit_reset(&r->edit, r->menu_id);
                    set_status(r, "Knobs reset  (Ctrl+Z to undo)");
                }
                if (item == 1) duplicate_module(r, r->menu_id);
                if (item == 2) delete_module(r, r->menu_id);
            }
            r->menu_open = false;
        }
        return;
    }

    if (r->step_menu_open) {
        const int item = step_menu_hit(r, NULL);
        if (IsKeyPressed(KEY_ESCAPE)) r->step_menu_open = false;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
            if (r->step_menu_kind == RK_MENU_GAMEPAD) {
                const int v = item >= 0 ? r->step_items[item].value : -2;
                if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && v >= -1 && r->gamepad) {
                    fw_gp_input_select(r->gamepad, v < 0 ? "" : r->gp_names[v]);
                    set_status(r, v < 0 ? "Controller: auto (the first connected)" : TextFormat("Controller: %s", r->gp_names[v]));
                }
            } else if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && item >= 0 && fw_graph_node(g, r->step_menu_id)) {
                rk_grid_menu_apply(&r->edit, r->step_menu_id, r->step_menu_kind, r->step_menu_row, r->step_menu_col,
                                   &r->step_items[item]);
                set_status(r, TextFormat("%s  (Ctrl+Z to undo)", r->step_items[item].label));
            }
            r->step_menu_open = false;
        }
        return;
    }

    // Drags in progress (they finish even if a popup opened meanwhile).
    const bool left_down = r->use_fake_mouse ? r->fake_left : IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    const bool mid_down = IsMouseButtonDown(MOUSE_BUTTON_MIDDLE);
    switch (r->mode) {
    case RACK_PAN:
        rk_view_pan(&r->view, r->mouse.x - r->last_mouse.x, r->mouse.y - r->last_mouse.y);
        clamp_view(r);
        if (!left_down && !mid_down) r->mode = RACK_IDLE;
        return;
    case RACK_SCROLL:
        bar_drag(r);
        if (!left_down) r->mode = RACK_IDLE;
        return;
    case RACK_MOVE: {
        const RkVec w = rk_to_world(&r->view, rk(r->mouse));
        int x, row;
        rk_snap_slot((RkVec){w.x - r->grab.x, w.y - r->grab.y}, &x, &row);
        const FwNode* n = fw_graph_node(g, r->edit.moving);
        if (n && ((int)n->x != x || (int)n->y != row)) rk_edit_move_to(&r->edit, x, row);
        if (!left_down) {
            rk_edit_move_end(&r->edit);
            r->mode = RACK_IDLE;
        }
        return;
    }
    case RACK_KNOB: {
        FwNode* n = fw_graph_node(g, r->knob_id);
        if (n) {
            FwParam* p = &n->m->params[r->knob_param];
            const float delta = (r->last_mouse.y - r->mouse.y) / DRAG_PIXELS_FULL * (shift_down() ? 0.1f : 1.0f);
            if (delta != 0.0f) fw_param_set_norm(p, fminf(1.0f, fmaxf(0.0f, fw_param_get_norm(p) + delta)));
        }
        if (!left_down || !n) {
            rk_edit_param_end(&r->edit);
            r->mode = RACK_IDLE;
        }
        return;
    }
    case RACK_CABLE:
        if (!left_down) {
            const bool on_jack = r->hover.kind == RK_HIT_JACK;
            const int ok = rk_cable_end(&r->edit, on_jack, r->hover.node, r->hover.is_out, r->hover.port);
            if (!ok && r->edit.drag.picked) set_status(r, "Cable removed  (Ctrl+Z to undo)");
            r->mode = RACK_IDLE;
        } else if (IsKeyPressed(KEY_ESCAPE)) {
            rk_cable_cancel(&r->edit);
            r->mode = RACK_IDLE;
        }
        return;
    case RACK_PAD:
        if (!left_down) {
            if (r->pad_note >= 0) fw_engine_send(r->engine, FW_MIDI_SRC_UI, fw_midi_note_off(r->pad_channel, r->pad_note));
            r->mode = RACK_IDLE;
        }
        return;
    case RACK_PADS:
        if (!left_down) {
            FwNode* n = fw_graph_node(g, r->pads_id);
            if (n && n->m->cls == &fw_pads_class) fw_pads_release((FwPads*)n->m, r->pads_pad);
            r->mode = RACK_IDLE;
        }
        return;
    case RACK_GRID: {
        const FwNode* n = fw_graph_node(g, r->grid_id);
        if (n) {
            const FwPanelWidget* w = &rk_panel(n->type)->w[r->grid_widget];
            const RkRect pr = rk_node_rect(n);
            const RkVec wp = rk_to_world(&r->view, rk(r->mouse));
            int col = (int)floorf((wp.x - pr.x - w->x) / (w->w / RK_GRID_COLS));
            col = col < 0 ? 0 : col >= RK_GRID_COLS ? RK_GRID_COLS - 1 : col;
            const bool pitch = w->index == FW_GRID_STEP_SEQ && r->grid_row == 0;
            if (col != r->grid_col || (pitch && r->mouse.y != r->last_mouse.y)) {
                rk_grid_drag(&r->edit, n->id, w, r->grid_row, col, wp.y - pr.y, r->grid_paint);
                r->grid_col = col;
            }
        }
        if (!left_down || !n) {
            rk_grid_release(&r->edit);
            r->mode = RACK_IDLE;
        }
        return;
    }
    case RACK_IDLE: break;
    }

    if (!typing && !blocked) {
        // Keyboard: editing uses Ctrl or keys that aren't note keys.
        const bool ctrl = ctrl_down();
        if (ctrl && IsKeyPressed(KEY_Z)) shift_down() ? rack_ui_redo(r) : rack_ui_undo(r);
        if (ctrl && IsKeyPressed(KEY_Y)) rack_ui_redo(r);
        if (ctrl && IsKeyPressed(KEY_D) && r->selected) duplicate_module(r, r->selected);
        if ((IsKeyPressed(KEY_DELETE) || IsKeyPressed(KEY_BACKSPACE)) && r->selected) delete_module(r, r->selected);
        if (ctrl && IsKeyPressed(KEY_ZERO)) rack_ui_fit(r);
        // (Not the numpad + and -: the numpad plays PADS.)
        if (ctrl && IsKeyPressed(KEY_EQUAL)) rack_ui_zoom_step(r, +1);
        if (ctrl && IsKeyPressed(KEY_MINUS)) rack_ui_zoom_step(r, -1);
        if (IsKeyPressed(KEY_ESCAPE)) r->selected = 0;
    }
    if (blocked || !in_rack) {
        hover_info(r);
        return;
    }
    if (bar >= 0) { // the scroll bars
        r->hover_text[0] = '\0';
        const bool press = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
        if (press && bar < 2) bar_press(r, bar);
        const float w = GetMouseWheelMove();
        if (w != 0.0f && !ctrl_down()) {
            rk_view_pan(&r->view, bar == 0 ? w * 80.0f : 0, bar == 0 ? 0 : w * 80.0f);
            clamp_view(r);
        } else if (w != 0.0f) {
            zoom_by(r, r->mouse, powf(ZOOM_STEP, w));
        }
        return;
    }

    // Wheel: Ctrl = zoom at the mouse; over a knob = turn it; else scroll.
    const float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) {
        if (ctrl_down()) {
            zoom_by(r, r->mouse, powf(ZOOM_STEP, wheel));
        } else if (r->hover.kind == RK_HIT_KNOB) {
            FwNode* n = fw_graph_node(g, r->hover.node);
            FwParam* p = &n->m->params[r->hover.param];
            if (r->wheel_id != n->id || r->wheel_param != r->hover.param) {
                end_wheel_group(r);
                rk_edit_param_begin(&r->edit, n->id, r->hover.param);
                r->wheel_id = n->id;
                r->wheel_param = r->hover.param;
            }
            r->wheel_time = now;
            float step = shift_down() ? 0.004f : 0.025f;
            if (p->desc->curve == FW_CURVE_STEP) step = 1.0f / (p->desc->max - p->desc->min);
            fw_param_set_norm(p, fminf(1.0f, fmaxf(0.0f, fw_param_get_norm(p) + wheel * step)));
        } else if (shift_down()) {
            rk_view_pan(&r->view, wheel * 80.0f, 0);
            clamp_view(r);
        } else {
            rk_view_pan(&r->view, 0, wheel * 80.0f);
            clamp_view(r);
        }
    }

    const bool lpress = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    const bool double_click = lpress && now - r->last_click_time < DOUBLE_CLICK_S &&
                              fabsf(r->mouse.x - r->last_click_pos.x) < 4 && fabsf(r->mouse.y - r->last_click_pos.y) < 4;
    if (lpress) r->last_click_time = double_click ? 0 : now, r->last_click_pos = r->mouse;

    if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE) || (lpress && IsKeyDown(KEY_SPACE))) {
        r->mode = RACK_PAN;
    } else if (lpress) {
        FwNode* n = fw_graph_node(g, r->hover.node);
        end_wheel_group(r);
        switch (r->hover.kind) {
        case RK_HIT_JACK:
            if (rk_cable_begin(&r->edit, n->id, r->hover.is_out, r->hover.port, ctrl_down())) r->mode = RACK_CABLE;
            break;
        case RK_HIT_KNOB:
            if (double_click) {
                const FwParamDesc* d = n->m->params[r->hover.param].desc;
                rk_edit_param_set(&r->edit, n->id, r->hover.param, fw_param_unmap(d, d->def));
            } else {
                rk_edit_param_begin(&r->edit, n->id, r->hover.param);
                r->knob_id = n->id;
                r->knob_param = r->hover.param;
                r->mode = RACK_KNOB;
            }
            break;
        case RK_HIT_SWITCH: {
            const bool on = fw_param_get_norm(&n->m->params[r->hover.param]) > 0.5f;
            rk_edit_param_set(&r->edit, n->id, r->hover.param, on ? 0.0f : 1.0f);
            break;
        }
        case RK_HIT_PAD: pad_down(r, n); break;
        case RK_HIT_GRID: {
            const FwPanelWidget* w = &rk_panel(n->type)->w[r->hover.widget];
            const float ly = rk_to_world(&r->view, rk(r->mouse)).y - rk_node_rect(n).y;
            if (w->index == FW_GRID_PADS) { // hit: velocity from the height in the pad
                float cx, cy, cw, ch;
                rk_grid_cell_rect(w, r->hover.row, r->hover.col, &cx, &cy, &cw, &ch);
                const int pad = rk_pads_pad_at(r->hover.row, r->hover.col);
                fw_pads_press((FwPads*)n->m, pad, rk_pads_click_velocity((ly - cy) / ch));
                r->pads_id = n->id, r->pads_pad = pad;
                r->mode = RACK_PADS;
                break;
            }
            r->grid_paint = rk_grid_press(&r->edit, n->id, w, r->hover.row, r->hover.col, ly);
            r->grid_id = n->id, r->grid_widget = r->hover.widget;
            r->grid_row = r->hover.row, r->grid_col = r->hover.col;
            r->mode = RACK_GRID;
            break;
        }
        case RK_HIT_SCALE: step_scale(r, n, +1); break;
        case RK_HIT_GAMEPAD: open_gamepad_menu(r, n); break;
        case RK_HIT_PANEL: {
            r->selected = n->id;
            const RkVec w = rk_to_world(&r->view, rk(r->mouse));
            r->grab = (RkVec){w.x - n->x * FW_HP_PX, w.y - n->y * FW_PANEL_H};
            rk_edit_move_begin(&r->edit, n->id);
            r->mode = RACK_MOVE;
            break;
        }
        case RK_HIT_NONE:
            r->selected = 0;
            if (double_click) rack_ui_open_browser(r, r->mouse);
            break;
        }
    } else if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
        FwNode* n = fw_graph_node(g, r->hover.node);
        if (r->hover.kind == RK_HIT_KNOB || r->hover.kind == RK_HIT_SWITCH) {
            char title[64];
            snprintf(title, sizeof title, "%.30s / %.24s", n->label, n->m->params[r->hover.param].desc->name);
            midi_ui_open_menu(r->midi, n->id, r->hover.param, &n->m->params[r->hover.param], title, r->mouse);
        } else if (n && r->hover.kind == RK_HIT_GRID) {
            const int kind = rk_panel(n->type)->w[r->hover.widget].index;
            r->n_step_items = rk_grid_menu(n->m, kind, r->hover.row, r->hover.col, r->step_items, RK_MENU_MAX);
            r->step_menu_id = n->id, r->step_menu_kind = kind;
            r->step_menu_row = r->hover.row, r->step_menu_col = r->hover.col;
            r->step_menu_pos = r->mouse;
            r->step_menu_open = r->n_step_items > 0;
        } else if (n && r->hover.kind == RK_HIT_SCALE) {
            step_scale(r, n, -1);
        } else if (n) {
            r->selected = n->id;
            r->menu_open = true;
            r->menu_id = n->id;
            r->menu_pos = r->mouse;
        } else {
            rack_ui_open_browser(r, r->mouse);
        }
    }
    hover_info(r);
}
