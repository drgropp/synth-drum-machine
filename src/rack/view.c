#include "rack/view.h"

#include "rack/steps.h"

#include <math.h>
#include <string.h>

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void rk_view_init(RkView* v, RkRect screen) {
    v->screen = screen;
    v->x = v->y = 0.0f;
    v->zoom = 1.0f;
}

RkVec rk_to_screen(const RkView* v, RkVec w) {
    return (RkVec){v->screen.x + (w.x - v->x) * v->zoom, v->screen.y + (w.y - v->y) * v->zoom};
}

RkVec rk_to_world(const RkView* v, RkVec s) {
    return (RkVec){v->x + (s.x - v->screen.x) / v->zoom, v->y + (s.y - v->screen.y) / v->zoom};
}

void rk_view_zoom_at(RkView* v, RkVec s, float zoom) {
    const RkVec w = rk_to_world(v, s);
    v->zoom = clampf(zoom, RK_ZOOM_MIN, RK_ZOOM_MAX);
    v->x = w.x - (s.x - v->screen.x) / v->zoom;
    v->y = w.y - (s.y - v->screen.y) / v->zoom;
}

void rk_view_pan(RkView* v, float dx, float dy) {
    v->x -= dx / v->zoom;
    v->y -= dy / v->zoom;
}

void rk_view_fit(RkView* v, RkRect w, float max_zoom) {
    const float margin = 12.0f;
    float z = max_zoom;
    if (w.w > 0) z = fminf(z, (v->screen.w - 2 * margin) / w.w);
    if (w.h > 0) z = fminf(z, (v->screen.h - 2 * margin) / w.h);
    v->zoom = clampf(z, RK_ZOOM_MIN, RK_ZOOM_MAX);
    v->x = w.x - margin / v->zoom;
    v->y = w.y - margin / v->zoom;
}

float rk_zoom_step(float zoom, int dir) {
    float z = dir > 0 ? zoom * RK_ZOOM_STEP : dir < 0 ? zoom / RK_ZOOM_STEP : zoom;
    // Passing 100% (or arriving within a hair of it) lands on it exactly.
    if ((zoom < 1.0f - 1e-4f && z > 1.0f) || (zoom > 1.0f + 1e-4f && z < 1.0f) || fabsf(z - 1.0f) < 0.01f) z = 1.0f;
    return clampf(z, RK_ZOOM_MIN, RK_ZOOM_MAX);
}

void rk_view_clamp(RkView* v, RkRect b) {
    const float z = v->zoom;
    const float min_x = -v->screen.w * 0.6f / z, min_y = -v->screen.h * 0.6f / z;
    const float max_x = fmaxf(0.0f, b.x + b.w - v->screen.w * 0.4f / z);
    const float max_y = fmaxf(0.0f, b.y + b.h - v->screen.h * 0.4f / z);
    v->x = fminf(fmaxf(v->x, min_x), max_x);
    v->y = fminf(fmaxf(v->y, min_y), max_y);
}

#define SCROLL_MARGIN_PX 12.0f // screen px of empty rack around the patch (= rk_view_fit's margin)

RkScroll rk_scroll_axis(const RkView* v, RkRect b, int axis) {
    RkScroll s;
    const float screen = axis ? v->screen.h : v->screen.w;
    const float b0 = axis ? b.y : b.x, b1 = axis ? b.y + b.h : b.x + b.w;
    const float margin = SCROLL_MARGIN_PX / v->zoom;
    s.page = screen / v->zoom;
    s.pos = axis ? v->y : v->x;
    // Positions that show part of the patch: from its start (less a margin) to
    // where its end (plus a margin) is at the screen's far edge.
    const float c0 = b0 - margin, c1 = b1 + margin - s.page;
    // ... but never past what rk_view_clamp allows, so a dragged thumb stays put.
    const float k0 = -0.6f * s.page, k1 = fmaxf(0.0f, b1 - 0.4f * s.page);
    s.lo = fminf(clampf(c0, k0, k1), s.pos);
    s.hi = fmaxf(clampf(fmaxf(c1, c0), k0, k1), s.pos);
    return s;
}

void rk_scroll_thumb(RkScroll s, float track, float min_len, float* start, float* len) {
    const float extent = (s.hi - s.lo) + s.page;
    float l = extent > 0 ? track * s.page / extent : track;
    if (l < min_len) l = min_len;
    if (l > track) l = track;
    const float range = s.hi - s.lo;
    *len = l;
    *start = range > 0 ? (s.pos - s.lo) / range * (track - l) : 0.0f;
}

