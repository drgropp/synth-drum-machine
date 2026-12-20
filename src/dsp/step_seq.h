#ifndef FW_STEP_SEQ_H
#define FW_STEP_SEQ_H
// STEP SEQ: a 16-step melody sequencer with 4 patterns (A-D).
//
//   inputs : clock (one step per rising edge: CLOCK.16th), reset (see
//            dsp/seq_transport.h: starts, stops and pattern changes)
//   outputs: pitch (1 V/oct, step pitch in semitones / 12, 0 V = C4),
//            gate (10 V for GATE of the step; ratchets split the step),
//            accent (10 V for the whole of an accented step, else 0 V),
//            trig (2 ms at the start of every note, ratchets included)
//
// Per step: pitch (-24..+24 semitones), gate on/off, accent, slide,
// ratchet (1-4 notes in the step), probability (0-100%, rolled with a
// seeded random generator, so a patch plays the same every time it starts).
// SLIDE on a step holds its gate into the next step, whose pitch glides
// there over SLIDE seconds (linear in volts) without a new trigger: legato.
// LENGTH (1-16) and DIRECTION (forward, reverse, ping-pong, random) shape
// the order; PATTERN picks A-D, switching at the next bar.
//
// Data words (dsp/module.h): FW_SEQ_PATTERNS * FW_SEQ_STEPS words, pattern
// p step i at p * 16 + i; each word is a step (FW_STEP_* below).

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/tuning.h"
#include "dsp/rng.h"
#include "dsp/seq_transport.h"

// Step word: bits 0-6 pitch + 64, 7 gate, 8 accent, 9 slide, 10-11 ratchet - 1, 12-18 probability %,
// 19-26 nudge (milestone 9: micro-timing, signed, 1/256 of a step; dsp/seq_transport.h).
#define FW_STEP_PITCH_MIN (-24)
#define FW_STEP_PITCH_MAX 24
static inline int fw_step_pitch(uint32_t w) { return (int)(w & 0x7Fu) - 64; }
static inline int fw_step_gate(uint32_t w) { return (int)((w >> 7) & 1u); }
static inline int fw_step_accent(uint32_t w) { return (int)((w >> 8) & 1u); }
static inline int fw_step_slide(uint32_t w) { return (int)((w >> 9) & 1u); }
static inline int fw_step_ratchet(uint32_t w) { return (int)((w >> 10) & 3u) + 1; }
static inline int fw_step_prob(uint32_t w) { return (int)((w >> 12) & 0x7Fu); }
static inline uint32_t fw_step_make(int pitch, int gate, int accent, int slide, int ratchet, int prob) {
    pitch = pitch < FW_STEP_PITCH_MIN ? FW_STEP_PITCH_MIN : pitch > FW_STEP_PITCH_MAX ? FW_STEP_PITCH_MAX : pitch;
    ratchet = ratchet < 1 ? 1 : ratchet > 4 ? 4 : ratchet;
    prob = prob < 0 ? 0 : prob > 100 ? 100 : prob;
    return (uint32_t)(pitch + 64) | (uint32_t)(gate != 0) << 7 | (uint32_t)(accent != 0) << 8 |
           (uint32_t)(slide != 0) << 9 | (uint32_t)(ratchet - 1) << 10 | (uint32_t)prob << 12;
}
#define FW_STEP_DEFAULT fw_step_make(0, 1, 0, 0, 1, 100)
#define FW_STEP_NUDGE_MASK (0xFFu << 19)
static inline int fw_step_nudge(uint32_t w) { return (int)(int8_t)(uint8_t)(w >> 19); }
static inline uint32_t fw_step_with_nudge(uint32_t w, int u) {
    return (w & ~FW_STEP_NUDGE_MASK) | (uint32_t)(uint8_t)(int8_t)fw_seq_nudge_clamp(u) << 19;
}

// tuning (milestone 8): a step's pitch (semitones from C4) is that key's
// pitch in the tuning: the global one, or a TUNING module patched in.
enum { FW_SSEQ_IN_CLOCK, FW_SSEQ_IN_RESET, FW_SSEQ_IN_TUNING, FW_SSEQ_NUM_IN };
enum { FW_SSEQ_OUT_PITCH, FW_SSEQ_OUT_GATE, FW_SSEQ_OUT_ACCENT, FW_SSEQ_OUT_TRIG, FW_SSEQ_NUM_OUT };
enum { FW_SSEQ_P_LENGTH, FW_SSEQ_P_DIRECTION, FW_SSEQ_P_GATE, FW_SSEQ_P_SLIDE, FW_SSEQ_P_PATTERN, FW_SSEQ_NUM_PARAMS };
enum { FW_DIR_FORWARD, FW_DIR_REVERSE, FW_DIR_PINGPONG, FW_DIR_RANDOM };
#define FW_SSEQ_WORDS (FW_SEQ_PATTERNS * FW_SEQ_STEPS)

typedef struct {
    FwModule m;
    atomic_uint data[FW_SSEQ_WORDS];
    FwSeqTransport tr;
    FwRng rng;
    uint32_t seed;
    int pos;            // current step, -1 = before the first
    int pp_dir;         // ping-pong: +1 / -1
    int64_t step_start; // sample the current step began
    int64_t step_len;   // its period
    uint32_t cur;       // its word
    int playing;        // the step won its probability roll and has a gate
    int ratchets, ratchet_done;
    int64_t gate_off;   // sample the gate goes low, -1 = held (slide) or already low
    int gate, trig_left;
    float accent_v;
    float pitch_v, glide_from, glide_to;
    const FwTuning* tun; // this process()'s tuning (valid only during it)
    int64_t glide_start, glide_len; // glide_len 0 = no glide
    int prev_slide;     // the previous played step had SLIDE: this one is tied to it
    // Micro-timing: a late step's start waits (pending_at); an early one
    // starts before its clock edge (early_at), which then doesn't start it again.
    int64_t pending_at; // -1 = none
    int pending_restart;
    int64_t early_at;   // -1 = none planned
    int early_done, early_restart, early_pattern;
    int want;           // the PATTERN knob, this block
    atomic_int ui_step, ui_pattern; // for the panel
} FwStepSeq;

extern const FwModuleClass fw_step_seq_class;

void fw_step_seq_init(FwStepSeq* q, const char* label, float sample_rate, uint32_t seed);

// Any thread: the step and pattern playing (-1 before the first step).
int fw_step_seq_current(const FwStepSeq* q, int* pattern);

#endif
