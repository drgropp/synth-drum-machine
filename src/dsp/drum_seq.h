#ifndef FW_DRUM_SEQ_H
#define FW_DRUM_SEQ_H
// DRUM SEQ: the drum machine's brain. 6 tracks x 16 steps, 4 patterns (A-D).
//
//   inputs : clock (one step per rising edge: CLOCK.16th), reset (see
//            dsp/seq_transport.h: starts, stops and pattern changes)
//   outputs: per track, trigN (2 ms trigger) and accN (accent CV, set when
//            the track fires: 10 V on an accented step, FW_DSEQ_ACC_NORMAL_V
//            otherwise, held until the track fires again)
//
// Per step: on/off and accent. Per track: length (1-16 steps: each track
// loops on its own, so tracks of different lengths drift against each other
// and meet again), mute, and probability (0-100%, rolled per hit with a
// seeded random generator). SWING (50% = straight .. 75%) delays every
// second step by (SWING - 50%) x 2 step periods, measured from the clock.
//
// Data words (dsp/module.h):
//   pattern p, track k at p * 6 + k (24 words): bit i = step i on,
//       bit 16 + i = step i accented
//   track k settings at 24 + k (6 words): bits 0-3 length - 1, bit 4 muted,
//       bits 8-14 probability %. Shared by all patterns (a mute stays muted
//       when the pattern changes).
//   micro-timing (milestone 9) at 30 + (p * 6 + k) * 4 + i / 4 (96 words):
//       byte i % 4 is step i's nudge (dsp/seq_transport.h: signed, 1/256 of
//       a step), added to the swing. All 0 (every older patch): it plays
//       exactly as before.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/rng.h"
#include "dsp/seq_transport.h"

#define FW_DSEQ_TRACKS 6
#define FW_DSEQ_ACC_NORMAL_V 6.5f
#define FW_DSEQ_SETTINGS (FW_SEQ_PATTERNS * FW_DSEQ_TRACKS) // first settings word
#define FW_DSEQ_NUDGES (FW_DSEQ_SETTINGS + FW_DSEQ_TRACKS)  // first micro-timing word
#define FW_DSEQ_WORDS (FW_DSEQ_NUDGES + FW_SEQ_PATTERNS * FW_DSEQ_TRACKS * FW_SEQ_STEPS / 4)

static inline int fw_dseq_nudge_index(int pattern, int track, int step) {
    return FW_DSEQ_NUDGES + (pattern * FW_DSEQ_TRACKS + track) * (FW_SEQ_STEPS / 4) + step / 4;
}
static inline int fw_dseq_nudge_of(uint32_t w, int step) { return (int)(int8_t)(uint8_t)(w >> (8 * (step % 4))); }
static inline uint32_t fw_dseq_nudge_put(uint32_t w, int step, int u) {
    const int sh = 8 * (step % 4);
    return (w & ~(0xFFu << sh)) | (uint32_t)(uint8_t)(int8_t)fw_seq_nudge_clamp(u) << sh;
}

static inline int fw_dseq_len(uint32_t settings) { return (int)(settings & 15u) + 1; }
static inline int fw_dseq_muted(uint32_t settings) { return (int)((settings >> 4) & 1u); }
static inline int fw_dseq_prob(uint32_t settings) { return (int)((settings >> 8) & 0x7Fu); }
static inline uint32_t fw_dseq_settings(int len, int muted, int prob) {
    len = len < 1 ? 1 : len > 16 ? 16 : len;
    prob = prob < 0 ? 0 : prob > 100 ? 100 : prob;
    return (uint32_t)(len - 1) | (uint32_t)(muted != 0) << 4 | (uint32_t)prob << 8;
}

enum { FW_DSEQ_IN_CLOCK, FW_DSEQ_IN_RESET, FW_DSEQ_NUM_IN };
#define FW_DSEQ_OUT_TRIG(k) (2 * (k))
#define FW_DSEQ_OUT_ACC(k) (2 * (k) + 1)
#define FW_DSEQ_NUM_OUT (2 * FW_DSEQ_TRACKS)
enum { FW_DSEQ_P_SWING, FW_DSEQ_P_PATTERN, FW_DSEQ_NUM_PARAMS };

