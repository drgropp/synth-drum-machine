#include "midi/midi_router.h"

void fw_midi_router_init(FwMidiRouter* r) {
    atomic_init(&r->cfg.synth_channel, 1);
    atomic_init(&r->cfg.kick_channel, 10);
    atomic_init(&r->cfg.kick_note, 36);
    atomic_init(&r->cfg.clock_source, FW_CLOCK_SRC_MIDI);
    fw_learn_init(&r->learn);
    fw_ring_init(&r->monitor, r->monitor_storage, FW_MIDI_MONITOR_CAP, sizeof(FwMidiMonitorItem));
    atomic_init(&r->clock_ticks, 0u);
}

static int on_channel(int setting, int channel) { return setting == FW_MIDI_OMNI || setting == channel; }

static void learned(FwMidiRouter* r, FwPatch* p, int channel, int cc, int value) {
    int slots[16];
    const int n = fw_learn_cc(&r->learn, channel, cc, slots, 16);
    for (int i = 0; i < n; ++i) {
        const int mi = slots[i] / FW_MAX_PARAMS, pi = slots[i] % FW_MAX_PARAMS;
        if (mi >= p->rack.count) continue;
        FwModule* m = p->rack.modules[mi];
        if (pi >= m->cls->n_params) continue;
        fw_param_set_norm(&m->params[pi], (float)value / 127.0f);
    }
}

void fw_midi_route(FwMidiRouter* r, FwPatch* p, FwMidiMsg msg, int source) {
    const FwMidiEvent e = fw_midi_decode(msg);
    const int clock_midi = atomic_load_explicit(&r->cfg.clock_source, memory_order_relaxed) == FW_CLOCK_SRC_MIDI;

    if (e.type == FW_MIDI_EV_CLOCK) {
        atomic_fetch_add_explicit(&r->clock_ticks, 1u, memory_order_relaxed);
        if (clock_midi) fw_tempclock_ext_tick(&p->clock);
        return; // 24 per beat: too many for the monitor
    }
    const FwMidiMonitorItem item = {msg, source};
    fw_ring_write(&r->monitor, &item, 1);

    const int synth = on_channel(atomic_load_explicit(&r->cfg.synth_channel, memory_order_relaxed), e.channel);
    switch (e.type) {
    case FW_MIDI_EV_START:
        if (clock_midi) fw_tempclock_ext_start(&p->clock);
        return;
    case FW_MIDI_EV_STOP:
        if (clock_midi) fw_tempclock_ext_stop(&p->clock);
        return;
    case FW_MIDI_EV_CONTINUE:
        if (clock_midi) fw_tempclock_ext_continue(&p->clock);
        return;
    case FW_MIDI_EV_NOTE_ON:
    case FW_MIDI_EV_NOTE_OFF: {
        const int kick = on_channel(atomic_load_explicit(&r->cfg.kick_channel, memory_order_relaxed), e.channel) &&
                         e.a == atomic_load_explicit(&r->cfg.kick_note, memory_order_relaxed);
        if (kick) { // the kick note never reaches the synth
            if (e.type == FW_MIDI_EV_NOTE_ON) fw_kick_hit(&p->kick, (float)e.b / 127.0f);
            return;
        }
        if (!synth) return;
        if (e.type == FW_MIDI_EV_NOTE_ON)
            fw_keyboard_note_on(&p->kb, e.a, (float)e.b / 127.0f);
        else
            fw_keyboard_note_off(&p->kb, e.a);
        return;
    }
    case FW_MIDI_EV_BEND:
        if (synth) fw_keyboard_bend(&p->kb, e.bend);
        return;
    case FW_MIDI_EV_CC:
        if (synth) {
            if (e.a == 1 && !fw_learn_uses(&r->learn, e.channel, 1) && fw_learn_armed(&r->learn) == FW_LEARN_NONE)
                fw_keyboard_mod(&p->kb, (float)e.b / 127.0f);
            if (e.a == 120 || e.a == 123) fw_keyboard_all_off(&p->kb);
        }
        learned(r, p, e.channel, e.a, e.b);
        return;
    default:
        return;
    }
}

int fw_midi_monitor_read(FwMidiRouter* r, FwMidiMonitorItem* item) { return fw_ring_read(&r->monitor, item, 1) == 1; }
