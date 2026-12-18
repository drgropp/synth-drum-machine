#include "midi/midi_router.h"

#include "midi/midi_cv.h"

void fw_midi_router_init(FwMidiRouter* r) {
    fw_learn_init(&r->learn);
    fw_ring_init(&r->monitor, r->monitor_storage, FW_MIDI_MONITOR_CAP, sizeof(FwMidiMonitorItem));
    atomic_init(&r->clock_ticks, 0u);
    atomic_init(&r->play, &fw_midi_cv_class);
    r->play_seen = &fw_midi_cv_class;
    atomic_init(&r->play_nudge, 0);
    r->play_cc_high[0] = r->play_cc_high[1] = 0;
}

void fw_midi_router_set_play(FwMidiRouter* r, const FwModuleClass* instrument) {
    atomic_store_explicit(&r->play, instrument ? instrument : &fw_midi_cv_class, memory_order_release);
}

const FwModuleClass* fw_midi_router_play(const FwMidiRouter* r) {
    return atomic_load_explicit(&((FwMidiRouter*)r)->play, memory_order_acquire);
}

static int listens_own(const FwModule* m) {
    const FwModuleClass* c = m->cls;
    return c->listen_param >= 0 && c->listen_param < c->n_params && fw_param_target_value(&m->params[c->listen_param]) > 0.5f;
}

int fw_midi_router_hears(const FwMidiRouter* r, const FwModule* m) {
    if (!m->cls->instrument || listens_own(m)) return 1;
    return fw_midi_router_play(r) == m->cls;
}

void fw_midi_router_tick(FwMidiRouter* r, const FwRouteTarget* mods, int n) {
    const FwModuleClass* now = fw_midi_router_play(r);
    if (now == r->play_seen) return;
    for (int i = 0; i < n; ++i) {
        FwModule* m = mods[i].m;
        if (m->cls == r->play_seen && m->cls->release_all && !listens_own(m)) m->cls->release_all(m);
    }
}

void fw_midi_router_tick_end(FwMidiRouter* r) { r->play_seen = fw_midi_router_play(r); }

int fw_midi_router_take_play_nudge(FwMidiRouter* r) { return atomic_exchange_explicit(&r->play_nudge, 0, memory_order_acq_rel); }

static FwModule* find(const FwRouteTarget* mods, int n, int id) {
    for (int i = 0; i < n; ++i)
        if (mods[i].id == id) return mods[i].m;
    return NULL;
}

void fw_midi_route(FwMidiRouter* r, const FwRouteTarget* mods, int n, FwMidiMsg msg, int source) {
    if (msg.status == FW_GAMEPAD_STATUS) { // a game-controller button: only to the modules that take them
        if (msg.len != 3) return;            // (a stray 0xF4 from a MIDI device: not ours)
        for (int i = 0; i < n; ++i)
            if (mods[i].m->cls->midi && (mods[i].m->cls->flags & FW_MODF_GAMEPAD)) mods[i].m->cls->midi(mods[i].m, &msg);
        return;
    }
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
            if (t[i].id == FW_LEARN_ID_PLAY && t[i].param >= 0 && t[i].param < 2) { // a PLAY button: press = going up past 63
                const int high = e.b >= 64;
                if (high && !r->play_cc_high[t[i].param] && !learning) // (the CC that teaches it isn't a press)
                    atomic_fetch_add_explicit(&r->play_nudge, t[i].param == FW_LEARN_PLAY_NEXT ? 1 : -1, memory_order_relaxed);
                r->play_cc_high[t[i].param] = high;
                continue;
            }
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
        if (mods[i].m->cls->midi && !(is_note && (mods[i].m->cls->flags & FW_MODF_MIDI_CLAIMS_NOTES)) &&
            fw_midi_router_hears(r, mods[i].m))
            mods[i].m->cls->midi(mods[i].m, &msg);
}

int fw_midi_monitor_read(FwMidiRouter* r, FwMidiMonitorItem* item) { return fw_ring_read(&r->monitor, item, 1) == 1; }
