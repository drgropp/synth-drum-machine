#ifndef RK_JACK_INFO_H
#define RK_JACK_INFO_H
// What a jack is connected to, as text for the hover tooltip. Plain C (no
// graphics library): the rack UI draws it, the tests check it.
//
//   VCO pitch (input)        VCF lp (output)
//   <- MIDI-CV pitch         -> VCA in
//                            -> SCOPE in1
//
// Outputs list every cable in patch order; an input has at most one.

#include "engine/graph.h"

#define RK_TIP_LINES 10
#define RK_TIP_TEXT 72

typedef struct {
    char title[RK_TIP_TEXT];
    char line[RK_TIP_LINES][RK_TIP_TEXT]; // "-> MODULE jack" / "<- MODULE jack"
    int n;    // lines filled
    int more; // cables beyond RK_TIP_LINES (shown as "... and N more")
} RkJackTip;

// Fill tip for a jack of module node_id. Returns the number of cables on
// the jack (0 = not patched), or -1 if there is no such module or port.
int rk_jack_tip(const FwGraph* g, int node_id, int is_out, int port, RkJackTip* tip);

#endif
