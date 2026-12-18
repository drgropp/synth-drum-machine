#include "midi/midi_trig.h"

#include "dsp/dsp_math.h"
#include "midi/midi.h"

#define TRIG_MS 2.0f

static const FwPortDesc k_in[FW_MTRIG_NUM_IN] = {
    {"trig", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 10.0f, 0}, // unpatched thru accent: full
};
static const FwPortDesc k_out[FW_MTRIG_NUM_OUT] = {
    {"trig", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 0.0f, 0},
};
static const FwParamDesc k_params[FW_MTRIG_NUM_PARAMS] = {
    {"NOTE", "", 0.0f, 127.0f, 36.0f, FW_CURVE_STEP, 0.0f},
    {"CHANNEL", "ch", 0.0f, 16.0f, 10.0f, FW_CURVE_STEP, 0.0f}, // 0 = omni
};

static void trig_reset(FwModule* m) {
    FwMidiTrig* t = (FwMidiTrig*)m;
    t->pulse = 0;
    t->gap = 0;
    t->accent = 0.0f;
    t->last_out = 0.0f;
}

int fw_midi_trig_midi(FwModule* m, const FwMidiMsg* msg) {
    FwMidiTrig* t = (FwMidiTrig*)m;
    const FwMidiEvent e = fw_midi_decode(*msg);
    if (e.type != FW_MIDI_EV_NOTE_ON && e.type != FW_MIDI_EV_NOTE_OFF) return 0;
    const int ch = (int)fw_param_target_value(&m->params[FW_MTRIG_P_CHANNEL]);
    const int note = (int)fw_param_target_value(&m->params[FW_MTRIG_P_NOTE]);
    if ((ch != 0 && ch != e.channel) || e.a != note) return 0;
    if (e.type == FW_MIDI_EV_NOTE_ON) {
        t->gap = t->last_out > FW_GATE_ON_THRESH; // output high: make an edge
        t->pulse = (int)(TRIG_MS * 0.001f * m->sample_rate);
        t->accent = (float)e.b / 127.0f * 10.0f;
    }
    return 1;
}

static void trig_process(FwModule* m, int n) {
    FwMidiTrig* t = (FwMidiTrig*)m;
    fw_param_advance(&m->params[FW_MTRIG_P_NOTE], n);
    fw_param_advance(&m->params[FW_MTRIG_P_CHANNEL], n);
    const float* in_trig = m->in[FW_MTRIG_IN_TRIG];
    const float* in_acc = m->in[FW_MTRIG_IN_ACCENT];
    float* o_trig = m->out[FW_MTRIG_OUT_TRIG];
    float* o_acc = m->out[FW_MTRIG_OUT_ACCENT];
    unsigned edges = 0;
    for (int s = 0; s < n; ++s) {
        if (t->gap) {
            t->gap = 0;
            o_trig[s] = 0.0f;
            o_acc[s] = t->accent;
        } else if (t->pulse > 0) {
            --t->pulse;
            o_trig[s] = FW_GATE_HIGH_V;
            o_acc[s] = t->accent;
        } else {
            o_trig[s] = in_trig[s];
            o_acc[s] = in_acc[s];
        }
        edges += o_trig[s] > FW_GATE_ON_THRESH && t->last_out <= FW_GATE_ON_THRESH;
        t->last_out = o_trig[s];
    }
    if (edges) atomic_fetch_add_explicit(&t->hits, edges, memory_order_relaxed);
}

unsigned fw_midi_trig_hits(const FwMidiTrig* t) {
    return atomic_load_explicit(&((FwMidiTrig*)t)->hits, memory_order_relaxed);
}

const FwModuleClass fw_midi_trig_class = {
    "MIDI-TRIG", FW_MTRIG_NUM_IN, FW_MTRIG_NUM_OUT, FW_MTRIG_NUM_PARAMS, k_in, k_out, k_params,
    trig_reset, trig_process, fw_midi_trig_midi, FW_MODF_MIDI_CLAIMS_NOTES, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_midi_trig_init(FwMidiTrig* t, const char* label, float sample_rate) {
    fw_module_init(&t->m, &fw_midi_trig_class, label, sample_rate);
}
