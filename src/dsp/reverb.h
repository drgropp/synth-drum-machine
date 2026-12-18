#ifndef FW_REVERB_H
#define FW_REVERB_H
// REVERB: an algorithmic stereo reverb (plate / hall).
//
//   inputs : l, r (r unpatched: copies l)
//   outputs: l, r
//   knobs  : MODE (PLATE / HALL), SIZE, DECAY (RT60, s), DAMPING, PRE-DELAY,
//            MIX
//
// Signal path: the mono sum -> PRE-DELAY -> four allpass diffusers (the
// first echoes smear into a wash) -> an 8-line feedback delay network
// mixed by a Householder matrix (every line feeds every other, energy
// kept), each line with its own damping low-pass and a gain set so the
// network falls by 60 dB in DECAY seconds. Two lines are slowly modulated
// (a few samples) so long tails don't ring metallic. Left and right take
// the lines with orthogonal signs: two decorrelated outputs.
// PLATE: shorter lines (21-44 ms) and denser diffusion, bright; HALL:
// longer lines (40-94 ms), a softer onset. SIZE scales the lines 0.5x-1.5x.
// Linear throughout: nothing to oversample.

#include "dsp/module.h"

#define FW_RVB_LINES 8
#define FW_RVB_LINE_LEN 8192
#define FW_RVB_AP 4
#define FW_RVB_AP_LEN 1024
#define FW_RVB_PRE_LEN 16384

enum { FW_RVB_IN_L, FW_RVB_IN_R, FW_RVB_NUM_IN };
enum { FW_RVB_OUT_L, FW_RVB_OUT_R, FW_RVB_NUM_OUT };
enum { FW_RVB_P_MODE, FW_RVB_P_SIZE, FW_RVB_P_DECAY, FW_RVB_P_DAMPING, FW_RVB_P_PREDELAY, FW_RVB_P_MIX, FW_RVB_NUM_PARAMS };

typedef struct {
    FwModule m;
    float line[FW_RVB_LINES][FW_RVB_LINE_LEN];
    float lp[FW_RVB_LINES];
    float ap[FW_RVB_AP][FW_RVB_AP_LEN];
    float pre[FW_RVB_PRE_LEN];
    int pos;
    double mod_phase;
    float in_hp_x1, in_hp_y1;
} FwReverb;

extern const FwModuleClass fw_reverb_class;
void fw_reverb_init(FwReverb* r, const char* label, float sample_rate);

#endif
