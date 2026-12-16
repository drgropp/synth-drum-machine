#include "midi/midi_cv.h"

#include <string.h>

#include "dsp/dsp_math.h"
#include "midi/midi.h"

#define TRIG_MS 2.0f
#define BEND_SMOOTH_MS 3.0f // MIDI bend arrives in steps: glide between them
#define MOD_SMOOTH_MS 8.0f  // 7-bit mod wheel: no zipper on the filter

static const FwPortDesc k_out[FW_MCV_NUM_OUT] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"gate", FW_PORT_GATE, 0.0f, 0},
    {"retrig", FW_PORT_GATE, 0.0f, 0},
    {"vel", FW_PORT_CV, 0.0f, 0},
    {"mod", FW_PORT_CV, 0.0f, 0},
    {"bend", FW_PORT_CV, 0.0f, 0},
};
static const FwParamDesc k_params[FW_MCV_NUM_PARAMS] = {
    {"OCTAVE", "oct", -3.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"GLIDE", "s", 0.0f, 2.0f, 0.0f, FW_CURVE_SQUARE, 10.0f},
    {"RETRIG", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"BEND", "st", 0.0f, 12.0f, 2.0f, FW_CURVE_STEP, 0.0f},
    {"CHANNEL", "ch", 0.0f, 16.0f, 1.0f, FW_CURVE_STEP, 0.0f}, // 0 = omni
    {"LISTEN", "|PLAY|OWN", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

static void kb_reset(FwModule* m) {
    FwMidiCv* k = (FwMidiCv*)m;
    k->n_held = 0;
    k->vel = 1.0f;
    k->bend = k->bend_now = 0.0f;
    k->mod = k->mod_now = 0.0f;
    k->pitch_now = 0.0f;
    k->trig_remaining = 0;
    atomic_store(&k->sounding, -1);
}

static void remove_held(FwMidiCv* k, int note) {
    int j = 0;
    for (int i = 0; i < k->n_held; ++i)
        if (k->held[i] != note) k->held[j++] = k->held[i];
    k->n_held = j;
}

static float note_volts(int note) { return (float)(note - 60) / 12.0f; }

void fw_midi_cv_note_on(FwMidiCv* k, int note, float velocity) {
    if (note < 0 || note > 127) return;
    const int was_playing = k->n_held > 0;
    remove_held(k, note); // a repeated key moves to the top
    if (k->n_held == FW_MCV_MAX_HELD) remove_held(k, k->held[0]); // drop the oldest
    k->held[k->n_held++] = (uint8_t)note;
    k->vel = fw_clampf(velocity, 0.0f, 1.0f);
    if (!was_playing) k->pitch_now = note_volts(note); // no glide from silence
    const int retrig = fw_param_target_value(&k->m.params[FW_MCV_P_RETRIG]) > 0.5f;
    if (!was_playing || retrig) k->trig_remaining = (int)(TRIG_MS * 0.001f * k->m.sample_rate);
    atomic_store_explicit(&k->sounding, note, memory_order_relaxed);
}

void fw_midi_cv_note_off(FwMidiCv* k, int note) {
    remove_held(k, note);
    atomic_store_explicit(&k->sounding, k->n_held ? k->held[k->n_held - 1] : -1, memory_order_relaxed);
}

void fw_midi_cv_all_off(FwMidiCv* k) {
    k->n_held = 0;
    atomic_store_explicit(&k->sounding, -1, memory_order_relaxed);
}

void fw_midi_cv_bend(FwMidiCv* k, float amount) { k->bend = fw_clampf(amount, -1.0f, 1.0f); }

void fw_midi_cv_mod(FwMidiCv* k, float amount) { k->mod = fw_clampf(amount, 0.0f, 1.0f); }

static void kb_process(FwModule* m, int n) {
    FwMidiCv* k = (FwMidiCv*)m;
    const float sr = m->sample_rate;
    fw_param_advance(&m->params[FW_MCV_P_RETRIG], n);
    const float octave = fw_param_advance(&m->params[FW_MCV_P_OCTAVE], n);
    const float glide = fw_param_advance(&m->params[FW_MCV_P_GLIDE], n);
    const float bend_range = fw_param_advance(&m->params[FW_MCV_P_BEND], n) / 12.0f; // V at full bend

    const int gate = k->n_held > 0;
    const float target = gate ? note_volts(k->held[k->n_held - 1]) : k->pitch_now;
    // Glide: one-pole toward the target; GLIDE is roughly the time to arrive.
    const float c = glide < 0.0005f ? 1.0f : fw_onepole_coeff(glide * 1000.0f / 3.0f, sr);

    float* o_pitch = m->out[FW_MCV_OUT_PITCH];
    float* o_gate = m->out[FW_MCV_OUT_GATE];
    float* o_trig = m->out[FW_MCV_OUT_TRIG];
    float* o_vel = m->out[FW_MCV_OUT_VEL];
    float* o_mod = m->out[FW_MCV_OUT_MOD];
    float* o_bend = m->out[FW_MCV_OUT_BEND];
    fw_param_advance(&m->params[FW_MCV_P_CHANNEL], n);
    const float vel_v = k->vel * FW_GATE_HIGH_V;
    for (int s = 0; s < n; ++s) {
        k->pitch_now += (target - k->pitch_now) * c;
        k->bend_now += (k->bend - k->bend_now) * k->bend_coeff;
        k->mod_now += (k->mod - k->mod_now) * k->mod_coeff;
        o_pitch[s] = k->pitch_now + octave + k->bend_now * bend_range;
        o_gate[s] = gate ? FW_GATE_HIGH_V : 0.0f;
        o_vel[s] = vel_v;
        o_mod[s] = k->mod_now * 10.0f;
        o_bend[s] = k->bend_now * 5.0f;
        if (k->trig_remaining > 0) {
            o_trig[s] = FW_GATE_HIGH_V;
            --k->trig_remaining;
        } else {
            o_trig[s] = 0.0f;
        }
    }
}

// Patch loaded while playing: notes still held keep sounding.
static void kb_carry(FwModule* to, const FwModule* from) {
    FwMidiCv* d = (FwMidiCv*)to;
    const FwMidiCv* s = (const FwMidiCv*)from;
    memcpy(d->held, s->held, sizeof d->held);
    d->n_held = s->n_held;
    d->vel = s->vel;
    d->bend = s->bend;
    d->bend_now = s->bend_now;
    d->mod = s->mod;
    d->mod_now = s->mod_now;
    d->pitch_now = s->pitch_now;
    atomic_store_explicit(&d->sounding, d->n_held ? d->held[d->n_held - 1] : -1, memory_order_relaxed);
}

int fw_midi_cv_midi(FwModule* m, const FwMidiMsg* msg) {
    FwMidiCv* k = (FwMidiCv*)m;
    const FwMidiEvent e = fw_midi_decode(*msg);
    const int ch = (int)fw_param_target_value(&m->params[FW_MCV_P_CHANNEL]);
    if (e.channel == 0 || (ch != 0 && ch != e.channel)) return 0;
    switch (e.type) {
    case FW_MIDI_EV_NOTE_ON: fw_midi_cv_note_on(k, e.a, (float)e.b / 127.0f); break;
    case FW_MIDI_EV_NOTE_OFF: fw_midi_cv_note_off(k, e.a); break;
    case FW_MIDI_EV_BEND: fw_midi_cv_bend(k, e.bend); break;
    case FW_MIDI_EV_CC:
        if (e.a == 1) fw_midi_cv_mod(k, (float)e.b / 127.0f);
        if (e.a == 120 || e.a == 123) fw_midi_cv_all_off(k);
        if (e.a == 121) fw_midi_cv_bend(k, 0.0f), fw_midi_cv_mod(k, 0.0f); // reset all controllers
        break;
    default: break;
    }
    return 0;
}

// PLAY switched away: the gate drops, and bend and the wheel glide back to
// rest, so nothing is left bent when PLAY comes back to SYNTH.
static void kb_release_all(FwModule* m) {
    FwMidiCv* k = (FwMidiCv*)m;
    fw_midi_cv_all_off(k);
    fw_midi_cv_bend(k, 0.0f);
    fw_midi_cv_mod(k, 0.0f);
}

const FwModuleClass fw_midi_cv_class = {
    "MIDI-CV", FW_MCV_NUM_IN, FW_MCV_NUM_OUT, FW_MCV_NUM_PARAMS, NULL, k_out, k_params, kb_reset, kb_process,
    fw_midi_cv_midi, 0, kb_carry, 0, 0, "SYNTH", FW_MCV_P_LISTEN, kb_release_all,
};

void fw_midi_cv_init(FwMidiCv* k, const char* label, float sample_rate) {
    atomic_init(&k->sounding, -1);
    k->bend_coeff = fw_onepole_coeff(BEND_SMOOTH_MS, sample_rate);
    k->mod_coeff = fw_onepole_coeff(MOD_SMOOTH_MS, sample_rate);
    fw_module_init(&k->m, &fw_midi_cv_class, label, sample_rate);
}

int fw_midi_cv_sounding(const FwMidiCv* k) {
    return atomic_load_explicit(&((FwMidiCv*)k)->sounding, memory_order_relaxed);
}
