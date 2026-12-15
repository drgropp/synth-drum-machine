#ifndef RK_LAYOUT_H
#define RK_LAYOUT_H
// Rack layout: modules sit in rows, at whole HP columns, and never overlap.
// Placing a module where others are pushes them aside, the ones left of
// its centre to the left and the rest to the right (cascading; nothing goes
// left of column 0 - then everything shifts right instead). Plain C.

#include "engine/graph.h"
#include "rack/view.h"

// Positions of every LIVE module at one moment (a drag restores it every
// frame, so neighbours spring back when the dragged module moves on).
typedef struct {
    int n;
    int* id;
    int* x;
    int* y;
} RkPosSnap;

int rk_snap_take(const FwGraph* g, RkPosSnap* s); // 0, or -1 (no memory)
void rk_snap_restore(FwGraph* g, const RkPosSnap* s);
void rk_snap_free(RkPosSnap* s);

int rk_node_hp(const FwNode* n); // width in HP

// The rack slot for a module whose top-left corner is dragged to `world`
// (snapped to the nearest HP column and row, never negative).
void rk_snap_slot(RkVec world, int* x, int* row);

// Put module `id` at (x, row) and push the others in that row aside
// (dragging: left of its centre to the left, the rest to the right).
void rk_place(FwGraph* g, int id, int x, int row);
// Insert module `id` at (x, row) (adding, duplicating): if x falls inside
// another module it goes right after it; modules from there on are pushed
// right. Nothing moves left.
void rk_insert(FwGraph* g, int id, int x, int row);

// 1 if no two LIVE modules overlap and all sit on whole, non-negative slots.
int rk_layout_ok(const FwGraph* g);
// Make it so: round positions to slots, then in each row push overlapping
// modules right (in order of position). Returns how many modules moved.
int rk_layout_fix(FwGraph* g);
// Lay every module out afresh in insertion order, rows of at most max_hp
// (for patches without rack positions).
void rk_layout_pack(FwGraph* g, int max_hp);
// First free column at or after x in a row where a module of width hp fits.
int rk_free_x(const FwGraph* g, int row, int x, int hp, int ignore_id);

#endif
