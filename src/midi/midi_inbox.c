#include "midi/midi_inbox.h"

#include <math.h>

#define START_SMOOTH 0.05   // how fast the block clock follows the callback times
#define START_RESYNC 0.020  // jump instead of gliding when off by more than 20 ms

void fw_midi_inbox_init(FwMidiInbox* in, double sample_rate) {
    for (int s = 0; s < FW_MIDI_NUM_SRC; ++s) {
        fw_ring_init(&in->ring[s], in->storage[s], FW_MIDI_RING_CAP, sizeof(FwMidiTimed));
        in->has_pending[s] = 0;
    }
    in->sample_rate = sample_rate;
    in->block_start = in->block_end = 0.0;
    in->have_start = 0;
}

int fw_midi_inbox_push(FwMidiInbox* in, int source, double time, FwMidiMsg msg) {
    if (source < 0 || source >= FW_MIDI_NUM_SRC) return -1;
    const FwMidiTimed t = {time, msg};
    return fw_ring_write(&in->ring[source], &t, 1) == 1 ? 0 : -1;
}

static int next_event(FwMidiInbox* in, int s, FwMidiTimed* t) {
    if (in->has_pending[s]) {
        *t = in->pending[s];
        in->has_pending[s] = 0;
        return 1;
    }
    return fw_ring_read(&in->ring[s], t, 1) == 1;
}

int fw_midi_inbox_collect(FwMidiInbox* in, double now, int frames, FwMidiPlaced* out, int max) {
    const double sr = in->sample_rate;
    const double period = frames / sr;
    if (now >= 0.0) {
        // This block stands for the period that just ended: [now - period, now).
        const double measured = now - period;
        if (!in->have_start || fabs(measured - in->block_end) > START_RESYNC) {
            in->block_start = measured;
            in->have_start = 1;
        } else {
            in->block_start = in->block_end + START_SMOOTH * (measured - in->block_end);
        }
        in->block_end = in->block_start + period;
    }

    int count = 0;
    for (int s = 0; s < FW_MIDI_NUM_SRC; ++s) {
        FwMidiTimed t;
        while (count < max && next_event(in, s, &t)) {
            int off = 0;
            if (now >= 0.0) {
                const double pos = floor((t.time - in->block_start) * sr);
                if (pos >= frames) { // belongs to a later block: keep it
                    in->pending[s] = t;
                    in->has_pending[s] = 1;
                    break;
                }
                off = pos < 0.0 ? 0 : (int)pos; // late: as soon as possible
            }
            // Insert sorted by offset; equal offsets keep arrival order.
            int i = count++;
            while (i > 0 && out[i - 1].offset > off) {
                out[i] = out[i - 1];
                --i;
            }
            out[i] = (FwMidiPlaced){off, t.msg, s};
        }
    }
    return count;
}
