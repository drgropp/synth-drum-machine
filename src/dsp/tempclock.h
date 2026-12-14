#ifndef FW_TEMPCLOCK_H
#define FW_TEMPCLOCK_H
// TEMPORARY test clock (milestones 2-4; replaced by the real clock and step
// sequencer in milestone 5). Four-on-the-floor: a 2 ms trigger on every
// quarter note, plus an accent CV that is 10 V on the bar's downbeat and
// 7.5 V on the other beats.
//
// Internal: RUN off -> on starts on a downbeat immediately, BPM sets tempo.
//
// External MIDI clock (milestone 3): the router feeds ticks (24 per quarter
// note) and start / stop / continue, on the audio thread at the exact
// sample they are due. The tempo comes from a tempo tracker (a line fit
// over two beats of ticks), and the beat phase locks gently to the tick
// count, so beats land on every 24th tick without copying its jitter.
// While external clock is active the RUN switch and BPM knob are ignored.
// Beats stop 3 tick periods after the last tick; with no tick for 0.5 s the
// clock falls back to internal.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/tempo_tracker.h"

#define FW_CLOCK_ACCENT_DOWNBEAT 10.0f
#define FW_CLOCK_ACCENT_BEAT 7.5f
#define FW_CLOCK_PPQN 24
#define FW_CLOCK_EXT_TIMEOUT_S 0.5

enum { FW_CLOCK_NUM_IN = 0 };
enum { FW_CLOCK_OUT_TRIG, FW_CLOCK_OUT_ACCENT, FW_CLOCK_NUM_OUT };
enum { FW_CLOCK_P_RUN, FW_CLOCK_P_BPM, FW_CLOCK_NUM_PARAMS };

enum { FW_CLOCK_EXT_OFF = 0, FW_CLOCK_EXT_STOPPED = 1, FW_CLOCK_EXT_RUNNING = 2 };

typedef struct {
    FwModule m;
    int running;         // internal transport state
    double phase;        // internal: beats, [0, 1)
    int beat;            // 0..3 within the bar
    int trig_remaining;  // samples of trigger pulse left
    float accent;
    int64_t now;         // samples processed so far

    // External clock.
    int ext_active, ext_running, ext_armed;
    int64_t ext_last;    // sample of the last tick (or start)
    int64_t ext_ticks;   // ticks since the downbeat
    double ext_pos;      // beats since the downbeat (phase-locked)
    int64_t ext_fired;   // last beat fired
    FwTempoTracker tempo;

    // For the UI.
    atomic_int ext_state;     // FW_CLOCK_EXT_*
    atomic_uint ext_bpm_bits; // float bits
} FwTempClock;

extern const FwModuleClass fw_tempclock_class;

void fw_tempclock_init(FwTempClock* c, const char* label, float sample_rate);

// --- audio thread (between blocks, at the event's sample) ---
void fw_tempclock_ext_tick(FwTempClock* c);
void fw_tempclock_ext_start(FwTempClock* c);    // next tick is the downbeat
void fw_tempclock_ext_stop(FwTempClock* c);
void fw_tempclock_ext_continue(FwTempClock* c); // resume where it stopped
void fw_tempclock_ext_release(FwTempClock* c);  // back to internal now

// --- any thread ---
int fw_tempclock_ext_state(const FwTempClock* c);
float fw_tempclock_ext_bpm(const FwTempClock* c); // 0 if unknown

#endif
