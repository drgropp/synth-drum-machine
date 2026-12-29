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

#include "io/gamepad_input.h"
#include <stdbool.h>
#include <stdint.h>

#include "app/midi_ui.h"
#include "app/ui.h"
#include "engine/engine.h"
#include "raylib.h"
#include "dsp/tuning.h"
#include "dsp/scale.h"
#include "rack/pads.h"
#include "rack/edit.h"
#include "rack/steps.h"
#include "rack/view.h"

typedef enum { RACK_IDLE, RACK_PAN, RACK_MOVE, RACK_KNOB, RACK_CABLE, RACK_PAD, RACK_GRID, RACK_SCROLL, RACK_PADS } RackMode;

// PADS modules on screen: the hit counts last seen and the light flashes.
#define RACK_PADS_MAX 8
typedef struct {
    int id; // 0 = free
    unsigned last[16];
    double until[16];
    int vel[16];
} RackPadsLights;

typedef struct {
    int id;
    const FwNode* node;
    RenderTexture2D rt;
    float zoom;
    int w, h;
    RenderTexture2D txt; // ANALOG: the panel's text at 1x (premultiplied), put on the screen pixel for pixel
    int tw, th;
    int theme;           // the theme it was drawn in
    bool seen;    // visible this frame
    char tag[24]; // the panel tag it was drawn with (EPIANO: the model): redrawn when it changes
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
    int theme;           // RkTheme (rack/theme.h): ANALOG or FLAT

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
    int pads_id, pads_pad;     // PADS: the pad held with the mouse
    int key_pads_id;           // the PADS module the numpad plays (0 = none)
    unsigned key_pads_down;    // its pads held on the numpad (bit per pad)
    RackPadsLights pads_lights[RACK_PADS_MAX];
    RkPadsTake pads_takes[RACK_PADS_MAX]; // each PADS module's record pass (one undo step)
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
    // The game controller GAMEPAD reads (set by the app; may be NULL), and
    // the names its picker menu offered.
    FwGamepadInput* gamepad;
    char gp_names[RK_MENU_MAX][FW_GP_NAME];

    // Scales the QUANTIZER chooser offers: the built-ins, then scales/*.scl.
    FwScale scales[RACK_SCALES_MAX];
    int n_scales; // 0 = not listed yet
    // Tunings (TUNING, the top bar): 12-TET, then scales/*.scl; keyboard
    // mappings: none (index 0, unused), then scales/*.kbm.
    FwScale tunings[RACK_SCALES_MAX];
    int n_tunings;
    FwKbm kbms[RACK_SCALES_MAX];
    int n_kbms;

    // Module browser.
    bool browser_open;
    Vector2 browser_pos;
    RkVec browser_world; // where the module goes
    char query[32];
    int browser_sel;
    int browser_scroll; // first visible list row
    const FwModuleType* results[RACK_BROWSER_MAX];
    int n_results;

    RackCache* cache;
    int n_cache, cap_cache;
    float cache_zoom;
    RackLight lights[RACK_LIGHTS];
    int caches_rendered; // panel textures (re)drawn, for the frame-time report

    float fit_x, fit_y, fit_zoom; // the view the last rack_ui_fit left (zoom 0: none)

    // All cables, drawn into one texture (2x supersampled, premultiplied
    // alpha) and redrawn only when the patch, the view or the hover changes.
    RenderTexture2D cable_rt; // the cables of the rack area (with room to grow: a resize needn't reallocate)
    int cable_w, cable_h;     //   the part in use, px
    int cable_reallocs;       //   times it was (re)allocated (smoke run)
    uint64_t cable_key;
    int cable_renders; // for the frame-time report
} RackUi;

void rack_ui_init(RackUi* r, FwEngine* e, MidiUi* midi, Rectangle area);
void rack_ui_free(RackUi* r);
// After a patch load: forget the history, re-lay out if needed, fit the view.
void rack_ui_patch_loaded(RackUi* r, int patch_version);
void rack_ui_set_area(RackUi* r, Rectangle area);
void rack_ui_fit(RackUi* r);
// The view is still where the last fit put it (no zoom or pan since): the
// app fits again when the window size changes.
bool rack_ui_is_fitted(const RackUi* r);
// The tunings (12-TET first) and keyboard mappings (index 0: none) on offer,
// listed from scales/ the first time.
const FwScale* rack_ui_tunings(RackUi* r, int* n);
const FwKbm* rack_ui_kbms(RackUi* r, int* n);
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
// The numeric keypad: pad `pad` (0-15) of the first PADS module, pressed
// (velocity 1-127, 0 = the KEY VEL knob; accent = 127) or released.
// Returns 0 if there is no PADS module.
int rack_ui_pads_key(RackUi* r, int pad, bool down, bool accent);
void rack_ui_pads_keys_release(RackUi* r); // window lost focus, typing: let go of all

void rack_ui_undo(RackUi* r);
void rack_ui_redo(RackUi* r);
void rack_ui_open_browser(RackUi* r, Vector2 screen_pt);
void rack_ui_set_query(RackUi* r, const char* q);

// Colour of cable palette entry i (opacity applied by the drawing).
Color rack_ui_cable_color(int i);

#endif
