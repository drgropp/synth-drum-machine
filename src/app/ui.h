#ifndef FW_UI_H
#define FW_UI_H
// Immediate-mode widgets drawn with raylib: knob, button, stereo meter,
// on-screen piano. Knobs talk to params only through the lock-free param API.

#include <stdbool.h>

#include "dsp/param.h"
#include "raylib.h"

// Palette (original).
#define UI_BG ((Color){18, 20, 19, 255})
#define UI_PANEL ((Color){32, 36, 34, 255})
#define UI_PANEL_EDGE ((Color){58, 64, 60, 255})
#define UI_TEXT ((Color){222, 226, 214, 255})
#define UI_TEXT_DIM ((Color){132, 140, 130, 255})
#define UI_FERN ((Color){126, 196, 120, 255})
#define UI_REC ((Color){232, 72, 64, 255})
#define UI_WARN ((Color){240, 186, 70, 255})

typedef struct {
    int active;         // id of the knob being dragged, 0 = none
    float drag_last_y;
    int last_click_id;
    double last_click_time;
    int hot;            // id under the mouse this frame
    int context_id;     // knob/switch right-clicked this frame, 0 = none
} UiState;

void ui_begin(UiState* ui);

// While blocked (a popup menu owns the mouse this frame), widgets draw but
// ignore clicks, drags and the wheel.
void ui_set_blocked(bool blocked);
bool ui_blocked(void);

// A knob for one param. id must be unique and nonzero. Drag vertically
// (Shift = fine), mouse wheel, double-click = default. Right-click sets
// ui->context_id (the app opens the MIDI learn menu).
// Returns true while the knob is hovered or being dragged.
bool ui_knob(UiState* ui, int id, Vector2 center, float radius, FwParam* p, Color accent);

// An on/off switch for a two-state param (unit "on/off"), drawn in a knob
// cell. Click flips it; right-click sets ui->context_id. Returns the state.
bool ui_toggle(UiState* ui, int id, Vector2 center, float radius, FwParam* p, Color accent);

bool ui_button(Rectangle r, const char* text, Color fill, Color text_color);
bool ui_button_small(Rectangle r, const char* text, Color fill, Color text_color); // 10 px text

// Vertical meter, dB scale. level/hold are linear peak values.
void ui_meter(Rectangle r, float level, float hold);

// Draw text centred on x.
void ui_text_centered(const char* text, float x, float y, int size, Color c);

#endif
