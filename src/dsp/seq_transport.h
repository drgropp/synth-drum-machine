#ifndef FW_SEQ_TRANSPORT_H
#define FW_SEQ_TRANSPORT_H
// Transport shared by the sequencers (STEP SEQ, DRUM SEQ): clock and reset
// edges, the step period, bar counting and pattern changes.
//
// Every rising edge of `clock` is one step (patch CLOCK.16th for 16th
// notes). A rising edge of `reset` arms the transport: the next clock edge -
// on the same sample when both come from CLOCK, which fires reset with its
// first beat - is step 0 of a new bar. Before any reset, the first clock edge
// is step 0 too. A bar is FW_SEQ_BAR steps counted from step 0, whatever the
// patterns' lengths; a pattern chosen while playing starts at the next bar,
// so changes land on the downbeat. When the clock stops, so do the steps;
// when CLOCK starts again it sends a reset, so the pattern restarts from its
// first step; a MIDI Continue sends no reset, so it carries on.

#include <stdint.h>

#define FW_SEQ_BAR 16
#define FW_SEQ_PATTERNS 4
#define FW_SEQ_STEPS 16
#define FW_SEQ_DEFAULT_PERIOD_S 0.125 // step length assumed before two clock edges (16ths at 120 BPM)

// Micro-timing (milestone 9): a step's nudge, a signed byte in 1/256 of a
// step (-128 = half a step early .. +127 = almost half a step late). A late
// step waits; an early one plays where the next clock edge is due (the last
// edge + the step period), so it needs a steady clock: the first step after
// a start, or a step a reset or tempo change cuts short, plays on its edge.
#define FW_SEQ_NUDGE_ONE 256 // nudge units per step
#define FW_SEQ_NUDGE_MIN (-128)
#define FW_SEQ_NUDGE_MAX 127
static inline int fw_seq_nudge_clamp(int u) { return u < FW_SEQ_NUDGE_MIN ? FW_SEQ_NUDGE_MIN : u > FW_SEQ_NUDGE_MAX ? FW_SEQ_NUDGE_MAX : u; }
// Nudge units -> samples, for a step period.
static inline int64_t fw_seq_nudge_samples(int u, int64_t period) {
    const int64_t x = (int64_t)u * period;
    return x >= 0 ? (x + FW_SEQ_NUDGE_ONE / 2) / FW_SEQ_NUDGE_ONE : -((-x + FW_SEQ_NUDGE_ONE / 2) / FW_SEQ_NUDGE_ONE);
}

typedef struct {
    int clock_high, reset_high;
    int armed;          // the next clock edge is step 0
    int64_t now;        // samples processed
    int64_t last_edge;  // sample of the last clock edge, -1 = none
    int64_t period;     // samples between the last two clock edges, 0 = unknown
    int64_t bar_step;   // steps since step 0 (0, 1, 2, ...), -1 = none yet
    int pattern;        // playing pattern, 0..FW_SEQ_PATTERNS-1
} FwSeqTransport;

typedef struct {
    int step;      // 1 if a step starts at this sample
    int restart;   // with step: step 0 after a reset, or a new pattern started (sequences restart)
    int new_bar;   // with step: the first step of a bar
} FwSeqEvent;

void fw_seq_transport_reset(FwSeqTransport* t);

// One sample (absolute sample t->now + s): the clock and reset voltages and
// the pattern the PATTERN knob asks for. Pattern changes apply at a bar start.
FwSeqEvent fw_seq_transport_sample(FwSeqTransport* t, int s, float clock_v, float reset_v, int want_pattern);

// The step period in samples (measured, or the default before that).
int64_t fw_seq_period(const FwSeqTransport* t, float sample_rate);

// Whether the clock has stopped: no edge for two step periods.
int fw_seq_stopped(const FwSeqTransport* t, int64_t sample, float sample_rate);

#endif
