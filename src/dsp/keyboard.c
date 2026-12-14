#include "dsp/keyboard.h"

#include "dsp/dsp_math.h"

#define TRIG_MS 2.0f
#define BEND_SMOOTH_MS 3.0f // MIDI bend arrives in steps: glide between them
#define MOD_SMOOTH_MS 8.0f  // 7-bit mod wheel: no zipper on the filter

static const FwPortDesc k_out[FW_KB_NUM_OUT] = {
    {"pitch", FW_PORT_PITCH},
    {"gate", FW_PORT_GATE},
    {"trig", FW_PORT_GATE},
    {"vel", FW_PORT_CV},
    {"mod", FW_PORT_CV},
};
static const FwParamDesc k_params[FW_KB_NUM_PARAMS] = {
    {"OCTAVE", "oct", -3.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"GLIDE", "s", 0.0f, 2.0f, 0.0f, FW_CURVE_SQUARE, 10.0f},
    {"RETRIG", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"BEND", "st", 0.0f, 12.0f, 2.0f, FW_CURVE_STEP, 0.0f},
};

static void kb_reset(FwModule* m) {
    FwKeyboard* k = (FwKeyboard*)m;
    k->n_held = 0;
    k->vel = 1.0f;
    k->bend = k->bend_now = 0.0f;
    k->mod = k->mod_now = 0.0f;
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

static float note_volts(int note) { return (float)(note - 60) / 12.0f; }

void fw_keyboard_note_on(FwKeyboard* k, int note, float velocity) {
    if (note < 0 || note > 127) return;
    const int was_playing = k->n_held > 0;
    remove_held(k, note); // a repeated key moves to the top
    if (k->n_held == FW_KB_MAX_HELD) remove_held(k, k->held[0]); // drop the oldest
    k->held[k->n_held++] = (uint8_t)note;
    k->vel = fw_clampf(velocity, 0.0f, 1.0f);
    if (!was_playing) k->pitch_now = note_volts(note); // no glide from silence
    const int retrig = fw_param_target_value(&k->m.params[FW_KB_P_RETRIG]) > 0.5f;
    if (!was_playing || retrig) k->trig_remaining = (int)(TRIG_MS * 0.001f * k->m.sample_rate);
    atomic_store_explicit(&k->sounding, note, memory_order_relaxed);
}

void fw_keyboard_note_off(FwKeyboard* k, int note) {
    remove_held(k, note);
    atomic_store_explicit(&k->sounding, k->n_held ? k->held[k->n_held - 1] : -1, memory_order_relaxed);
}

void fw_keyboard_all_off(FwKeyboard* k) {
    k->n_held = 0;
    atomic_store_explicit(&k->sounding, -1, memory_order_relaxed);
}

void fw_keyboard_bend(FwKeyboard* k, float amount) { k->bend = fw_clampf(amount, -1.0f, 1.0f); }

void fw_keyboard_mod(FwKeyboard* k, float amount) { k->mod = fw_clampf(amount, 0.0f, 1.0f); }

static void kb_process(FwModule* m, int n) {
    FwKeyboard* k = (FwKeyboard*)m;
    const float sr = m->sample_rate;
    fw_param_advance(&m->params[FW_KB_P_RETRIG], n);
    const float octave = fw_param_advance(&m->params[FW_KB_P_OCTAVE], n);
    const float glide = fw_param_advance(&m->params[FW_KB_P_GLIDE], n);
    const float bend_range = fw_param_advance(&m->params[FW_KB_P_BEND], n) / 12.0f; // V at full bend

    const int gate = k->n_held > 0;
    const float target = gate ? note_volts(k->held[k->n_held - 1]) : k->pitch_now;
    // Glide: one-pole toward the target; GLIDE is roughly the time to arrive.
    const float c = glide < 0.0005f ? 1.0f : fw_onepole_coeff(glide * 1000.0f / 3.0f, sr);

    float* o_pitch = m->out[FW_KB_OUT_PITCH];
    float* o_gate = m->out[FW_KB_OUT_GATE];
    float* o_trig = m->out[FW_KB_OUT_TRIG];
    float* o_vel = m->out[FW_KB_OUT_VEL];
    float* o_mod = m->out[FW_KB_OUT_MOD];
    const float vel_v = k->vel * FW_GATE_HIGH_V;
    for (int s = 0; s < n; ++s) {
        k->pitch_now += (target - k->pitch_now) * c;
        k->bend_now += (k->bend - k->bend_now) * k->bend_coeff;
        k->mod_now += (k->mod - k->mod_now) * k->mod_coeff;
        o_pitch[s] = k->pitch_now + octave + k->bend_now * bend_range;
        o_gate[s] = gate ? FW_GATE_HIGH_V : 0.0f;
        o_vel[s] = vel_v;
        o_mod[s] = k->mod_now * 10.0f;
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
    atomic_init(&k->sounding, -1);
    k->bend_coeff = fw_onepole_coeff(BEND_SMOOTH_MS, sample_rate);
    k->mod_coeff = fw_onepole_coeff(MOD_SMOOTH_MS, sample_rate);
    fw_module_init(&k->m, &fw_keyboard_class, label, sample_rate);
}

int fw_keyboard_sounding(const FwKeyboard* k) {
    return atomic_load_explicit(&((FwKeyboard*)k)->sounding, memory_order_relaxed);
}