float rk_scroll_from_thumb(RkScroll s, float track, float min_len, float start) {
    float st, len;
    rk_scroll_thumb(s, track, min_len, &st, &len);
    const float room = track - len;
    if (room <= 0) return s.pos;
    return s.lo + clampf(start / room, 0.0f, 1.0f) * (s.hi - s.lo);
}

float rk_scroll_page(RkScroll s, int dir) {
    return clampf(s.pos + (float)dir * s.page * 0.9f, s.lo, s.hi);
}

void rk_view_set_axis(RkView* v, int axis, float pos) {
    if (axis)
        v->y = pos;
    else
        v->x = pos;
}

int rk_rect_contains(RkRect r, RkVec p) { return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h; }

// ---------------------------------------------------------------- panels

// Generated panels for types without a layout (a new module still shows
// up, with every control, before anyone draws its panel).
#define GEN_MAX_TYPES 64
#define GEN_MAX_W (FW_MAX_PARAMS + FW_MAX_IN + FW_MAX_OUT)
static FwPanelWidget g_gen_w[GEN_MAX_TYPES][GEN_MAX_W];
static FwPanelLayout g_gen[GEN_MAX_TYPES];
static const FwModuleType* g_gen_type[GEN_MAX_TYPES];
static int g_n_gen;

static const FwPanelLayout* generate(const FwModuleType* t) {
    for (int i = 0; i < g_n_gen; ++i)
        if (g_gen_type[i] == t) return &g_gen[i];
    if (g_n_gen == GEN_MAX_TYPES) return &g_gen[0]; // (never: far more than there are types)
    const int k = g_n_gen++;
    const FwModuleClass* c = t->cls;
    const int hp = c->n_params > 16 ? 20 : c->n_params > 9 ? 16 : c->n_params > 4 || c->n_in > 3 || c->n_out > 3 ? 12 : 8;
    const float width = hp * FW_HP_PX;
    FwPanelWidget* w = g_gen_w[k];
    int n = 0;
    const int kcols = hp / 4; // 2, 3, 4 or 5 columns
    for (int i = 0; i < c->n_params; ++i) {
        const int col = i % kcols, row = i / kcols;
        const int sw = fw_param_is_switch(&c->params[i]);
        w[n++] = (FwPanelWidget){.kind = sw ? FW_W_SWITCH : FW_W_KNOB_SMALL,
                                 .x = width * (col + 0.5f) / kcols, .y = 58.0f + row * 48.0f, .index = i};
    }
    const int jcols = hp == 8 ? 3 : 4;
    const float jy = fmaxf(58.0f + ((c->n_params + kcols - 1) / kcols) * 48.0f + 6.0f, 220.0f);
    for (int i = 0; i < c->n_in; ++i)
        w[n++] = (FwPanelWidget){.kind = FW_W_IN, .x = width * (i % jcols + 0.5f) / jcols,
                                 .y = jy + (i / jcols) * 44.0f, .index = i};
    const float oy = jy + ((c->n_in + jcols - 1) / jcols) * 44.0f + 24.0f;
    for (int i = 0; i < c->n_out; ++i)
        w[n++] = (FwPanelWidget){.kind = FW_W_OUT, .x = width * (i % jcols + 0.5f) / jcols,
                                 .y = oy + (i / jcols) * 48.0f, .index = i};
    g_gen[k] = (FwPanelLayout){hp, n, w, NULL};
    g_gen_type[k] = t;
    return &g_gen[k];
}

const FwPanelLayout* rk_panel(const FwModuleType* t) { return t->panel ? t->panel : generate(t); }

RkRect rk_node_rect(const FwNode* n) {
    return (RkRect){n->x * FW_HP_PX, n->y * FW_PANEL_H, rk_panel(n->type)->hp * FW_HP_PX, FW_PANEL_H};
}

RkRect rk_patch_bounds(const FwGraph* g) {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int any = 0;
    for (int i = 0; i < g->n_nodes; ++i) {
        if (g->node[i]->state != FW_NODE_LIVE) continue;
        const RkRect r = rk_node_rect(g->node[i]);
        if (!any || r.x < x0) x0 = r.x;
        if (!any || r.y < y0) y0 = r.y;
        if (!any || r.x + r.w > x1) x1 = r.x + r.w;
        if (!any || r.y + r.h > y1) y1 = r.y + r.h;
        any = 1;
    }
    return (RkRect){x0, y0, x1 - x0, y1 - y0};
}

