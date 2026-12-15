#ifndef FW_CLOCK_H
#define FW_CLOCK_H
// CLOCK: the patch's transport (replaces milestone 2's temporary test clock).
//
// Outputs:
//   clock  - 2 ms trigger on every quarter note
//   reset  - 2 ms trigger when the transport starts (on its first beat)
//   run    - 10 V while running
//   accent - 10 V on the bar's downbeat, 7.5 V on the other beats
//   16th   - 2 ms trigger on every sixteenth note (4 per beat, the first on
//            the beat, on the same sample as `clock`): the step clock for the
//            sequencers
//
// Internal: RUN off -> on starts on a downbeat immediately, BPM sets tempo.
//
// MIDI SYNC on (default): MIDI clock (24 ticks per quarter note) and Start /
// Stop / Continue take over, through cls->midi on the audio thread at the
// exact sample they are due. The tempo comes from a tempo tracker (a line
// fit over two beats of ticks), and the beat phase locks gently to the tick
// count, so beats land on every 24th tick without copying its jitter. While
// external clock is in charge the RUN switch and BPM knob are ignored. Beats
// stop 3 tick periods after the last tick; with no tick for 0.5 s (or MIDI
// SYNC off) the clock falls back to internal.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/module.h"
#include "dsp/tempo_tracker.h"

#define FW_CLOCK_ACCENT_DOWNBEAT 10.0f
#define FW_CLOCK_ACCENT_BEAT 7.5f
#define FW_CLOCK_PPQN 24
#define FW_CLOCK_EXT_TIMEOUT_S 0.5

struct FwMidiMsg;

enum { FW_CLOCK_NUM_IN = 0 };
enum { FW_CLOCK_OUT_CLOCK, FW_CLOCK_OUT_RESET, FW_CLOCK_OUT_RUN, FW_CLOCK_OUT_ACCENT, FW_CLOCK_OUT_16TH, FW_CLOCK_NUM_OUT };
enum { FW_CLOCK_P_RUN, FW_CLOCK_P_BPM, FW_CLOCK_P_SYNC, FW_CLOCK_NUM_PARAMS };

enum { FW_CLOCK_EXT_OFF = 0, FW_CLOCK_EXT_STOPPED = 1, FW_CLOCK_EXT_RUNNING = 2 };

typedef struct {
    FwModule m;
    int running;         // internal transport state
    double phase;        // internal: beats, [0, 1) (for display; timing runs on acc16)
    int64_t acc16;       // internal: BPM * 4 per sample; a 16th every 60 * sample rate (exact, no drift)
    int beat;            // 0..3 within the bar
    int sub;             // internal: sixteenth within the beat, 0..3
    int trig_remaining;  // samples of clock pulse left
    int trig16_remaining; // samples of 16th pulse left
    int reset_remaining; // samples of reset pulse left
    float accent;
    int64_t now;         // samples processed so far

    // External clock.
    int ext_active, ext_running, ext_armed;
    int64_t ext_last;    // sample of the last tick (or start)
    int64_t ext_ticks;   // ticks since the downbeat
    double ext_pos;      // beats since the downbeat (phase-locked)
    int64_t ext_fired;   // last beat fired
    int64_t ext_fired16; // last sixteenth fired
    FwTempoTracker tempo;

    // For the UI.
    atomic_int ext_state;     // FW_CLOCK_EXT_*
    atomic_uint ext_bpm_bits; // float bits
    atomic_uint beats;        // beats fired (UI light)
} FwClock;

extern const FwModuleClass fw_clock_class;

void fw_clock_init(FwClock* c, const char* label, float sample_rate);

// --- audio thread (between blocks, at the event's sample) ---
int fw_clock_midi(FwModule* m, const struct FwMidiMsg* msg); // cls->midi
void fw_clock_ext_tick(FwClock* c);
void fw_clock_ext_start(FwClock* c);    // next tick is the downbeat
void fw_clock_ext_stop(FwClock* c);
void fw_clock_ext_continue(FwClock* c); // resume where it stopped
void fw_clock_ext_release(FwClock* c);  // back to internal now

// --- any thread ---
int fw_clock_ext_state(const FwClock* c);
float fw_clock_ext_bpm(const FwClock* c); // 0 if unknown
unsigned fw_clock_beats(const FwClock* c); // any thread: beats fired so far

#endif
