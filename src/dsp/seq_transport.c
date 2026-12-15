#include "dsp/seq_transport.h"

#include "dsp/dsp_math.h"

void fw_seq_transport_reset(FwSeqTransport* t) {
    t->clock_high = t->reset_high = 0;
    t->armed = 1;
    t->now = 0;
    t->last_edge = -1;
    t->period = 0;
    t->bar_step = -1;
    t->pattern = 0;
}

FwSeqEvent fw_seq_transport_sample(FwSeqTransport* t, int s, float clock_v, float reset_v, int want_pattern) {
    FwSeqEvent ev = {0, 0, 0};
    const int64_t at = t->now + s;
    const int r = fw_gate_read(t->reset_high, reset_v);
    if (r && !t->reset_high) t->armed = 1;
    t->reset_high = r;
    const int c = fw_gate_read(t->clock_high, clock_v);
    if (c && !t->clock_high) {
        if (t->last_edge >= 0) t->period = at - t->last_edge;
        t->last_edge = at;
        ev.step = 1;
        if (t->armed) {
            t->armed = 0;
            t->bar_step = 0;
            ev.restart = 1;
        } else {
            ++t->bar_step;
        }
        ev.new_bar = t->bar_step % FW_SEQ_BAR == 0;
        if (want_pattern < 0) want_pattern = 0;
        if (want_pattern >= FW_SEQ_PATTERNS) want_pattern = FW_SEQ_PATTERNS - 1;
        if ((ev.new_bar || ev.restart) && want_pattern != t->pattern) {
            t->pattern = want_pattern;
            ev.restart = 1;
        }
    }
    t->clock_high = c;
    return ev;
}

int64_t fw_seq_period(const FwSeqTransport* t, float sample_rate) {
    return t->period > 0 ? t->period : (int64_t)(FW_SEQ_DEFAULT_PERIOD_S * sample_rate);
}

int fw_seq_stopped(const FwSeqTransport* t, int64_t sample, float sample_rate) {
    return t->last_edge < 0 || sample - t->last_edge > 2 * fw_seq_period(t, sample_rate);
}
