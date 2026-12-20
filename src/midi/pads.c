#include "midi/pads.h"

#include <math.h>
#include <stddef.h>

#include "dsp/dsp_math.h"
#include "midi/gamepad.h"
#include "midi/midi.h"

static const FwPortDesc k_in[FW_PADS_NUM_IN] = {
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_PADS_NUM_OUT] = {
    {"trig1", FW_PORT_GATE, 0, 0}, {"acc1", FW_PORT_CV, 0, 0}, {"trig2", FW_PORT_GATE, 0, 0}, {"acc2", FW_PORT_CV, 0, 0},
    {"trig3", FW_PORT_GATE, 0, 0}, {"acc3", FW_PORT_CV, 0, 0}, {"trig4", FW_PORT_GATE, 0, 0}, {"acc4", FW_PORT_CV, 0, 0},
    {"trig5", FW_PORT_GATE, 0, 0}, {"acc5", FW_PORT_CV, 0, 0}, {"trig6", FW_PORT_GATE, 0, 0}, {"acc6", FW_PORT_CV, 0, 0},
    {"trig7", FW_PORT_GATE, 0, 0}, {"acc7", FW_PORT_CV, 0, 0}, {"trig8", FW_PORT_GATE, 0, 0}, {"acc8", FW_PORT_CV, 0, 0},
};
static const FwParamDesc k_params[FW_PADS_NUM_PARAMS] = {
    {"CHANNEL", "ch", 0.0f, 16.0f, 10.0f, FW_CURVE_STEP, 0.0f}, // 0 = omni
    {"KEY VEL", "", 1.0f, 127.0f, 100.0f, FW_CURVE_STEP, 0.0f},
    {"REPEAT", "|off|1/8|1/16|1/32|1/8T|1/16T|1/32T", 0.0f, 6.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"RECORD", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"QUANTIZE", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"FREE", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

// General MIDI drum notes, pads 1-16 (bottom-left first).
static const int k_default_note[FW_PADS_N] = {
    36, 38, 42, 46, // kick, snare, closed hat, open hat
    39, 37, 41, 45, // clap, side stick, low floor tom, low tom
    48, 50, 49, 51, // hi-mid tom, high tom, crash, ride
    44, 56, 54, 40, // pedal hat, cowbell, tambourine, electric snare
};

uint32_t fw_pads_default_word(int pad) {
    if (pad < 0 || pad >= FW_PADS_N) return 0;
    return fw_pads_word(k_default_note[pad], pad < 6 ? pad + 1 : 0);
}

int fw_pads_repeat_units(int repeat) {
    static const int units[FW_PADS_REPEAT_COUNT] = {0, 12, 6, 3, 8, 4, 2};
    return repeat > 0 && repeat < FW_PADS_REPEAT_COUNT ? units[repeat] : 0;
}

// ---------------------------------------------------------------- UI side

void fw_pads_press(FwPads* p, int pad, int velocity) {
    if (pad < 0 || pad >= FW_PADS_N) return;
    velocity = velocity < 1 ? 1 : velocity > 127 ? 127 : velocity;
    atomic_store_explicit(&p->ui_press_vel[pad], velocity, memory_order_relaxed);
    atomic_store_explicit(&p->ui_down[pad], 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&p->ui_press[pad], 1u, memory_order_release);
}

void fw_pads_release(FwPads* p, int pad) {
    if (pad < 0 || pad >= FW_PADS_N) return;
    atomic_store_explicit(&p->ui_down[pad], 0, memory_order_release);
}

void fw_pads_learn_arm(FwPads* p, int pad) {
    atomic_store_explicit(&p->learn_pad, pad >= 0 && pad < FW_PADS_N ? pad : -1, memory_order_release);
}

int fw_pads_learning(const FwPads* p) { return atomic_load_explicit(&((FwPads*)p)->learn_pad, memory_order_acquire); }

int fw_pads_take_learned(FwPads* p, int* pad, int* note, int* channel) {
    const int v = atomic_exchange_explicit(&p->learned, 0, memory_order_acq_rel);
    if (!v) return 0;
    *pad = ((v - 1) >> 8) & 0xFF;
    *note = (v - 1) & 0x7F;
    if (channel) *channel = (v - 1) >> 16;
    return 1;
}

int fw_pads_next_event(FwPads* p, FwPadsEvent* out) {
    const unsigned tail = atomic_load_explicit(&p->ev_tail, memory_order_relaxed);
    if (tail == atomic_load_explicit(&p->ev_head, memory_order_acquire)) return 0;
    *out = p->ev[tail % FW_PADS_EVENTS];
    atomic_store_explicit(&p->ev_tail, tail + 1, memory_order_release);
    return 1;
}

unsigned fw_pads_hits(const FwPads* p, int pad) {
    return pad >= 0 && pad < FW_PADS_N ? atomic_load_explicit(&((FwPads*)p)->hits[pad], memory_order_relaxed) : 0u;
}
int fw_pads_last_velocity(const FwPads* p, int pad) {
    return pad >= 0 && pad < FW_PADS_N ? atomic_load_explicit(&((FwPads*)p)->last_vel[pad], memory_order_relaxed) : 0;
}

// ---------------------------------------------------------------- audio side

int fw_pads_midi(FwModule* m, const FwMidiMsg* msg) {
    FwPads* p = (FwPads*)m;
    FwGpMsg gp;
    if (fw_gp_msg_decode(msg, &gp)) { // a game-controller button (GAMEPAD's TO PADS): pads 1-8, like the numpad
        const int k = fw_gp_pad_of(gp.button);
        if (!gp.to_pads || k < 0) return 0;
        if (gp.pressed) {
            p->pend_vel[k] = fw_gp_velocity((int)fw_param_target_value(&m->params[FW_PADS_P_KEY_VEL]), gp.accent);
            p->midi_held[k] = 1;
        } else {
            p->midi_held[k] = 0;
        }
        return 0;
    }
    const FwMidiEvent e = fw_midi_decode(*msg);
    if (e.type != FW_MIDI_EV_NOTE_ON && e.type != FW_MIDI_EV_NOTE_OFF) return 0;
    if (e.type == FW_MIDI_EV_NOTE_ON) {
        const int lp = atomic_load_explicit(&p->learn_pad, memory_order_acquire);
        if (lp >= 0) { // learning, on any channel: this note becomes the pad's (the UI stores it)
            atomic_store_explicit(&p->learned, ((e.channel << 16) | (lp << 8) | e.a) + 1, memory_order_release);
            atomic_store_explicit(&p->learn_pad, -1, memory_order_release);
            return 1;
        }
    }
    const int ch = (int)fw_param_target_value(&m->params[FW_PADS_P_CHANNEL]);
    if (ch != 0 && ch != e.channel) return 0;
    int claimed = 0;
    for (int k = 0; k < FW_PADS_N; ++k) {
        if (fw_pads_note(fw_data_get(m, k)) != e.a) continue;
        claimed = 1;
        if (e.type == FW_MIDI_EV_NOTE_ON) {
            p->pend_vel[k] = e.b;
            p->midi_held[k] = 1;
        } else {
            p->midi_held[k] = 0;
        }
    }
    return claimed;
}

static void push_event(FwPads* p, const FwPadsEvent* ev) {
    const unsigned head = atomic_load_explicit(&p->ev_head, memory_order_relaxed);
    if (head - atomic_load_explicit(&p->ev_tail, memory_order_acquire) >= FW_PADS_EVENTS) return; // full: drop
    p->ev[head % FW_PADS_EVENTS] = *ev;
    atomic_store_explicit(&p->ev_head, head + 1, memory_order_release);
}

static int running(const FwPads* p, int64_t at) {
    return p->tr.bar_step >= 0 && p->tr.last_edge >= 0 && !fw_seq_stopped(&p->tr, at, p->m.sample_rate);
}

static void hit(FwPads* p, int pad, int vel, int s, int repeat) {
    const int64_t at = p->tr.now + s;
    p->last_hit[pad] = at;
    if (pad < FW_PADS_JACKS) {
        p->gap[pad] = p->trig_left[pad] > 0; // still high: drop low for a sample, so the edge is seen
        p->trig_left[pad] = (int)(FW_PADS_TRIG_MS * 0.001f * p->m.sample_rate);
        p->acc_v[pad] = (float)vel / 127.0f * FW_GATE_HIGH_V;
    }
    atomic_store_explicit(&p->last_vel[pad], vel, memory_order_relaxed);
    atomic_fetch_add_explicit(&p->hits[pad], 1u, memory_order_relaxed);
    FwPadsEvent ev = {pad, vel, repeat, 0, 0, 0.0f};
    if (running(p, at)) {
        const double period = (double)fw_seq_period(&p->tr, p->m.sample_rate);
        double f = (double)(at - p->tr.last_edge) / period;
        ev.has_pos = 1;
        ev.step = p->tr.bar_step;
        ev.frac = (float)(f < 0.0 ? 0.0 : f > 0.999 ? 0.999 : f);
    }
    push_event(p, &ev);
}

static void pads_reset(FwModule* m) {
    FwPads* p = (FwPads*)m;
    fw_seq_transport_reset(&p->tr);
    for (int k = 0; k < FW_PADS_N; ++k) {
        p->midi_held[k] = 0;
        p->pend_vel[k] = 0;
        p->vel[k] = 100;
        p->last_hit[k] = INT64_MIN / 2;
        p->seen_press[k] = atomic_load_explicit(&p->ui_press[k], memory_order_relaxed);
    }
    for (int k = 0; k < FW_PADS_JACKS; ++k) {
        p->trig_left[k] = 0;
        p->gap[k] = 0;
        p->acc_v[k] = 0.0f;
    }
    p->prev_cell = -1;
    p->prev_units = 0;
}

static void pads_process(FwModule* m, int n) {
    FwPads* p = (FwPads*)m;
    fw_param_advance(&m->params[FW_PADS_P_CHANNEL], n);
    fw_param_advance(&m->params[FW_PADS_P_KEY_VEL], n);
    const int repeat = (int)lroundf(fw_param_advance(&m->params[FW_PADS_P_REPEAT], n));
    fw_param_advance(&m->params[FW_PADS_P_RECORD], n);
    fw_param_advance(&m->params[FW_PADS_P_QUANTIZE], n);
    fw_param_advance(&m->params[FW_PADS_P_FREE], n);
    const int units = fw_pads_repeat_units(repeat);
    if (units != p->prev_units) p->prev_cell = -1, p->prev_units = units;
    const float* clk = m->in[FW_PADS_IN_CLOCK];
    const float* rst = m->in[FW_PADS_IN_RESET];

    for (int s = 0; s < n; ++s) {
        const int64_t at = p->tr.now + s;
        fw_seq_transport_sample(&p->tr, s, clk[s], rst[s], 0);
        if (s == 0) {
            // Hits that arrived since the last block: the mouse / keypad, then MIDI.
            for (int k = 0; k < FW_PADS_N; ++k) {
                const unsigned c = atomic_load_explicit(&p->ui_press[k], memory_order_acquire);
                if (c != p->seen_press[k]) {
                    p->seen_press[k] = c;
                    p->vel[k] = atomic_load_explicit(&p->ui_press_vel[k], memory_order_relaxed);
                    hit(p, k, p->vel[k], 0, 0);
                }
                if (p->pend_vel[k]) {
                    p->vel[k] = p->pend_vel[k];
                    p->pend_vel[k] = 0;
                    hit(p, k, p->vel[k], 0, 0);
                }
            }
        }
        // Note repeat: a held pad hits on each grid point of the rate.
        if (units && running(p, at)) {
            const int64_t period = fw_seq_period(&p->tr, m->sample_rate);
            int64_t sub = (at - p->tr.last_edge) * 6 / period; // sixths of the step
            sub = sub < 0 ? 0 : sub > 5 ? 5 : sub;
            const int64_t cell = (p->tr.bar_step * 6 + sub) / units;
            if (p->prev_cell >= 0 && cell != p->prev_cell) {
                const int64_t half = units * period / 12; // half an interval, in samples
                for (int k = 0; k < FW_PADS_N; ++k) {
                    const int held = p->midi_held[k] || atomic_load_explicit(&p->ui_down[k], memory_order_relaxed);
                    if (held && at - p->last_hit[k] >= half) hit(p, k, p->vel[k], s, 1);
                }
            }
            p->prev_cell = cell;
        } else {
            p->prev_cell = -1;
        }
        for (int k = 0; k < FW_PADS_JACKS; ++k) {
            float v = 0.0f;
            if (p->gap[k]) {
                p->gap[k] = 0;
            } else if (p->trig_left[k] > 0) {
                --p->trig_left[k];
                v = FW_GATE_HIGH_V;
            }
            m->out[FW_PADS_OUT_TRIG(k)][s] = v;
            m->out[FW_PADS_OUT_ACC(k)][s] = p->acc_v[k];
        }
    }
    p->tr.now += n;
}

static void pads_carry(FwModule* to, const FwModule* from) {
    FwPads* d = (FwPads*)to;
    const FwPads* s = (const FwPads*)from;
    d->tr = s->tr;
}

const FwModuleClass fw_pads_class = {
    "PADS", FW_PADS_NUM_IN, FW_PADS_NUM_OUT, FW_PADS_NUM_PARAMS, k_in, k_out, k_params, pads_reset, pads_process,
    fw_pads_midi, FW_MODF_MIDI_CLAIMS_NOTES | FW_MODF_GAMEPAD, pads_carry, FW_PADS_N, offsetof(FwPads, data), NULL, 0, NULL, NULL, NULL,
};

void fw_pads_init(FwPads* p, const char* label, float sample_rate) {
    for (int k = 0; k < FW_PADS_N; ++k) {
        atomic_init(&p->data[k], fw_pads_default_word(k));
        atomic_init(&p->ui_press[k], 0u);
        atomic_init(&p->ui_press_vel[k], 100);
        atomic_init(&p->ui_down[k], 0);
        atomic_init(&p->hits[k], 0u);
        atomic_init(&p->last_vel[k], 0);
    }
    atomic_init(&p->learn_pad, -1);
    atomic_init(&p->learned, 0);
    atomic_init(&p->ev_head, 0u);
    atomic_init(&p->ev_tail, 0u);
    fw_module_init(&p->m, &fw_pads_class, label, sample_rate);
}
