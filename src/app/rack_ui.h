#ifndef FW_RACK_UI_H
#define FW_RACK_UI_H
// The rack: modules in rows, cables, the module browser and the module
// menu, drawn with raylib. The logic it relies on (view, hit-testing,
// layout, cable drags, undo, search) lives in src/rack and is unit-tested;
// this file turns mouse and keys into those calls and draws the result.
//
// Drawing. Each module's static panel art (body, title, labels, knob
// bodies, jack holes, output boxes) is rendered once into a texture, at 2x
// for smooth edges when zoomed out, and re-rendered only when the zoom
// changes. Every frame draws those textures, then only the moving parts:
// knob arcs and pointers, switches, lights, meters, the pad flash, and all
// cables in one pass (shadows, then cables, then plugs: one batch).

#include <stdbool.h>
#include <stdint.h>

#include "app/midi_ui.h"
#include "app/ui.h"
#include "engine/engine.h"
#include "raylib.h"
#include "dsp/scale.h"
#include "rack/edit.h"
#include "rack/steps.h"
#include "rack/view.h"

typedef enum { RACK_IDLE, RACK_PAN, RACK_MOVE, RACK_KNOB, RACK_CABLE, RACK_PAD, RACK_GRID, RACK_SCROLL } RackMode;

typedef struct {
    int id;
    const FwNode* node;
    RenderTexture2D rt;
    float zoom;
    int w, h;
    bool seen; // visible this frame
} RackCache;

typedef struct {
    int key;     // (id << 8) | widget, 0 = free
    float last;  // last light value (counter lights)
    double flash_until;
    float meter[2], hold[2]; // OUTPUT meters
    double hold_time[2], limit_until;
} RackLight;

#define RACK_LIGHTS 1024
#define RACK_BROWSER_MAX 32
#define RACK_SCALES_MAX 64

typedef struct {
    FwEngine* engine;
    MidiUi* midi;
    RkView view;
    RkEdit edit;
    float cable_opacity; // 0.2 .. 1

    RackMode mode;
    Vector2 mouse, last_mouse;
    Vector2 fake_mouse; // smoke mode: a scripted pointer and left button
    bool use_fake_mouse, fake_left;
    RkHit hover;
    int hover_cable;    // index into graph cables, -1 = none
    int selected;       // module id, 0 = none
    RkVec grab;         // MOVE: grab point relative to the module's corner (world)
    int scroll_axis;    // SCROLL: 0 = horizontal bar, 1 = vertical
    float scroll_grab;  // SCROLL: mouse offset into the thumb (px)
    int scroll_hover;   // bar under the mouse: -1 none, 0 / 1
    bool input_blocked; // last update was blocked (a dialog or the MIDI picker owns the mouse)
    int tip_key;        // jack under the mouse for the tooltip ((id << 9) | (is_out << 8) | port, -1 = none)
    double tip_since;   // when the mouse arrived on it
    int knob_id, knob_param;
    int wheel_id, wheel_param; // wheel changes grouped into one undo step
    double wheel_time;
    int pad_note, pad_channel; // PAD: note held
    double last_click_time;
    Vector2 last_click_pos;
    char hover_text[128];
    char status[160];   // last edit (undo / redo / delete ...), for the status line
    double status_time;

    // Module menu (right-click on a panel).
    bool menu_open;
    int menu_id;
    Vector2 menu_pos;

    // Step grids: the drag in progress (one undo step), and the step menu.
    int grid_id, grid_widget, grid_row, grid_col, grid_paint;
    bool step_menu_open;
    int step_menu_id, step_menu_kind, step_menu_row, step_menu_col, n_step_items;
    Vector2 step_menu_pos;
    RkMenuItem step_items[RK_MENU_MAX];

    // Scales the QUANTIZER chooser offers: the built-ins, then scales/*.scl.
    FwScale scales[RACK_SCALES_MAX];
    int n_scales; // 0 = not listed yet

    // Module browser.
    bool browser_open;
    Vector2 browser_pos;
    RkVec browser_world; // where the module goes
    char query[32];
    int browser_sel;
    const FwModuleType* results[RACK_BROWSER_MAX];
    int n_results;

    RackCache* cache;
    int n_cache, cap_cache;
    float cache_zoom;
    RackLight lights[RACK_LIGHTS];
    int caches_rendered; // panel textures (re)drawn, for the frame-time report

    // All cables, drawn into one texture (2x supersampled, premultiplied
    // alpha) and redrawn only when the patch, the view or the hover changes.
    RenderTexture2D cable_rt;
    uint64_t cable_key;
    int cable_renders; // for the frame-time report
} RackUi;

void rack_ui_init(RackUi* r, FwEngine* e, MidiUi* midi, Rectangle area);
void rack_ui_free(RackUi* r);
// After a patch load: forget the history, re-lay out if needed, fit the view.
void rack_ui_patch_loaded(RackUi* r, int patch_version);
void rack_ui_set_area(RackUi* r, Rectangle area);
void rack_ui_fit(RackUi* r);
// One zoom step in (+1) or out (-1) about the rack's centre (the top bar's
// buttons, Ctrl +/-), landing on 100% on the way.
void rack_ui_zoom_step(RackUi* r, int dir);

// Per frame: mouse and keys (blocked: another popup owns the mouse; typing:
// a text field owns the keys).
void rack_ui_update(RackUi* r, bool blocked, bool typing);
void rack_ui_draw(RackUi* r);
void rack_ui_draw_popups(RackUi* r); // browser and module menu, on top of everything
// A rack popup (browser, menu) owns the mouse / keyboard this frame.
bool rack_ui_popup_open(const RackUi* r);
bool rack_ui_typing(const RackUi* r);

// Shortcuts the top bar offers too.
void rack_ui_undo(RackUi* r);
void rack_ui_redo(RackUi* r);
void rack_ui_open_browser(RackUi* r, Vector2 screen_pt);
void rack_ui_set_query(RackUi* r, const char* q);

// Colour of cable palette entry i (opacity applied by the drawing).
Color rack_ui_cable_color(int i);

#endif
