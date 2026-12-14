#ifndef FW_TEMPCLOCK_H
#define FW_TEMPCLOCK_H
// TEMPORARY test clock (milestone 2 only; replaced by the real clock and
// step sequencer in milestone 5). Four-on-the-floor: a 2 ms trigger on every
// quarter note, plus an accent CV that is 10 V on the bar's downbeat and
// 7.5 V on the other beats.
//
// RUN off -> on starts on a downbeat immediately.

#include "dsp/module.h"

#define FW_CLOCK_ACCENT_DOWNBEAT 10.0f
#define FW_CLOCK_ACCENT_BEAT 7.5f

enum { FW_CLOCK_NUM_IN = 0 };
enum { FW_CLOCK_OUT_TRIG, FW_CLOCK_OUT_ACCENT, FW_CLOCK_NUM_OUT };
enum { FW_CLOCK_P_RUN, FW_CLOCK_P_BPM, FW_CLOCK_NUM_PARAMS };

typedef struct {
    FwModule m;
    int running;
    double phase;        // beats, [0, 1)
    int beat;            // 0..3 within the bar
    int trig_remaining;  // samples of trigger pulse left
    float accent;
} FwTempClock;

extern const FwModuleClass fw_tempclock_class;

void fw_tempclock_init(FwTempClock* c, const char* label, float sample_rate);

#endif
