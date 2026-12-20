#ifndef FW_FREE_TIME_H
#define FW_FREE_TIME_H
// FREE TIME: unquantized timing. Triggers and gates go in on 8 lanes and
// come out moved off the grid, the way a drummer plays around the beat.
//
//   inputs : in1..in8 (trigs or gates), acc1..acc8 (their level, 0-10 V,
//            sampled at each hit; FW_FT_ACC_NORMAL_V when unpatched), reset
//            (restarts the groove: hit counts and DRIFT's wander, so every
//            playback from CLOCK's start is the same).
//            Poly: a poly cable into in1 (acc1) feeds lanes 2.. from its
//            channels 2.., for lanes whose own input is unpatched.
//   outputs: out1..out8 (the moved trigs / gates, their length kept),
//            vel1..vel8 (the hit's level after VELOCITY, held until the
//            lane's next hit: patch into a drum's accent), and poly / poly vel
//            (all 8 lanes on 8 channels).
//
// Where a hit goes, per lane:
//   offset = NUDGE (fixed, ms) + FEEL (all lanes: - pushed .. + laid back)
//          + DRIFT x a slow wander (-1..1, changing over a few seconds, like
//            a drummer drifting around the beat)
//          + JITTER x a random amount per hit (-1..1)
// Early hits need time in hand: everything is delayed by LOOKAHEAD (ms), so
// a hit can come up to LOOKAHEAD early; an offset earlier than that is held
// at -LOOKAHEAD. The panel shows that added latency (fw_free_time_latency_ms).
// LOOKAHEAD is 0 by default: no added latency, only late (laid-back) shifts.
// A hit the settings want earlier than LOOKAHEAD allows is clipped (played
// as early as it can be) and lights EARLY CLIPPED on the panel for
// FW_FT_CLIP_HOLD_S: raise LOOKAHEAD to let it through.
// Patch every lane of a groove through it so they keep together.
//
// Humanize: VELOCITY varies each hit's level by up to +/-50% (at 100%).
// GHOST is the chance (per main hit) of a quiet extra hit GHOST AT ms before
// (GHOST SIDE before), after, or either side (both) of it, at GHOST LVL of
// its level; a ghost before needs the lookahead (it never comes before the
// hit came in).
//
// Randomness is a hash of the seed, the lane and the hit's number since
// reset (DRIFT: of the time since reset), never a running generator: the
// same hits give the same groove, every time. The seed is the module's own
// (saved on its module line) mixed with data word 0, the groove: RESEED
// (the panel button) writes a new one, undoably, and the patch saves it.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"

#define FW_FT_LANES 8
#define FW_FT_QUEUE 32           // pending events per lane
#define FW_FT_ACC_NORMAL_V 8.0f  // acc input unpatched: room for VELOCITY both ways
#define FW_FT_GHOST_TRIG_MS 2.0f
#define FW_FT_DRIFT_PERIOD_S 2.0 // DRIFT's wander: a new random point every this long, smoothly joined
#define FW_FT_MAX_LATE_MS 200.0f // later offsets are held here
#define FW_FT_WORDS 1            // data word 0: the groove (RESEED)
#define FW_FT_CLIP_HOLD_S 1.0    // EARLY CLIPPED stays lit this long after a clipped hit

#define FW_FT_IN(k) (k)
#define FW_FT_IN_ACC(k) (FW_FT_LANES + (k))
#define FW_FT_IN_RESET (2 * FW_FT_LANES)
#define FW_FT_NUM_IN (2 * FW_FT_LANES + 1)
#define FW_FT_OUT(k) (k)
#define FW_FT_OUT_VEL(k) (FW_FT_LANES + (k))
#define FW_FT_OUT_POLY (2 * FW_FT_LANES)
#define FW_FT_OUT_POLY_VEL (2 * FW_FT_LANES + 1)
#define FW_FT_NUM_OUT (2 * FW_FT_LANES + 2)

#define FW_FT_P_NUDGE(k) (k)
#define FW_FT_P_DRIFT(k) (FW_FT_LANES + (k))
#define FW_FT_P_JITTER(k) (2 * FW_FT_LANES + (k))
enum {
    FW_FT_P_FEEL = 3 * FW_FT_LANES, // ms: - pushed (early) .. + laid back (late)
    FW_FT_P_VELOCITY,               // 0..1: level variation per hit
    FW_FT_P_GHOST,                  // 0..1: ghost-note chance per hit
    FW_FT_P_GHOST_LVL,              // 0..1 of the hit's level
    FW_FT_P_GHOST_AT,               // ms from the hit
    FW_FT_P_GHOST_SIDE,             // before / after / both
    FW_FT_P_LOOKAHEAD,              // ms: the added latency (how early a hit can come)
    FW_FT_NUM_PARAMS
};
enum { FW_FT_SIDE_BEFORE, FW_FT_SIDE_AFTER, FW_FT_SIDE_BOTH };

typedef struct {
    int64_t t;   // sample (module clock) it happens
    float level; // rise: the vel level
    int8_t rise; // 1 rise, 0 fall
} FwFtEvent;

typedef struct {
    FwFtEvent ev[FW_FT_QUEUE]; // sorted by t, oldest first
    int n;
    int in_high;      // input gate state (Schmitt)
    int64_t in_shift; // the offset (samples, lookahead included) of the gate now high: its fall moves the same
    int holds;        // rises not yet fallen
    float vel;        // held vel output
    uint32_t hits;    // hits since reset
    int gap;          // a rise while high: drop the output for this sample (a new edge)
} FwFtLane;

typedef struct {
    FwModule m;
    atomic_uint data[FW_FT_WORDS];
    uint32_t seed;         // the module's own (registry), mixed
    int64_t now;           // samples since init
    int64_t since;         // sample of the last reset (DRIFT's time base)
    int reset_high;
    FwFtLane lane[FW_FT_LANES];
    atomic_uint ui_latency; // float bits, ms
    atomic_uint ui_hits;    // hits out (panel light)
    int64_t last_clip;      // sample of the last early-clipped hit (very negative: none)
    atomic_uint ui_clipped; // early-clipped hits so far
    atomic_int ui_clip_lit; // one was clipped within FW_FT_CLIP_HOLD_S
    float poly[2][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwFreeTime;

extern const FwModuleClass fw_free_time_class;

void fw_free_time_init(FwFreeTime* f, const char* label, float sample_rate, uint32_t seed);

// Any thread: the latency it adds (LOOKAHEAD, ms) and hits played so far.
float fw_free_time_latency_ms(const FwFreeTime* f);
unsigned fw_free_time_hits(const FwFreeTime* f);
// Any thread: EARLY CLIPPED lit (a hit wanted earlier than LOOKAHEAD allows,
// within the last FW_FT_CLIP_HOLD_S), and how many were clipped so far.
int fw_free_time_early_clipped(const FwFreeTime* f);
unsigned fw_free_time_clipped_hits(const FwFreeTime* f);

// The groove's random numbers (also for the tests): hash in [-1, 1) of the
// seed, the lane, the hit and which number (0 jitter, 1 velocity, 2 ghost
// chance, 3 ghost side); DRIFT's wander at t samples after reset, in [-1, 1].
float fw_free_time_rand(uint32_t seed, int lane, uint32_t hit, int which);
float fw_free_time_drift(uint32_t seed, int lane, int64_t t, float sample_rate);
// The seed the groove uses now (module seed mixed with data word 0).
uint32_t fw_free_time_seed(const FwFreeTime* f);

#endif
