#include "dsp/tempo_tracker.h"

void fw_tempo_reset(FwTempoTracker* t) {
    t->head = 0;
    t->count = 0;
    t->period = 0.0;
}

void fw_tempo_tick(FwTempoTracker* t, double time) {
    if (t->count > 0) {
        const double last = t->t[(t->head + FW_TEMPO_WINDOW - 1) % FW_TEMPO_WINDOW];
        if (t->period > 0.0 && time - last > 4.0 * t->period) fw_tempo_reset(t); // dropout
    }
    t->t[t->head] = time;
    t->head = (t->head + 1) % FW_TEMPO_WINDOW;
    if (t->count < FW_TEMPO_WINDOW) ++t->count;
    if (t->count < 2) return;

    // Fit time = a + period * i over the window (i = 0 oldest).
    const int n = t->count;
    const int first = (t->head + FW_TEMPO_WINDOW - n) % FW_TEMPO_WINDOW;
    const double t0 = t->t[first];
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (int i = 0; i < n; ++i) {
        const double y = t->t[(first + i) % FW_TEMPO_WINDOW] - t0;
        sx += i;
        sy += y;
        sxx += (double)i * i;
        sxy += i * y;
    }
    const double den = n * sxx - sx * sx;
    const double slope = (n * sxy - sx * sy) / den;
    if (slope > 0.0) t->period = slope;
}

double fw_tempo_period(const FwTempoTracker* t) { return t->period; }
