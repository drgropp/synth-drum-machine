#ifndef FW_VCO_H
#define FW_VCO_H
// VCO: band-limited analog-style oscillator.
//   saw, pulse, triangle, sine; all +/-5 V.
//   pitch in 1 V/oct (0 V = C4), exponential FM in, PWM in.
//   Slow analog drift (a few cents of smooth random wander).
//
// Milestone 6a:
//   sync   hard sync: each rising edge (through +0.5 V) restarts the cycle
//          (patch another VCO's saw here: the classic sync lead; its ramp
//          gives the edge's time exactly, a pulse to ~0.07 sample)
//   soft   soft sync: an edge restarts the cycle only if it is within a
//          quarter cycle of its own wrap: a gentle pull into lock, from a
//          slave a little flat or a little sharp
//   lin    linear FM, through zero: the frequency moves by
//          LIN FM * 2 * (lin / 5 V) times itself, so at LIN FM 1 a -2.5 V
//          input stops the oscillator and lower runs it backwards
//          (cleanly: no stuck or clicking phase).
//   ANALOG fixed tolerances from the module's seed (tuning offset,
//          1 V/oct scale error, pulse width offset) and a slow drift;
//          0 = exact.
//
// Anti-aliasing (dsp/blep.h): every corner - saw and pulse edges, triangle
// corners, sync restarts, backwards wraps - gets a band-limited step or ramp
// at its exact sub-sample time. At quality ECO the 2-sample kernel (as
// before 6a); at HIGH the 6-sample one (outputs 2 samples late). With
// nothing in sync / soft / lin at ECO the VCO runs its pre-6a code, sample
// for sample.

#include "dsp/analog.h"
#include "dsp/drift.h"
#include "dsp/module.h"
#include "dsp/rng.h"

// gate: only for ANALOG's per-note variation (every rising edge is a new
// strike with its own small pitch offset, the same key repeated too);
// unpatched, a new note is a jump of the pitch input alone.
enum { FW_VCO_IN_PITCH, FW_VCO_IN_FM, FW_VCO_IN_PWM, FW_VCO_IN_SYNC, FW_VCO_IN_SOFT, FW_VCO_IN_LIN, FW_VCO_IN_GATE, FW_VCO_NUM_IN };
enum { FW_VCO_OUT_SAW, FW_VCO_OUT_PULSE, FW_VCO_OUT_TRI, FW_VCO_OUT_SINE, FW_VCO_NUM_OUT };
enum {
    FW_VCO_P_COARSE, // semitones
    FW_VCO_P_FINE,   // cents
    FW_VCO_P_PW,     // pulse width 0.05..0.95
    FW_VCO_P_PWM,    // PWM depth
    FW_VCO_P_FM,     // FM depth (V/oct per volt)
    FW_VCO_P_DRIFT,  // drift depth in cents
    FW_VCO_P_LINFM,  // linear FM depth (0..1)
    FW_VCO_P_ANALOG, // 0..1
    FW_VCO_NUM_PARAMS
};

#define FW_VCO_RING 8
#define FW_VCO_SYNC_V 0.5f // the sync inputs' threshold (rising)

typedef struct {
    double phase; // [0, 1)
    FwDrift drift;
    float drift_now;
    FwRng rng;
    // Event path (dsp/blep.h): naive samples plus corrections, per output.
    float ring[FW_VCO_NUM_OUT][FW_VCO_RING];
    uint32_t n;     // sample counter (ring index)
    int ev;         // 0 = the pre-6a path, 1 = events with the ECO kernel, 2 = the HIGH kernel
    float sync_prev, soft_prev;
    float pw_prev; // the last sample's pulse width (-1: none yet)
    FwAnalog analog;
    float an_drift_from;
    int an_gate_high; // the gate input's Schmitt state
} FwVcoVoice;

// Poly (7a): one oscillator per channel (of pitch and the other inputs),
// each its own start phase, drift and analog part.
typedef struct {
    FwModule m;
    FwVcoVoice v[FW_MAX_CHANNELS];
    int n_ch;
    int force_ev; // tests: -1 = choose by quality and patching, else that path
    int force_scalar; // tests: the plain C poly path even where SIMD is available
    float poly[FW_VCO_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwVco;

extern const FwModuleClass fw_vco_class;

void fw_vco_init(FwVco* v, const char* label, float sample_rate, unsigned seed);

#endif
