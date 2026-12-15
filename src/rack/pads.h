#ifndef RK_PADS_H
#define RK_PADS_H
// The PADS module's UI logic (midi/pads.h), plain C (no graphics library): which pad a
// grid cell or a numpad key is, the velocity of a click or a key, live
// record into the DRUM SEQ (undoable), MIDI learn, and the text on a pad.
//
// Layout. The grid shows pad 13-16 on the top row and pads 1-4 on the
// bottom, and the numeric keypad plays them in the same shape:
//
//     7  8  9  -        pads 13 14 15 16
//     4  5  6  +        pads  9 10 11 12
//     1  2  3  Enter    pads  5  6  7  8
//     0  .  /  *        pads  1  2  3  4

#include <stdint.h>

#include "engine/graph.h"
#include "midi/pads.h"
#include "rack/edit.h"

#define RK_PADS_ROWS 4
#define RK_PADS_COLS 4
#define RK_PADS_ACCENT_VEL 110 // a hit this hard or harder records as an accented step

// Grid cell (row 0 = top) <-> pad (0-15, 0 = bottom-left).
int rk_pads_pad_at(int row, int col);
void rk_pads_cell(int pad, int* row, int* col);

// The numpad keys in reading order, as the app reports them (it maps its
// key codes to these positions): 7 8 9 - / 4 5 6 + / 1 2 3 Enter / 0 . / *.
typedef enum {
    RK_NUM_7, RK_NUM_8, RK_NUM_9, RK_NUM_MINUS,
    RK_NUM_4, RK_NUM_5, RK_NUM_6, RK_NUM_PLUS,
    RK_NUM_1, RK_NUM_2, RK_NUM_3, RK_NUM_ENTER,
    RK_NUM_0, RK_NUM_DOT, RK_NUM_SLASH, RK_NUM_STAR,
    RK_NUM_KEYS
} RkNumKey;
int rk_pads_key_pad(RkNumKey key);     // the pad a key plays
const char* rk_pads_key_label(int pad); // "7", "-", "Ent" ... shown on the pad

// Velocity of a click at height rel (0 = top of the pad .. 1 = bottom):
// higher = harder, 127 at the top down to 38 at the bottom.
int rk_pads_click_velocity(float rel);
// Velocity of a key: the KEY VEL knob, or 127 with the accent modifier.
int rk_pads_key_velocity(float key_vel, int accent);

// Live record: the sequence step (a transport bar step: clock edges since
// reset) a hit at `pos` (bar steps, fractional) is written to. QUANTIZE on:
// the nearest step, where every second step sits late by the DRUM SEQ's
// swing ((swing - 0.5) x 2 steps), exactly as it plays; off: the step
// sounding at that moment (the last one that started).
int64_t rk_pads_record_step(double pos, float swing, int quantize);

// The first DRUM SEQ in the patch (the one PADS record into), NULL if none.
FwNode* rk_pads_drum_seq(const FwGraph* g);

typedef struct {
    int track;   // 0-5
    int pattern; // 0-3 (the pattern the DRUM SEQ shows: its PATTERN knob)
    int step;    // 0-15, in the track
    int accent;
    int skipped; // the DRUM SEQ will skip it once (recorded before it played: heard live already)
} RkPadsRecorded;

// Write one logged hit into the DRUM SEQ, as an undoable data edit (inside
// the caller's rk_edit_data_begin / end, if one is open: a take). Returns 1
// if written; 0 if the pad records into no track, there is no DRUM SEQ, or
// the hit has no position (clock stopped) or the DRUM SEQ hasn't started.
int rk_pads_record(RkEdit* e, int pads_id, const FwPadsEvent* ev, RkPadsRecorded* out);

// MIDI learn: if the module learned a note, store it in the pad's word (one
// undo step) and, if it came on another channel than CHANNEL (and CHANNEL
// isn't omni), set CHANNEL to it (a second step). Returns 1 and the pad and
// note if it did.
int rk_pads_apply_learned(RkEdit* e, int pads_id, int* pad, int* note);

// What a pad is patched to, for its face: the module (and input, if it isn't
// the usual trig) its trig jack feeds - "KICK", "HAT open", "KICK +1" - or,
// for a pad without a cable, the DRUM SEQ track it records into and what
// that track plays ("T3 HAT"); "" if neither.
void rk_pads_label(const FwGraph* g, int pads_id, int pad, char* buf, int len);

#endif
