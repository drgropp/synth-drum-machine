#ifndef RK_EDIT_H
#define RK_EDIT_H
// Rack edits with undo: add / delete / duplicate / reset modules, move
// them (drag with push-aside), knob changes (one undo step per drag), and
// the cable drag state machine. Plain C (no graphics library), UI thread: the app
// calls these from mouse and key handlers, the tests call them directly.
//
// Cable drag rules:
//   - from an output: a new cable; if the output already has cables and
//     Ctrl is not held, its newest cable is picked up by its output end
//   - from an unconnected input: a new cable (drop it on an output)
//   - from a connected input: its cable is picked up by its input end
//     (Ctrl: a new cable from the same output instead)
//   - drop on a valid jack (an input when the fixed end is an output, and
//     the other way round): connected, replacing the cable on that input
//   - drop anywhere else: a picked-up cable is removed, a new one dropped
// A picked-up cable is disconnected while it is dragged. The whole drag is
// one undo step.

#include "engine/graph.h"
#include "midi/midi_learn.h"
#include "rack/layout.h"
#include "rack/undo.h"

#define RK_CABLE_COLORS 6

// Cable colours: one per input that has a cable, cycling for new cables.
typedef struct {
    struct {
        int dst_id, dst_port, color;
    } * e;
    int n, cap;
    int next;
} RkCableColors;

typedef struct {
    int active;
    int anchor_id, anchor_out, anchor_port; // the fixed end
    int picked;     // a cable was picked up (it is disconnected while dragged)
    FwCable orig;   // ... that cable
    int color;      // colour of the dragged cable
} RkCableDrag;

typedef struct {
    FwGraph* g;
    FwMidiLearn* learn;
    RkUndo undo;
    RkCableColors colors;
    RkCableDrag drag;
    // Module drag.
    int moving;     // id, 0 = none
    RkPosSnap move_base;
    // Knob drag.
    int param_id, param_index;
    float param_before;
    int data_open; // a data gesture (rk_edit_data_begin) is recording
} RkEdit;

void rk_edit_init(RkEdit* e, FwGraph* g, FwMidiLearn* learn);
void rk_edit_free(RkEdit* e);
// The patch was replaced (load): forget the history and the cable colours.
void rk_edit_reset_history(RkEdit* e);

// Modules. Each is one undo step. Return the new module's id or -1 / 0 or -1.
int rk_edit_add(RkEdit* e, const char* type, int x, int row);
int rk_edit_delete(RkEdit* e, int id);
int rk_edit_duplicate(RkEdit* e, int id); // same type and knobs, right of the original, no cables
int rk_edit_reset(RkEdit* e, int id);     // knobs back to defaults

// Module drag: begin, move_to every frame (from the drag-start layout, so
// pushed neighbours spring back), end (one undo step for everything moved).
void rk_edit_move_begin(RkEdit* e, int id);
void rk_edit_move_to(RkEdit* e, int x, int row);
void rk_edit_move_end(RkEdit* e);

// Knob drag: one undo step from begin to end (nothing if it didn't change).
void rk_edit_param_begin(RkEdit* e, int id, int param);
void rk_edit_param_end(RkEdit* e);
// A single change made at once (double-click to default, menu): one step.
void rk_edit_param_set(RkEdit* e, int id, int param, float norm);

// Data words (steps, patterns, scales): one gesture = one undo step. Between
// begin and end, every put is recorded (repeated puts of a word merge); a
// put outside a gesture is a step of its own.
void rk_edit_data_begin(RkEdit* e, const char* what);
// A data gesture that joins the newest undo step if that has the same group
// key (rk_undo_begin_group): a PADS record pass across many frames.
void rk_edit_data_begin_group(RkEdit* e, const char* what, uint64_t group);
void rk_edit_data_put(RkEdit* e, int id, int index, uint32_t value);
void rk_edit_data_end(RkEdit* e);

// Cables. begin returns 1 if a drag started.
int rk_cable_begin(RkEdit* e, int id, int is_out, int port, int ctrl);
// Whether dropping the dragged cable on this jack would connect it.
int rk_cable_valid_target(const RkEdit* e, int id, int is_out, int port);
// Drop: on a jack (has_target) or on nothing. Returns 1 if a cable was connected.
int rk_cable_end(RkEdit* e, int has_target, int id, int is_out, int port);
void rk_cable_cancel(RkEdit* e); // Esc: put a picked-up cable back

// Colour of the cable into an input (assigned on first use).
int rk_cable_color(RkEdit* e, int dst_id, int dst_port);
// Forget colours of cables that no longer exist.
void rk_cable_colors_prune(RkEdit* e);

int rk_edit_undo(RkEdit* e, const char** what);
int rk_edit_redo(RkEdit* e, const char** what);

// Changes since some moment: structure, positions, knobs, MIDI mappings.
// Modules count by type, label and rack slot, not id, so a patch restored
// by undo (where a module may have come back under a new id) hashes equal.
uint64_t rk_patch_hash(const FwGraph* g, const FwMidiLearn* learn);

// What a KICK's pad sends: the note and channel of the MIDI-TRIG feeding
// its trig input, if any (channel 0 = omni becomes 10). 1 if found.
int rk_pad_note(const FwGraph* g, int kick_id, int* channel, int* note);

#endif
