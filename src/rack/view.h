#ifndef RK_VIEW_H
#define RK_VIEW_H
// The rack view: world <-> screen transform (pan and zoom), where each
// module and widget is, and hit-testing. Plain C (no graphics library): the app draws
// with these, the tests check them.
//
// World coordinates are rack pixels at zoom 1. A module at rack position
// (x = HP column, y = row) has its top-left corner at (x * FW_HP_PX,
// y * FW_PANEL_H) and is hp * FW_HP_PX wide and FW_PANEL_H tall.

#include "engine/graph.h"
#include "engine/panel.h"

#define RK_ZOOM_MIN 0.25f
#define RK_ZOOM_MAX 3.0f
#define RK_MIN_HIT_PX 6.0f // jacks and knobs stay at least this big (screen px) for the mouse

typedef struct {
    float x, y;
} RkVec;

typedef struct {
    float x, y, w, h;
} RkRect;

typedef struct {
    RkRect screen; // the rack area on screen
    float x, y;    // world point shown at the top-left of that area
    float zoom;
} RkView;

void rk_view_init(RkView* v, RkRect screen);
RkVec rk_to_screen(const RkView* v, RkVec world);
RkVec rk_to_world(const RkView* v, RkVec screen);
// Zoom to `zoom` (clamped) keeping the world point under `screen_pt` still.
void rk_view_zoom_at(RkView* v, RkVec screen_pt, float zoom);
void rk_view_pan(RkView* v, float dx, float dy); // by screen pixels (drag direction)
// Zoom and scroll so `world` fits the screen area (zoom at most max_zoom).
void rk_view_fit(RkView* v, RkRect world, float max_zoom);

// The zoom buttons' and Ctrl +/- step: zoom * RK_ZOOM_STEP^dir, landing
// exactly on 100% when it passes it, clamped to the zoom range.
#define RK_ZOOM_STEP 1.1f
float rk_zoom_step(float zoom, int dir);

// Keep some of the patch on screen: the view may scroll past the patch by
// part of a screen, not further (screen-relative, so it holds at any zoom).
void rk_view_clamp(RkView* v, RkRect patch_bounds);

// ---- scroll bars. One axis (0 = x, 1 = y) of the view, in world units:
// the view's position `pos` can go from lo to hi; `page` is how much of the
// world the screen shows. The whole scrollable extent is (hi - lo) + page.
typedef struct {
    float lo, hi, page, pos;
} RkScroll;

// The range covers the patch (plus a small margin) and wherever the view
// is now, so the thumb is always on the track, fills it when everything
// fits, and updates as modules move or the zoom changes.
RkScroll rk_scroll_axis(const RkView* v, RkRect patch_bounds, int axis);
// The thumb on a track `track` px long: start offset and length (px). The
// length is the visible fraction of the track, at least min_len.
void rk_scroll_thumb(RkScroll s, float track, float min_len, float* start, float* len);
// The view position for a thumb whose start is dragged to `start` (px).
float rk_scroll_from_thumb(RkScroll s, float track, float min_len, float start);
// Click on the track before (dir -1) / after (+1) the thumb: one page
// (90% of a screen, so a little stays in view), kept in range.
float rk_scroll_page(RkScroll s, int dir);
// Set the view's position on an axis.
void rk_view_set_axis(RkView* v, int axis, float pos);

int rk_rect_contains(RkRect r, RkVec p);

// The panel of a type: its registry layout, or a generated one for a type
// without a layout (knobs in a grid, then inputs, then outputs).
const FwPanelLayout* rk_panel(const FwModuleType* t);
// Module rect in world coordinates.
RkRect rk_node_rect(const FwNode* n);
// Bounding rect of all LIVE modules (0-size at the origin if none).
RkRect rk_patch_bounds(const FwGraph* g);
// World position of a widget's centre / a jack. Jacks: 0, or -1 if the
// panel has no widget for that port.
RkVec rk_widget_world(const FwNode* n, const FwPanelWidget* w);
int rk_jack_world(const FwNode* n, int is_out, int port, RkVec* out);

typedef enum {
    RK_HIT_NONE,   // empty rack
    RK_HIT_PANEL,  // a module, not on a control
    RK_HIT_KNOB,   // a knob (param)
    RK_HIT_SWITCH, // a switch (param)
    RK_HIT_JACK,   // a jack (is_out, port)
    RK_HIT_PAD,    // a drum pad
    RK_HIT_GRID,   // a sequencer step grid cell (row, col)
    RK_HIT_SCALE,  // the quantizer's scale chooser
    RK_HIT_GAMEPAD, // GAMEPAD's controller name (click: the picker)
} RkHitKind;

typedef struct {
    RkHitKind kind;
    int node;   // module id (0 for NONE)
    int widget; // index into the panel's widgets, -1 for NONE / PANEL
    int is_out; // JACK
    int port;   // JACK
    int param;  // KNOB / SWITCH
    int row, col; // GRID
} RkHit;

// What is under a screen point. Controls are tested with a radius of their
// size plus a little slack, and never less than RK_MIN_HIT_PX on screen.
RkHit rk_hit(const FwGraph* g, const RkView* v, RkVec screen_pt);

#endif
