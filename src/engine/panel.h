#ifndef FW_ENGINE_PANEL_H
#define FW_ENGINE_PANEL_H
// Panel layouts: how a module type looks in the rack. Each registry entry
// points at one (engine/panels.c): a width in HP and a list of widgets -
// knobs, switches, jacks, lights, labels, a meter, a pad - placed in panel
// pixels at zoom 1. Plain data: the rack logic (src/rack) hit-tests it and
// the app (src/app) draws it, so a new module gets a panel by adding a
// layout, with no change to either.
//
// Geometry. A panel is FW_PANEL_H tall (one rack row) and hp * FW_HP_PX
// wide. Positions are panel pixels from its top-left corner: the centre of
// a knob, switch, jack, light or label; the top-left corner of a meter or
// pad (which also have a size).

#include <stdint.h>

#include "dsp/module.h"

#define FW_HP_PX 15.0f        // one HP at zoom 1
#define FW_PANEL_H 380.0f     // one rack row at zoom 1
#define FW_PANEL_HEAD 30.0f   // title strip
#define FW_KNOB_R 16.0f       // a MEDIUM knob (FW_W_KNOB)
#define FW_KNOB_SMALL_R 12.0f // a TRIM knob (FW_W_KNOB_SMALL)
#define FW_KNOB_LARGE_R 21.0f // a LARGE knob (chosen per param in the registry)
#define FW_JACK_R 9.0f
#define FW_SWITCH_W 24.0f
#define FW_SWITCH_H 14.0f
#define FW_LIGHT_R 4.0f
#define FW_OUT_BOX_W 32.0f    // outputs sit in a box with their label
#define FW_OUT_BOX_TOP 24.0f  // box from y - TOP ...
#define FW_OUT_BOX_BOTTOM 13.0f // ... to y + BOTTOM

typedef enum {
    FW_W_KNOB,       // index = param
    FW_W_KNOB_SMALL, // index = param
    FW_W_SWITCH,     // index = param (a two-state param, unit "on/off")
    FW_W_IN,         // index = input port
    FW_W_OUT,        // index = output port
    FW_W_LIGHT,      // light(m) gives its state
    FW_W_LABEL,      // static text
    FW_W_METER,      // stereo level meter (OUTPUT): x, y, w, h
    FW_W_PAD,        // a pad to hit (KICK): x, y, w, h
    FW_W_GRID,       // a step grid (sequencers): x, y, w, h; index = FW_GRID_* (see rack/steps.h)
    FW_W_SCALE,      // the scale chooser (QUANTIZER, TUNING): x, y, w, h; index FW_SCW_* (which list)
    FW_W_GAMEPAD,    // GAMEPAD's display: x, y, w, h; index = FW_GPW_* (what it shows)
    FW_W_READOUT,    // PITCH READOUT's display: x, y, w, h
} FwWidgetKind;
// FW_W_SCALE choosers: the scale (data words 0..: QUANTIZER, TUNING) or the
// keyboard mapping (TUNING's words after the scale).
enum { FW_SCW_SCALE = -1, FW_SCW_KBM = 1, FW_SCW_RESEED = 2 }; // (RESEED: FREE TIME's groove button)

enum { FW_GRID_STEP_SEQ, FW_GRID_DRUM_SEQ, FW_GRID_PADS };

typedef enum {
    FW_LIGHT_LEVEL, // light() is a brightness, 0..1
    FW_LIGHT_COUNT, // light() is an event counter: the light flashes when it changes
} FwLightMode;

typedef struct {
    FwWidgetKind kind;
    float x, y;
    float w, h;       // meter, pad
    int index;        // param or port; -1 for other widgets
    const char* text; // label; NULL = the param or port name
    float (*light)(const FwModule* m); // lights: any thread-safe read (atomics)
    FwLightMode mode;
    uint32_t color;   // light colour 0xRRGGBB; 0 = the module's accent
    int show_choice;  // knob of a choice param: print the current choice above it (EPIANO's MOD DEST)
} FwPanelWidget;

typedef struct {
    int hp;                       // width in HP
    int n;
    const FwPanelWidget* w;
    const char* (*tag)(const FwModule* m); // optional text at the right of the title (e.g. the kick model)
} FwPanelLayout;

// The layouts (engine/panels.c).
extern const FwPanelLayout fw_panel_midi_cv, fw_panel_midi_trig, fw_panel_clock, fw_panel_vco, fw_panel_noise,
    fw_panel_mixer, fw_panel_adsr, fw_panel_vcf, fw_panel_vca, fw_panel_kick, fw_panel_mix, fw_panel_output,
    fw_panel_lfo, fw_panel_clock_div, fw_panel_sample_hold, fw_panel_quantizer, fw_panel_step_seq, fw_panel_drum_seq,
    fw_panel_snare, fw_panel_hat, fw_panel_pads, fw_panel_epiano, fw_panel_ladder, fw_panel_delay, fw_panel_chorus,
    fw_panel_reverb, fw_panel_drive, fw_panel_crush, fw_panel_gamepad, fw_panel_merge, fw_panel_split, fw_panel_poly_sum,
    fw_panel_tuning, fw_panel_free_pitch, fw_panel_pitch_readout, fw_panel_free_time;

// Knob sizes (milestone 10). A knob widget is MEDIUM (FW_W_KNOB) or TRIM
// (FW_W_KNOB_SMALL) unless its type's registry entry picks a size for that
// param (FwModuleType.knobs). The size sets the knob's radius, its value
// ring (t0 .. t1 around it) and so where its label goes, in both themes.
typedef enum { FW_KNOB_AUTO, FW_KNOB_LARGE, FW_KNOB_MEDIUM, FW_KNOB_TRIM } FwKnobSize;
typedef struct {
    int param;       // -1 ends a list
    FwKnobSize size;
} FwKnobPick;
struct FwModuleType;
// The size of knob widget w on a panel of type t (t may be NULL: the widget's own).
FwKnobSize fw_panel_knob_size(const struct FwModuleType* t, const FwPanelWidget* w);
float fw_panel_knob_r(FwKnobSize s);
void fw_panel_knob_ring(FwKnobSize s, float* t0, float* t1);

// GAMEPAD display parts (FW_W_GAMEPAD index).
enum { FW_GPW_NAME, FW_GPW_LSTICK, FW_GPW_RSTICK, FW_GPW_L2, FW_GPW_R2 };

// Size of a widget's hit area / drawing, in panel pixels (rect: x, y, w, h),
// on a panel of type t (for the knob sizes; NULL = the widget's own size).
void fw_panel_widget_rect(const struct FwModuleType* t, const FwPanelWidget* w, float* x, float* y, float* wd, float* ht);

#endif