RkVec rk_widget_world(const FwNode* n, const FwPanelWidget* w) {
    float x, y, wd, ht;
    fw_panel_widget_rect(w, &x, &y, &wd, &ht);
    const RkRect r = rk_node_rect(n);
    if (w->kind == FW_W_METER || w->kind == FW_W_PAD || w->kind == FW_W_GRID || w->kind == FW_W_SCALE ||
        w->kind == FW_W_GAMEPAD || w->kind == FW_W_READOUT)
        return (RkVec){r.x + x + wd / 2, r.y + y + ht / 2};
    return (RkVec){r.x + w->x, r.y + w->y};
}

int rk_jack_world(const FwNode* n, int is_out, int port, RkVec* out) {
    const FwPanelLayout* p = rk_panel(n->type);
    const FwWidgetKind want = is_out ? FW_W_OUT : FW_W_IN;
    for (int i = 0; i < p->n; ++i)
        if (p->w[i].kind == want && p->w[i].index == port) {
            *out = rk_widget_world(n, &p->w[i]);
            return 0;
        }
    return -1;
}

// ---------------------------------------------------------------- hit-testing

static int in_circle(RkVec p, RkVec c, float r) {
    const float dx = p.x - c.x, dy = p.y - c.y;
    return dx * dx + dy * dy <= r * r;
}

RkHit rk_hit(const FwGraph* g, const RkView* v, RkVec s) {
    RkHit h = {RK_HIT_NONE, 0, -1, 0, 0, 0, 0, 0};
    const RkVec p = rk_to_world(v, s);
    const float min_r = RK_MIN_HIT_PX / v->zoom; // in world units
    for (int i = g->n_nodes - 1; i >= 0; --i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        const RkRect r = rk_node_rect(n);
        if (!rk_rect_contains(r, p)) continue;
        h.kind = RK_HIT_PANEL;
        h.node = n->id;
        const FwPanelLayout* pl = rk_panel(n->type);
        // Jacks first (they are what you aim at when patching), then the rest.
        float best = 1e30f;
        for (int k = 0; k < pl->n; ++k) {
            const FwPanelWidget* w = &pl->w[k];
            const RkVec c = {r.x + w->x, r.y + w->y};
            float rad = 0;
            switch (w->kind) {
            case FW_W_IN:
            case FW_W_OUT: rad = fmaxf(FW_JACK_R + 4.0f, min_r); break;
            case FW_W_KNOB: rad = fmaxf(FW_KNOB_R + 2.0f, min_r); break;
            case FW_W_KNOB_SMALL: rad = fmaxf(FW_KNOB_SMALL_R + 2.0f, min_r); break;
            case FW_W_SWITCH: {
                const RkRect sr = {c.x - FW_SWITCH_W / 2 - 2, c.y - FW_SWITCH_H / 2 - 2, FW_SWITCH_W + 4,
                                   FW_SWITCH_H + 4};
                if (rk_rect_contains(sr, p) && best > 0.5f) {
                    best = 0.5f;
                    h.kind = RK_HIT_SWITCH, h.widget = k, h.param = w->index;
                }
                continue;
            }
            case FW_W_PAD:
            case FW_W_SCALE: {
                const RkRect pr = {r.x + w->x, r.y + w->y, w->w, w->h};
                if (rk_rect_contains(pr, p) && best > 0.5f) {
                    best = 0.5f;
                    h.kind = w->kind == FW_W_PAD ? RK_HIT_PAD : RK_HIT_SCALE, h.widget = k;
                }
                continue;
            }
            case FW_W_GAMEPAD: {
                const RkRect pr = {r.x + w->x, r.y + w->y, w->w, w->h};
                if (w->index == FW_GPW_NAME && rk_rect_contains(pr, p) && best > 0.5f) {
                    best = 0.5f;
                    h.kind = RK_HIT_GAMEPAD, h.widget = k;
                }
                continue;
            }
            case FW_W_GRID: {
                int row, col;
                if (rk_grid_cell(w, p.x - r.x, p.y - r.y, &row, &col) && best > 0.5f) {
                    best = 0.5f;
                    h.kind = RK_HIT_GRID, h.widget = k, h.row = row, h.col = col;
                }
                continue;
            }
            default: continue;
            }
            if (!in_circle(p, c, rad)) continue;
            // Closest control wins when slack areas touch; jacks win ties.
            const float d = hypotf(p.x - c.x, p.y - c.y) / rad - (w->kind == FW_W_IN || w->kind == FW_W_OUT ? 0.25f : 0.0f);
            if (d >= best) continue;
            best = d;
            h.widget = k;
            if (w->kind == FW_W_IN || w->kind == FW_W_OUT) {
                h.kind = RK_HIT_JACK, h.is_out = w->kind == FW_W_OUT, h.port = w->index;
            } else {
                h.kind = RK_HIT_KNOB, h.param = w->index;
            }
        }
        return h;
    }
    return h;
}
