#include "dsp/keyboard.h"

#include "dsp/dsp_math.h"

#define EV_ON 0x100u
#define EV_ALL_OFF 0x200u
#define TRIG_MS 2.0f

static const FwPortDesc k_out[FW_KB_NUM_OUT] = {
    {"pitch", FW_PORT_PITCH},
    {"gate", FW_PORT_GATE},
    {"trig", FW_PORT_GATE},
};
static const FwParamDesc k_params[FW_KB_NUM_PARAMS] = {
    {"OCTAVE", "oct", -3.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"GLIDE", "s", 0.0f, 2.0f, 0.0f, FW_CURVE_SQUARE, 10.0f},
    {"RETRIG", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
};

static void kb_reset(FwModule* m) {
    FwKeyboard* k = (FwKeyboard*)m;
    k->n_held = 0;
    k->pitch_now = 0.0f;
    k->trig_remaining = 0;
    atomic_store(&k->sounding, -1);
}

static void remove_held(FwKeyboard* k, int note) {
    int j = 0;
    for (int i = 0; i < k->n_held; ++i)
        if (k->held[i] != note) k->held[j++] = k->held[i];
    k->n_held = j;
}

static void handle_event(FwKeyboard* k, uint32_t ev, int retrig, int trig_len) {
    if (ev & EV_ALL_OFF) {
        k->n_held = 0;
        return;
    }
    int note = (int)(ev & 0xFFu);
    if (note >= FW_KB_NOTES) return;
    if (ev & EV_ON) {
        const int was_playing = k->n_held > 0;
        remove_held(k, note); // a repeated key moves to the top
        if (k->n_held < FW_KB_NOTES) k->held[k->n_held++] = (int8_t)note;
        if (!was_playing) k->pitch_now = (float)(note - 12) / 12.0f; // no glide from silence
        if (!was_playing || retrig) k->trig_remaining = trig_len;
    } else {
        remove_held(k, note);
    }
}

static void kb_process(FwModule* m, int n) {
    FwKeyboard* k = (FwKeyboard*)m;
    const float sr = m->sample_rate;
    const int retrig = fw_param_advance(&m->params[FW_KB_P_RETRIG], n) > 0.5f;
    const float octave = fw_param_advance(&m->params[FW_KB_P_OCTAVE], n);
    const float glide = fw_param_advance(&m->params[FW_KB_P_GLIDE], n);
    const int trig_len = (int)(TRIG_MS * 0.001f * sr);

    uint32_t ev;
    while (fw_ring_read(&k->events, &ev, 1) == 1) handle_event(k, ev, retrig, trig_len);

    const int gate = k->n_held > 0;
    const float target = gate ? (float)(k->held[k->n_held - 1] - 12) / 12.0f : k->pitch_now;
    atomic_store_explicit(&k->sounding, gate ? k->held[k->n_held - 1] : -1, memory_order_relaxed);
    // Glide: one-pole toward the target; GLIDE is roughly the time to arrive.
    const float c = glide < 0.0005f ? 1.0f : fw_onepole_coeff(glide * 1000.0f / 3.0f, sr);

    float* o_pitch = m->out[FW_KB_OUT_PITCH];
    float* o_gate = m->out[FW_KB_OUT_GATE];
    float* o_trig = m->out[FW_KB_OUT_TRIG];
    for (int s = 0; s < n; ++s) {
        k->pitch_now += (target - k->pitch_now) * c;
        o_pitch[s] = k->pitch_now + octave;
        o_gate[s] = gate ? FW_GATE_HIGH_V : 0.0f;
        if (k->trig_remaining > 0) {
            o_trig[s] = FW_GATE_HIGH_V;
            --k->trig_remaining;
        } else {
            o_trig[s] = 0.0f;
        }
    }
}

const FwModuleClass fw_keyboard_class = {
    "KEYBOARD", FW_KB_NUM_IN, FW_KB_NUM_OUT, FW_KB_NUM_PARAMS, NULL, k_out, k_params, kb_reset, kb_process,
};

void fw_keyboard_init(FwKeyboard* k, const char* label, float sample_rate) {
    fw_ring_init(&k->events, k->event_storage, FW_KB_EVENT_CAP, sizeof(uint32_t));
    atomic_init(&k->sounding, -1);
    fw_module_init(&k->m, &fw_keyboard_class, label, sample_rate);
}

void fw_keyboard_note_on(FwKeyboard* k, int note) {
    if (note < 0 || note >= FW_KB_NOTES) return;
    uint32_t ev = EV_ON | (uint32_t)note;
    fw_ring_write(&k->events, &ev, 1);
}

void fw_keyboard_note_off(FwKeyboard* k, int note) {
    if (note < 0 || note >= FW_KB_NOTES) return;
    uint32_t ev = (uint32_t)note;
    fw_ring_write(&k->events, &ev, 1);
}

void fw_keyboard_all_off(FwKeyboard* k) {
    uint32_t ev = EV_ALL_OFF;
    fw_ring_write(&k->events, &ev, 1);
}

int fw_keyboard_sounding(const FwKeyboard* k) {
    return atomic_load_explicit(&((FwKeyboard*)k)->sounding, memory_order_relaxed);
}
