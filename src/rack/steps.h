#ifndef RK_STEPS_H
#define RK_STEPS_H
// Step grids inside the sequencer panels (FW_W_GRID widgets): geometry,
// what each cell shows, and the edits the mouse makes. Plain C, UI thread;
// every edit goes through rk_edit_data_* so it is undoable and saved.
//
// STEP SEQ grid (FW_GRID_STEP_SEQ): 16 columns (steps) and 4 rows:
//   row 0 pitch: a bar from the middle line (0 = C4); click or drag sets
//                the pitch from the height (-24 .. +24 semitones)
//   row 1 gate, row 2 accent, row 3 slide: click toggles, drag paints
// DRUM SEQ grid (FW_GRID_DRUM_SEQ): 16 columns, 6 rows (tracks): click
// toggles a hit, drag paints; steps past a track's length are dimmed.
// Right-click a cell: a menu (accent, slide, ratchet, probability; track
// mute, length, probability; nudge early / late: micro-timing, shown as a
// small mark on the step toward the side it moves). Both grids show and edit the pattern the
// PATTERN knob selects; the playing step is lit.

#include "engine/graph.h"
#include "engine/panel.h"
#include "rack/edit.h"

#define RK_GRID_COLS 16
#define RK_STEP_TOGGLE_H 18.0f // height of the gate / accent / slide rows
#define RK_MENU_MAX 20

// PADS grid (FW_GRID_PADS): 4 x 4 pads, row 0 on top (rack/pads.h maps
// cells to pads). A click hits a pad (the rack UI handles it, not
// rk_grid_press); right-click: MIDI learn, the DRUM SEQ track it records
// into, default note.
int rk_grid_rows(int kind);
int rk_grid_cols(int kind);
// Panel-local point -> cell. 1 if inside the grid.
int rk_grid_cell(const FwPanelWidget* w, float lx, float ly, int* row, int* col);
// Panel-local rect of a cell.
void rk_grid_cell_rect(const FwPanelWidget* w, int row, int col, float* x, float* y, float* wd, float* ht);
// STEP SEQ pitch row: the pitch at panel-local height ly.
int rk_grid_pitch_at(const FwPanelWidget* w, float ly);

// The pattern a sequencer panel shows and edits: its PATTERN knob.
int rk_seq_pattern(const FwModule* m);

typedef struct {
    int on;        // step gate / drum hit
    int accent, slide;
    int ratchet;   // 1..4
    int prob;      // %: the step's (STEP SEQ) or the track's (DRUM SEQ)
    int pitch;     // semitones (STEP SEQ)
    int muted;     // track muted (DRUM SEQ)
    int in_length; // the column is within LENGTH / the track's length
    int nudge;     // micro-timing, 1/256 of a step (- early, + late; dsp/seq_transport.h)
} RkCellView;

// The Nudge menu's step: 1/32 of a step (8 units; about 4 ms on 16ths at 120 BPM).
#define RK_NUDGE_STEP 8

RkCellView rk_grid_cell_view(const FwModule* m, int kind, int row, int col);
// The column playing in this row, -1 if none (stopped before the first step).
int rk_grid_playhead(const FwModule* m, int kind, int row);

// Mouse: press starts a gesture (one undo step until rk_grid_release) and
// returns the paint value; drag applies it to the cells crossed.
int rk_grid_press(RkEdit* e, int id, const FwPanelWidget* w, int row, int col, float ly);
void rk_grid_drag(RkEdit* e, int id, const FwPanelWidget* w, int row, int col, float ly, int paint);
void rk_grid_release(RkEdit* e);

typedef enum {
    RK_ACT_ACCENT,
    RK_ACT_SLIDE,
    RK_ACT_RATCHET,    // value 1..4
    RK_ACT_PROB,       // step probability, value %
    RK_ACT_MUTE,
    RK_ACT_LENGTH,     // track length, value 1..16
    RK_ACT_TRACK_PROB, // value %
    RK_ACT_CLEAR,      // the whole row (track) or, for STEP SEQ, the pattern back to defaults
    RK_ACT_PAD_LEARN,  // PADS: arm MIDI learn for the pad
    RK_ACT_PAD_TRACK,  // PADS: record into DRUM SEQ track value (0 = none)
    RK_ACT_PAD_NOTE,   // PADS: back to the default note
    RK_ACT_NUDGE,      // micro-timing: value = units to add (- early, + late), 0 = back on the grid
} RkStepAction;

typedef struct {
    char label[40];
    RkStepAction action;
    int value;
    int checked;
} RkMenuItem;

// The right-click menu of a cell. Returns the number of items.
int rk_grid_menu(const FwModule* m, int kind, int row, int col, RkMenuItem* out, int max);
// Apply one item (one undo step).
void rk_grid_menu_apply(RkEdit* e, int id, int kind, int row, int col, const RkMenuItem* it);

#endif
