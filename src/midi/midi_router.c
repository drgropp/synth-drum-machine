#include "midi/midi_router.h"

void fw_midi_router_init(FwMidiRouter* r) {
    fw_learn_init(&r->learn);
    fw_ring_init(&r->monitor, r->monitor_storage, FW_MIDI_MONITOR_CAP, sizeof(FwMidiMonitorItem));
    atomic_init(&r->clock_ticks, 0u);
}

static FwModule* find(const FwRouteTarget* mods, int n, int id) {
    for (int i = 0; i < n; ++i)
        if (mods[i].id == id) return mods[i].m;
    return NULL;
}

void fw_midi_route(FwMidiRouter* r, const FwRouteTarget* mods, int n, FwMidiMsg msg, int source) {
    const FwMidiEvent e = fw_midi_decode(msg);
    if (e.type == FW_MIDI_EV_CLOCK) {
        atomic_fetch_add_explicit(&r->clock_ticks, 1u, memory_order_relaxed);
    } else {
        const FwMidiMonitorItem item = {msg, source};
        fw_ring_write(&r->monitor, &item, 1);
    }

    if (e.type == FW_MIDI_EV_CC) {
        const int learning = fw_learn_armed(&r->learn, NULL);
        FwLearnTarget t[16];
        const int k = fw_learn_cc(&r->learn, e.channel, e.a, t, 16);
        for (int i = 0; i < k; ++i) {
            FwModule* m = find(mods, n, t[i].id);
            if (m && t[i].param < m->cls->n_params) fw_param_set_norm(&m->params[t[i].param], (float)e.b / 127.0f);
        }
        if (learning || k > 0) return; // the learned knob owns this controller
    }

    const int is_note = e.type == FW_MIDI_EV_NOTE_ON || e.type == FW_MIDI_EV_NOTE_OFF;
    int claimed = 0;
    if (is_note)
        for (int i = 0; i < n; ++i)
            if (mods[i].m->cls->midi && (mods[i].m->cls->flags & FW_MODF_MIDI_CLAIMS_NOTES))
                claimed |= mods[i].m->cls->midi(mods[i].m, &msg);
    if (claimed) return;
    for (int i = 0; i < n; ++i)
        if (mods[i].m->cls->midi && !(is_note && (mods[i].m->cls->flags & FW_MODF_MIDI_CLAIMS_NOTES)))
            mods[i].m->cls->midi(mods[i].m, &msg);
}

int fw_midi_monitor_read(FwMidiRouter* r, FwMidiMonitorItem* item) { return fw_ring_read(&r->monitor, item, 1) == 1; }
