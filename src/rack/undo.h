#ifndef RK_UNDO_H
#define RK_UNDO_H
// Undo / redo for rack edits. A step (one Ctrl+Z) is a list of actions:
//   MODULE  a module appeared or disappeared (with a full snapshot: type,
//           label, position, seed, params, its cables, its MIDI mappings)
//   CABLE   the cable into one input changed (none <-> from an output)
//   PARAM   a knob moved (position 0..1)
//   MOVE    a module moved (rack slot)
//   DATA    one of a module's data words changed (a step, a scale word)
// Undo applies a step's actions backwards in reverse order, redo forwards.
//
// Ids. Undoing a delete brings the module back with its old id, unless
// that id is still held by the module fading out (two-phase removal): then
// it gets a fresh id, and the undo history follows it through a remap
// table, so later steps still find "the same" module. Plain C, UI thread.

#include <stdint.h>

#include "engine/graph.h"
#include "midi/midi_learn.h"

typedef struct {
    int src_id, src_port; // src_id 0 = no cable
} RkEnd;

typedef struct {
    char type[24];
    char label[FW_LABEL_MAX];
    int id;
    int x, y;
    uint32_t seed;
    int n_params;
    float norm[FW_MAX_PARAMS];
    int n_cables;
    FwCable* cables; // every cable into or out of the module
    int n_maps;
    struct {
        int param, channel, cc;
    } maps[FW_MAX_PARAMS]; // (one mapping per param)
    int n_data;
    uint32_t* data; // its data words (patterns, scale)
} RkModuleSnap;

typedef enum { RK_A_MODULE, RK_A_CABLE, RK_A_PARAM, RK_A_MOVE, RK_A_DATA } RkActionKind;

typedef struct {
    RkActionKind kind;
    int present_after;  // MODULE: 1 = added by the step, 0 = removed
    RkModuleSnap* snap; // MODULE
    int id;             // CABLE: dst module; PARAM, MOVE: the module
    int index;          // CABLE: dst input; PARAM: param; DATA: word
    RkEnd before, after;     // CABLE
    float before_v, after_v; // PARAM
    int bx, by, ax, ay;      // MOVE
    uint32_t before_w, after_w; // DATA
} RkAction;

typedef struct {
    char what[40];
    RkAction* a;
    int n, cap;
    uint64_t group; // 0, or a key: rk_undo_begin_group adds to the last step with the same key
} RkStep;

#define RK_UNDO_MAX 256 // steps kept

typedef struct {
    RkStep* undo; // oldest first
    int n_undo;
    RkStep* redo; // next redo last
    int n_redo;
    RkStep cur;   // being recorded
    int open;
    int* remap;   // pairs: old id, new id
    int n_remap, cap_remap;
} RkUndo;

void rk_undo_init(RkUndo* u);
void rk_undo_free(RkUndo* u);
void rk_undo_clear(RkUndo* u); // e.g. after loading a patch

// Recording: begin, add actions, end (an empty step is dropped). A new step
// clears the redo list.
void rk_undo_begin(RkUndo* u, const char* what);
// The same, but if the newest undo step has this group key (non-zero) and
// nothing was undone since, it is reopened: what follows joins it (one
// Ctrl+Z for a whole PADS record pass). Any other step in between, or an
// undo, starts a new one.
void rk_undo_begin_group(RkUndo* u, const char* what, uint64_t group);
void rk_undo_end(RkUndo* u);
void rk_undo_add_module(RkUndo* u, int present_after, RkModuleSnap* snap); // takes ownership
void rk_undo_add_cable(RkUndo* u, int dst_id, int dst_port, RkEnd before, RkEnd after);
void rk_undo_add_param(RkUndo* u, int id, int param, float before, float after);
void rk_undo_add_move(RkUndo* u, int id, int bx, int by, int ax, int ay);
// A data word; merged with an earlier change of the same word in this step.
void rk_undo_add_data(RkUndo* u, int id, int index, uint32_t before, uint32_t after);

// 0, or -1 if there is nothing to undo / redo. *what (if given) names the step.
int rk_undo_undo(RkUndo* u, FwGraph* g, FwMidiLearn* learn, const char** what);
int rk_undo_redo(RkUndo* u, FwGraph* g, FwMidiLearn* learn, const char** what);
int rk_undo_can_undo(const RkUndo* u);
int rk_undo_can_redo(const RkUndo* u);

// The current id of a module the history knows as `id`.
int rk_undo_resolve(const RkUndo* u, int id);

// Snapshot of a LIVE module, with its cables and MIDI mappings (NULL if
// none or no memory). Free with rk_snap_module_free.
RkModuleSnap* rk_snap_module(const FwGraph* g, const FwMidiLearn* learn, int id);
void rk_snap_module_free(RkModuleSnap* s);
// The cable state of an input.
RkEnd rk_end_of(const FwGraph* g, int dst_id, int dst_port);

#endif