typedef struct {
    FwModule m;
    atomic_uint data[FW_DSEQ_WORDS];
    FwSeqTransport tr;
    FwRng rng;
    uint32_t seed;
    int64_t steps;                  // steps since restart (per-track positions = steps mod length)
    // Per track, the step waiting to fire (swing, a late nudge): when, which.
    int64_t due[FW_DSEQ_TRACKS];    // sample, -1 = none
    int64_t due_steps[FW_DSEQ_TRACKS];
    int due_pos[FW_DSEQ_TRACKS], due_pattern[FW_DSEQ_TRACKS], due_roll[FW_DSEQ_TRACKS];
    // Probability rolls, one per track per step, rolled a step ahead (so an
    // early step has its roll; the rolls each step gets are as they always were).
    int next_roll[FW_DSEQ_TRACKS];
    // Early steps: when the next step fires early (-1 = not early), and the
    // step that did (so its clock edge doesn't play it again).
    int64_t early_at[FW_DSEQ_TRACKS];
    int64_t early_steps[FW_DSEQ_TRACKS]; // -1 = none
    int early_pos[FW_DSEQ_TRACKS], early_pattern[FW_DSEQ_TRACKS];
    int64_t next_steps; // the step expected at the next edge (early_at's)
    int next_pattern;
    int want;           // the PATTERN knob, this block
    int trig_left[FW_DSEQ_TRACKS];
    float acc_v[FW_DSEQ_TRACKS];
    atomic_int ui_pos[FW_DSEQ_TRACKS]; // for the panel: each track's step, -1 = none yet
    atomic_int ui_pattern;
    atomic_uint ui_hits[FW_DSEQ_TRACKS];
    // Live record (midi/pads.h, rack/pads.h): where the sequence is, and
    // steps recorded just before they play, to skip once (no double hit).
    atomic_llong ui_steps;    // `steps` of the last step event (-1 = none)
    atomic_llong ui_bar_step; // the transport's bar_step at that event
    atomic_llong ui_fired;    // `steps` of the last step that fired
    atomic_llong skip_at[FW_DSEQ_TRACKS]; // track k doesn't fire when `steps` equals this, once (-1 = none)
    atomic_llong ui_live_bar;  // bar_step at the end of the last block (-1 = not running)
    atomic_uint ui_live_frac;  // float bits: how far into that step (-1 = not running)
} FwDrumSeq;

extern const FwModuleClass fw_drum_seq_class;

void fw_drum_seq_init(FwDrumSeq* d, const char* label, float sample_rate, uint32_t seed);

// Any thread: the step track k is on (-1 before the first), the pattern playing.
int fw_drum_seq_pos(const FwDrumSeq* d, int track);
int fw_drum_seq_pattern(const FwDrumSeq* d);
unsigned fw_drum_seq_hits(const FwDrumSeq* d, int track); // hits fired so far (panel lights)

// Live record. Any thread: the sequence's step count (`steps`, which per-track
// positions are taken from: steps mod length) and the transport's bar step
// (clock edges since reset) at the last step, and the last step that fired.
// A recorder clocked from the same CLOCK maps its bar steps to sequence steps
// with steps - bar_step. 0 before the first step.
int fw_drum_seq_position(const FwDrumSeq* d, int64_t* steps, int64_t* bar_step, int64_t* fired);
// Any thread: where the sequence is now (end of the last block): bar step and
// how far into it (0..1). 0 if it isn't running (no clock, stopped).
int fw_drum_seq_live(const FwDrumSeq* d, int64_t* bar_step, float* frac);
// UI thread: track k skips the step whose count is `steps`, once (a hit just
// recorded there was already heard live). Ignored once that step is past.
void fw_drum_seq_skip_once(FwDrumSeq* d, int track, int64_t steps);

// UI thread: a step's nudge (micro-timing units), from the data words.
int fw_drum_seq_nudge(const FwModule* m, int pattern, int track, int step);

#endif
