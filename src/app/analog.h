#ifndef FW_APP_ANALOG_H
#define FW_APP_ANALOG_H
// The ANALOG theme's drawing (milestone 10): hardware faceplates. An
// original look: dark painted or brushed panels with an accent per family
// (rack/theme.h), mounting screws, engraved titles; knobs with a skirt, a
// soft shadow, a pointer line and a value arc; metal jacks with a hex nut,
// outputs on a darker inset plate; LEDs with a glow, slide switches, rubber
// pads; rails with holes; thick glossy cables with plug bodies.
//
// What doesn't move is drawn once into the panel caches (rack_ui.c): the
// art at 2x (smooth edges without MSAA) and, separately, the text at 1x in
// a TrueType font at the exact pixel size, put on the screen pixel for
// pixel so it stays crisp. The moving parts (pointers, arcs, LEDs, sliders)
// are drawn each frame on top.

#include <stdbool.h>

#include "engine/graph.h"
#include "raylib.h"
#include "rack/view.h"

void an_init(void);     // after the window opens
void an_shutdown(void); // before it closes

// The panel font at px pixels (a TrueType font loaded at that size; the
// default font if none could be loaded). an_font_name: which one.
Font an_font(int px);
const char* an_font_name(void);
float an_text_width(const char* t, int px);
// Text with its top-left corner at (x, y), snapped to whole pixels.
void an_text(const char* t, float x, float y, int px, Color c);

// Panel caches. Art: the whole faceplate but its text, s = texture pixels
// per panel pixel. Text: every static label at 1x (s = the zoom).
void an_panel_art(const FwNode* n, float s, int w_px, int h_px, Color accent);
void an_panel_text(const FwNode* n, float s, Color accent);

// Moving parts, in screen pixels (z = zoom).
void an_knob(const FwNode* n, const FwPanelWidget* w, Vector2 c, float z, float pos, float from, Color accent, bool hot);
void an_switch(Vector2 c, float z, bool on, bool hot, Color accent);
void an_light(Vector2 c, float z, float v, Color col);

// The recessed windows' contents. A step key (STEP SEQ / DRUM SEQ cell)
// lit at lit_a (0 = off) in colour lit; play = the playhead is on it. A
// STEP SEQ pitch cell as an LED column. A PADS pad (flash 0..1; edge 0
// normal, 1 held, 2 learning, pulse 0..1). The OUTPUT meter as an LED
// ladder. Display text (amber, backlit). The knob value tag.
void an_step_key(Rectangle c, float z, bool beat, bool in_length, Color lit, float lit_a, bool play);
void an_pitch_leds(Rectangle c, float z, int pitch, int pitch_max, bool on, float alpha, Color col, bool play);
void an_pad(Rectangle c, float z, bool jack, float flash, Color flash_col, int edge, float pulse);
void an_meter(Rectangle r, float level, float hold, float z);
void an_display_text(const char* t, float cx, float y, int px, bool bright);
void an_value_tag(Vector2 knob, float above, const char* t, Color accent);

// Smoke: every type's labels and choice names, measured as drawn at 100%
// (flat = the FLAT theme's), against each other and the other widgets.
// Returns the number of overlaps; report gets one line each.
int an_check_labels(int flat, char* report, int cap);

// The rack behind the panels: dark, with rails (with holes) at the top and
// bottom of every row.
void an_rack_prepare(RkRect area, const RkView* v); // before drawing (renders the rail strip if needed)
void an_rack(RkRect area, const RkView* v);

// One cable pass (rack_ui.c draws all cables pass by pass, so each pass is
// one batch): 0 shadow, 1 jacket, 2 core, 3 gloss, 4 plugs. thick = the
// cable's width in pixels.
void an_cable_pass(int pass, Vector2 a, Vector2 c1, Vector2 c2, Vector2 b, float thick, float z, Color col, float opacity);
#define AN_CABLE_PASSES 5

#endif
