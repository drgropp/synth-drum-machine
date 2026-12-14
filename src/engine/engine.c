#include "engine/engine.h"

void fw_engine_init(FwEngine* e, int sample_rate) {
    fw_patch_init(&e->patch, (float)sample_rate);
    fw_recorder_init(&e->rec, sample_rate);
    fw_midi_inbox_init(&e->inbox, (double)sample_rate);
    fw_midi_router_init(&e->router);
    e->now = NULL;
}

int fw_engine_send_at(FwEngine* e, int source, double time, FwMidiMsg msg) {
    return fw_midi_inbox_push(&e->inbox, source, time, msg);
}

int fw_engine_send(FwEngine* e, int source, FwMidiMsg msg) {
    return fw_midi_inbox_push(&e->inbox, source, e->now ? e->now() : 0.0, msg);
}

void fw_engine_render(void* engine, float* interleaved, int frames) {
    FwEngine* e = (FwEngine*)engine;
    FwPatch* p = &e->patch;
    const double now = e->now ? e->now() : -1.0;

    // Clock source switched to internal while external clock was in charge.
    if (atomic_load_explicit(&e->router.cfg.clock_source, memory_order_relaxed) == FW_CLOCK_SRC_INTERNAL &&
        fw_tempclock_ext_state(&p->clock) != FW_CLOCK_EXT_OFF)
        fw_tempclock_ext_release(&p->clock);

    FwMidiPlaced ev[FW_ENGINE_MAX_EVENTS];
    const int n_ev = fw_midi_inbox_collect(&e->inbox, now, frames, ev, FW_ENGINE_MAX_EVENTS);

    // Render up to each event's sample, apply it, carry on.
    int pos = 0, i = 0;
    while (pos < frames) {
        while (i < n_ev && ev[i].offset <= pos) {
            fw_midi_route(&e->router, p, ev[i].msg, ev[i].source);
            ++i;
        }
        const int end = i < n_ev ? ev[i].offset : frames;
        fw_patch_render(p, interleaved + 2 * pos, end - pos);
        pos = end;
    }
    fw_recorder_push(&e->rec, interleaved, frames);
}
