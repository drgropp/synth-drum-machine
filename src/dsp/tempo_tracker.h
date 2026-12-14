#ifndef FW_TEMPO_TRACKER_H
#define FW_TEMPO_TRACKER_H
// Tempo tracker: estimates the period of a jittery stream of clock ticks
// (e.g. MIDI clock, 24 per quarter note) by a least-squares line fit over
// the last FW_TEMPO_WINDOW ticks. A straight-line fit averages out timing
// jitter far better than measuring single intervals: with +/-2 ms of jitter
// at 120 BPM the estimate stays within a few hundredths of a BPM.
//
// A gap of more than 4 periods (clock stopped / dropped) restarts the fit.
// Times can be in any unit (the clock module uses samples).

#define FW_TEMPO_WINDOW 48 // ticks: two beats of MIDI clock

typedef struct {
    double t[FW_TEMPO_WINDOW]; // ring of tick times
    int head;                  // next write slot
    int count;                 // valid ticks, <= FW_TEMPO_WINDOW
    double period;             // current estimate, 0 = unknown
} FwTempoTracker;

void fw_tempo_reset(FwTempoTracker* t);
void fw_tempo_tick(FwTempoTracker* t, double time);
// Ticks apart, in the time unit of tick(). 0 until two ticks have arrived.
double fw_tempo_period(const FwTempoTracker* t);

#endif
