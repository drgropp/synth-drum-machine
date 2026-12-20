#include "midi/midi_cv.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/tuning_mod.h"
#include "midi/midi.h"

#define TRIG_MS 2.0f
#define BEND_SMOOTH_MS 3.0f // MIDI bend arrives in steps: glide between them
#define MOD_SMOOTH_MS 8.0f  // 7-bit mod wheel: no zipper on the filter

static const FwPortDesc k_in[FW_MCV_NUM_IN] = {
    {"tuning", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_MCV_NUM_OUT] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"gate", FW_PORT_GATE, 0.0f, 0},
    {"retrig", FW_PORT_GATE, 0.0f, 0},
    {"vel", FW_PORT_CV, 0.0f, 0},
    {"mod", FW_PORT_CV, 0.0f, 0},
    {"bend", FW_PORT_CV, 0.0f, 0},
    {"pan", FW_PORT_CV, 0.0f, 0},
};
static const FwParamDesc k_params[FW_MCV_NUM_PARAMS] = {
    {"OCTAVE", "oct", -3.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"GLIDE", "s", 0.0f, 2.0f, 0.0f, FW_CURVE_SQUARE, 10.0f},
    {"RETRIG", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"BEND", "st", 0.0f, 48.0f, 2.0f, FW_CURVE_STEP, 0.0f},
    {"CHANNEL", "ch", 0.0f, 16.0f, 1.0f, FW_CURVE_STEP, 0.0f}, // 0 = omni
    {"LISTEN", "|PLAY|OWN", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"CHANNELS", "", 1.0f, 16.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"ALLOC", "|rotate|reuse|lowest", 0.0f, 2.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"UNISON", "", 1.0f, 16.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"DETUNE", "ct", 0.0f, 50.0f, 12.0f, FW_CURVE_LINEAR, 20.0f},
    {"SPREAD", "%", 0.0f, 1.0f, 0.7f, FW_CURVE_LINEAR, 20.0f},
};

static void poly_clear(FwMidiCv* k);

static void kb_reset(FwModule* m) {
    FwMidiCv* k = (FwMidiCv*)m;
    k->n_held = 0;
    k->vel = 1.0f;
    k->bend = k->bend_now = 0.0f;
    k->mod = k->mod_now = 0.0f;
    k->pitch_now = 0.0f;
    k->trig_remaining = 0;
    atomic_store(&k->sounding, -1);
    k->sustain = 0;
    k->poly_n = k->poly_u = 1;
    poly_clear(k);
}

// ---------------------------------------------------------------- poly (7a)

static float note_volts(const FwMidiCv* k, int note);
static void remove_held(FwMidiCv* k, int note);

static void poly_clear(FwMidiCv* k) {
    for (int i = 0; i < FW_MAX_CHANNELS; ++i) {
        FwMcvSlot* sl = &k->slot[i];
        sl->note = -1;
        sl->gate = sl->key_down = 0;
        sl->vel = 1.0f;
        sl->pitch_now = sl->target = sl->pend_target = 0.0f;
        sl->trig_left = sl->gap_left = 0;
        sl->on_order = sl->off_order = 0;
        sl->ji_now = sl->ji_target = 0.0f;
        sl->ji_snap = 0;
    }
    k->ji_dirty = 1;
    k->rot = 0;
    k->order = 0;
    k->mono_sustained = 0;
}

// The voice layout the knobs ask for: N channels, U per note, K notes.
static void layout(const FwMidiCv* k, int* n, int* u, int* kk) {
    int nn = (int)lroundf(fw_param_target_value(&k->m.params[FW_MCV_P_CHANNELS]));
    nn = nn < 1 ? 1 : nn > FW_MAX_CHANNELS ? FW_MAX_CHANNELS : nn;
    int uu = (int)lroundf(fw_param_target_value(&k->m.params[FW_MCV_P_UNISON]));
    uu = uu < 1 ? 1 : uu > nn ? nn : uu;
    *n = nn, *u = uu, *kk = nn / uu;
}

// Follow a change of CHANNELS / UNISON: every note lets go (to mono: the
// held keys are dropped too, a fresh start either way).
static int poly_sync(FwMidiCv* k, int* u, int* kk) {
    int n;
    layout(k, &n, u, kk);
    if (n != k->poly_n || *u != k->poly_u) {
        poly_clear(k);
        k->n_held = 0;
        k->poly_n = n, k->poly_u = *u;
        atomic_store_explicit(&k->sounding, -1, memory_order_relaxed);
    }
    return n;
}

int fw_midi_cv_slots(const FwMidiCv* k) { return k->poly_n == 1 ? 1 : k->poly_n / k->poly_u; }

static int trig_samples(const FwMidiCv* k) { return (int)(TRIG_MS * 0.001f * k->m.sample_rate); }

// A note starts on a voice: straight away if the voice is silent, after a
// gate gap at its old pitch if it is sounding (stolen or restarted).
static void slot_start(FwMidiCv* k, FwMcvSlot* sl, int note, float vel) {
    const float tgt = note_volts(k, note);
    if (sl->gate || sl->gap_left > 0) {
        sl->gap_left = (int)fmaxf(1.0f, FW_MCV_GAP_MS * 0.001f * k->m.sample_rate);
        sl->pend_target = tgt;
        sl->trig_left = 0;
    } else {
        sl->target = sl->pitch_now = tgt; // no glide from silence
        sl->trig_left = trig_samples(k);
        sl->ji_snap = 1;
    }
    k->ji_dirty = 1;
    sl->note = note;
    sl->vel = vel;
    sl->key_down = 1;
    sl->gate = 1;
    sl->on_order = ++k->order;
}

// A held voice moves to another note without a new attack (legato).
static void slot_legato(FwMidiCv* k, FwMcvSlot* sl, int note, float vel, int trig) {
    sl->note = note;
    sl->vel = vel;
    sl->key_down = 1;
    if (sl->gap_left > 0) sl->pend_target = note_volts(k, note);
    else sl->target = note_volts(k, note);
    if (trig && sl->gap_left == 0) sl->trig_left = trig_samples(k);
    k->ji_dirty = 1;
}

static void slot_release(FwMidiCv* k, FwMcvSlot* sl) {
    sl->key_down = 0;
    k->ji_dirty = 1;
    if (!k->sustain) {
        sl->gate = 0;
        sl->off_order = ++k->order;
    }
}

static void newest_sounding(FwMidiCv* k, int kk) {
    int best = -1;
    uint32_t at = 0;
    for (int i = 0; i < kk; ++i)
        if (k->slot[i].gate && k->slot[i].on_order >= at) best = k->slot[i].note, at = k->slot[i].on_order;
    atomic_store_explicit(&k->sounding, best, memory_order_relaxed);
}

static void poly_note_on(FwMidiCv* k, int note, float vel, int kk) {
    if (kk == 1) { // one note at a time: the mono module's key priority
        FwMcvSlot* sl = &k->slot[0];
        const int legato = sl->gate && sl->key_down;
        remove_held(k, note);
        if (k->n_held == FW_MCV_MAX_HELD) remove_held(k, k->held[0]);
        k->held[k->n_held++] = (uint8_t)note;
        if (legato) slot_legato(k, sl, note, vel, fw_param_target_value(&k->m.params[FW_MCV_P_RETRIG]) > 0.5f);
        else slot_start(k, sl, note, vel);
        sl->on_order = ++k->order;
        newest_sounding(k, kk);
        return;
    }
    // The same key again: its own voice restarts.
    for (int i = 0; i < kk; ++i)
        if (k->slot[i].gate && k->slot[i].note == note) {
            slot_start(k, &k->slot[i], note, vel);
            newest_sounding(k, kk);
            return;
        }
    const int mode = (int)lroundf(fw_param_target_value(&k->m.params[FW_MCV_P_ALLOC]));
    int pick = -1;
    if (mode == FW_MCV_ALLOC_ROTATE) {
        for (int j = 0; j < kk && pick < 0; ++j) {
            const int i = (k->rot + j) % kk;
            if (!k->slot[i].gate) pick = i;
        }
    } else if (mode == FW_MCV_ALLOC_REUSE) {
        for (int i = 0; i < kk && pick < 0; ++i)
            if (!k->slot[i].gate && k->slot[i].note == note) pick = i;
        uint32_t oldest = UINT32_MAX;
        if (pick < 0)
            for (int i = 0; i < kk; ++i)
                if (!k->slot[i].gate && k->slot[i].off_order < oldest) oldest = k->slot[i].off_order, pick = i;
    } else {
        for (int i = 0; i < kk && pick < 0; ++i)
            if (!k->slot[i].gate) pick = i;
    }
    if (pick < 0) { // every voice busy: steal the oldest, one only the pedal holds first
        uint32_t oldest = UINT32_MAX;
        for (int pass = 0; pass < 2 && pick < 0; ++pass)
            for (int i = 0; i < kk; ++i) {
                const FwMcvSlot* sl = &k->slot[i];
                if ((pass == 0 ? !sl->key_down : 1) && sl->on_order < oldest) oldest = sl->on_order, pick = i;
            }
    }
    slot_start(k, &k->slot[pick], note, vel);
    k->rot = (pick + 1) % kk;
    newest_sounding(k, kk);
}

static void poly_note_off(FwMidiCv* k, int note, int kk) {
    if (kk == 1) {
        FwMcvSlot* sl = &k->slot[0];
        remove_held(k, note);
        if (k->n_held > 0) {
            const int top = k->held[k->n_held - 1];
            if (top != sl->note || !sl->key_down) slot_legato(k, sl, top, sl->vel, 0); // back to the newest held key
        } else if (sl->note == note && sl->key_down) {
            slot_release(k, sl);
        }
        newest_sounding(k, kk);
        return;
    }
    for (int i = 0; i < kk; ++i)
        if (k->slot[i].key_down && k->slot[i].note == note) slot_release(k, &k->slot[i]);
    newest_sounding(k, kk);
}

static void poly_sustain(FwMidiCv* k, int down, int kk) {
    k->sustain = down;
    k->ji_dirty = 1;
    if (down) return;
    for (int i = 0; i < kk; ++i) {
        FwMcvSlot* sl = &k->slot[i];
        if (sl->gate && !sl->key_down) {
            sl->gate = 0;
            sl->off_order = ++k->order;
        }
    }
    newest_sounding(k, kk);
}

static void poly_all_off(FwMidiCv* k) {
    for (int i = 0; i < FW_MAX_CHANNELS; ++i) {
        FwMcvSlot* sl = &k->slot[i];
        if (sl->gate) sl->off_order = ++k->order;
        sl->gate = sl->key_down = 0;
        if (sl->gap_left > 0) sl->target = sl->pend_target, sl->gap_left = 0;
    }
    k->n_held = 0;
    k->ji_dirty = 1;
}

static void remove_held(FwMidiCv* k, int note) {
    int j = 0;
    for (int i = 0; i < k->n_held; ++i)
        if (k->held[i] != note) k->held[j++] = k->held[i];
    k->n_held = j;
}

// The key's pitch in the tuning (12-TET at A = 440: (note - 60) / 12, as
// it always was).
static float note_volts(const FwMidiCv* k, int note) { return k->keys.volts[note]; }

void fw_midi_cv_note_on(FwMidiCv* k, int note, float velocity) {
    if (note < 0 || note > 127) return;
    if (k->keys.degree[note] < 0) return; // a key the tuning leaves unmapped: silent
    int u, kk;
    if (poly_sync(k, &u, &kk) > 1) {
        poly_note_on(k, note, fw_clampf(velocity, 0.0f, 1.0f), kk);
        return;
    }
    const int was_playing = k->n_held > 0;
    remove_held(k, note); // a repeated key moves to the top
    if (k->n_held == FW_MCV_MAX_HELD) remove_held(k, k->held[0]); // drop the oldest
    k->held[k->n_held++] = (uint8_t)note;
    k->vel = fw_clampf(velocity, 0.0f, 1.0f);
    if (!was_playing) k->pitch_now = note_volts(k, note); // no glide from silence
    const int retrig = fw_param_target_value(&k->m.params[FW_MCV_P_RETRIG]) > 0.5f;
    if (!was_playing || retrig) k->trig_remaining = (int)(TRIG_MS * 0.001f * k->m.sample_rate);
    atomic_store_explicit(&k->sounding, note, memory_order_relaxed);
}

void fw_midi_cv_note_off(FwMidiCv* k, int note) {
    int u, kk;
    if (poly_sync(k, &u, &kk) > 1) {
        poly_note_off(k, note, kk);
        return;
    }
    remove_held(k, note);
    atomic_store_explicit(&k->sounding, k->n_held ? k->held[k->n_held - 1] : -1, memory_order_relaxed);
}

void fw_midi_cv_all_off(FwMidiCv* k) {
    poly_all_off(k);
    k->n_held = 0;
    atomic_store_explicit(&k->sounding, -1, memory_order_relaxed);
}

void fw_midi_cv_bend(FwMidiCv* k, float amount) { k->bend = fw_clampf(amount, -1.0f, 1.0f); }

void fw_midi_cv_mod(FwMidiCv* k, float amount) { k->mod = fw_clampf(amount, 0.0f, 1.0f); }

static void kb_process_poly(FwMidiCv* k, int n, int u, int kk);

static void kb_process(FwModule* m, int n) {
    FwMidiCv* k = (FwMidiCv*)m;
    const float sr = m->sample_rate;
    if (fw_tuning_keys_take(&k->keys, fw_tuning_of(m, FW_MCV_IN_TUNING))) k->ji_dirty = 1;
    {
        int u, kk;
        if (poly_sync(k, &u, &kk) > 1) {
            kb_process_poly(k, n, u, kk);
            return;
        }
        for (int p = FW_MCV_P_CHANNELS; p < FW_MCV_NUM_PARAMS; ++p) fw_param_advance(&m->params[p], n);
        for (int j = 0; j < FW_MCV_NUM_OUT; ++j) fw_set_out_channels(m, j, 1);
        for (int s = 0; s < n; ++s) m->out[FW_MCV_OUT_PAN][s] = 0.0f;
    }
    fw_param_advance(&m->params[FW_MCV_P_RETRIG], n);
    const float octave = fw_param_advance(&m->params[FW_MCV_P_OCTAVE], n);
    const float glide = fw_param_advance(&m->params[FW_MCV_P_GLIDE], n);
    const float bend_range = fw_param_advance(&m->params[FW_MCV_P_BEND], n) / 12.0f; // V at full bend

    const int gate = k->n_held > 0;
    const float target = gate ? note_volts(k, k->held[k->n_held - 1]) : k->pitch_now;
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

static void kb_process_poly(FwMidiCv* k, int n, int u, int kk) {
    FwModule* m = &k->m;
    const float sr = m->sample_rate;
    fw_param_advance(&m->params[FW_MCV_P_RETRIG], n);
    const float octave = fw_param_advance(&m->params[FW_MCV_P_OCTAVE], n);
    const float glide = fw_param_advance(&m->params[FW_MCV_P_GLIDE], n);
    const float bend_range = fw_param_advance(&m->params[FW_MCV_P_BEND], n) / 12.0f;
    fw_param_advance(&m->params[FW_MCV_P_CHANNEL], n);
    fw_param_advance(&m->params[FW_MCV_P_CHANNELS], n);
    fw_param_advance(&m->params[FW_MCV_P_ALLOC], n);
    fw_param_advance(&m->params[FW_MCV_P_UNISON], n);
    const float detune_ct = fw_param_advance(&m->params[FW_MCV_P_DETUNE], n);
    const float spread = fw_param_advance(&m->params[FW_MCV_P_SPREAD], n);
    const float c = glide < 0.0005f ? 1.0f : fw_onepole_coeff(glide * 1000.0f / 3.0f, sr);
    const int trig_len = trig_samples(k);

    // The tuning: a sounding voice follows a change of it (its own key's
    // new pitch; the same value when nothing changed).
    for (int i = 0; i < kk; ++i) {
        FwMcvSlot* sl = &k->slot[i];
        if (sl->note >= 0 && sl->gap_left == 0 && k->keys.degree[sl->note] >= 0) sl->target = note_volts(k, sl->note);
    }
    // Adaptive JI: where each held note goes (only when they changed).
    const int ji = k->keys.adaptive && kk > 1;
    if (k->ji_dirty) {
        float cents[FW_MAX_CHANNELS], off[FW_MAX_CHANNELS];
        int idx[FW_MAX_CHANNELS], nh = 0;
        for (int i = 0; i < kk; ++i) {
            FwMcvSlot* sl = &k->slot[i];
            if (ji && sl->gate && sl->note >= 0) {
                cents[nh] = note_volts(k, sl->note) * 1200.0f;
                idx[nh++] = i;
            } else if (!sl->gate) {
                // a released voice keeps where it is (JI off: back to 0)
                if (!ji) sl->ji_target = 0.0f;
            } else {
                sl->ji_target = 0.0f;
            }
        }
        fw_ji_offsets(cents, nh, off);
        for (int j = 0; j < nh; ++j) k->slot[idx[j]].ji_target = off[j];
        k->ji_dirty = 0;
    }
    for (int i = 0; i < kk; ++i)
        if (k->slot[i].ji_snap) {
            if (k->slot[i].gap_left == 0) k->slot[i].ji_now = k->slot[i].ji_target;
            k->slot[i].ji_snap = 0;
        }

    // The wheel and bend: one channel, the same for every voice.
    float bend_v[FW_BLOCK];
    float* o_mod = m->out[FW_MCV_OUT_MOD];
    float* o_bend = m->out[FW_MCV_OUT_BEND];
    for (int s = 0; s < n; ++s) {
        k->bend_now += (k->bend - k->bend_now) * k->bend_coeff;
        k->mod_now += (k->mod - k->mod_now) * k->mod_coeff;
        bend_v[s] = k->bend_now * bend_range;
        o_mod[s] = k->mod_now * 10.0f;
        o_bend[s] = k->bend_now * 5.0f;
    }
    // Unison: voice j of a note at +/-1 across the stack.
    float off_v[FW_MAX_CHANNELS], pan_v[FW_MAX_CHANNELS];
    for (int j = 0; j < u; ++j) {
        const float d = u > 1 ? 2.0f * (float)j / (float)(u - 1) - 1.0f : 0.0f;
        off_v[j] = d * detune_ct * (1.0f / 1200.0f);
        pan_v[j] = d * spread * 5.0f;
    }
    for (int i = 0; i < kk; ++i) {
        FwMcvSlot* sl = &k->slot[i];
        float pitch[FW_BLOCK], gate[FW_BLOCK], trig[FW_BLOCK];
        for (int s = 0; s < n; ++s) {
            float g = sl->gate ? FW_GATE_HIGH_V : 0.0f;
            if (sl->gap_left > 0) {
                g = 0.0f;
                if (--sl->gap_left == 0) {
                    sl->target = sl->pend_target;
                    sl->trig_left = trig_len;
                    sl->ji_now = sl->ji_target; // a new note: where it belongs, at once
                }
            }
            sl->pitch_now += (sl->target - sl->pitch_now) * c;
            pitch[s] = sl->pitch_now + octave + bend_v[s];
            if (sl->ji_now != 0.0f || sl->ji_target != 0.0f) { // (never, with JI off: the pitch as before)
                sl->ji_now += (sl->ji_target - sl->ji_now) * k->ji_coeff;
                if (fabsf(sl->ji_now - sl->ji_target) < 1e-4f) sl->ji_now = sl->ji_target;
                pitch[s] += sl->ji_now * (1.0f / 1200.0f);
            }
            gate[s] = g;
            if (sl->trig_left > 0) {
                trig[s] = FW_GATE_HIGH_V;
                --sl->trig_left;
            } else {
                trig[s] = 0.0f;
            }
        }
        const float vel_v = sl->vel * FW_GATE_HIGH_V;
        for (int j = 0; j < u; ++j) {
            const int ch = i * u + j;
            float* op = fw_out_c(m, FW_MCV_OUT_PITCH, ch);
            float* og = fw_out_c(m, FW_MCV_OUT_GATE, ch);
            float* ot = fw_out_c(m, FW_MCV_OUT_TRIG, ch);
            float* ov = fw_out_c(m, FW_MCV_OUT_VEL, ch);
            float* oa = fw_out_c(m, FW_MCV_OUT_PAN, ch);
            for (int s = 0; s < n; ++s) {
                op[s] = pitch[s] + off_v[j];
                og[s] = gate[s];
                ot[s] = trig[s];
                ov[s] = vel_v;
                oa[s] = pan_v[j];
            }
        }
    }
    const int nch = kk * u;
    fw_set_out_channels(m, FW_MCV_OUT_PITCH, nch);
    fw_set_out_channels(m, FW_MCV_OUT_GATE, nch);
    fw_set_out_channels(m, FW_MCV_OUT_TRIG, nch);
    fw_set_out_channels(m, FW_MCV_OUT_VEL, nch);
    fw_set_out_channels(m, FW_MCV_OUT_PAN, nch);
    fw_set_out_channels(m, FW_MCV_OUT_MOD, 1);
    fw_set_out_channels(m, FW_MCV_OUT_BEND, 1);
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
    d->sustain = s->sustain;
    d->poly_n = s->poly_n, d->poly_u = s->poly_u;
    memcpy(d->slot, s->slot, sizeof d->slot);
    d->rot = s->rot, d->order = s->order;
    d->keys = s->keys;
    d->ji_dirty = 1;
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
        if (e.a == 64) { // sustain pedal: poly only (mono never used it)
            int u, kk;
            if (poly_sync(k, &u, &kk) > 1) poly_sustain(k, e.b >= 64, kk);
            else k->sustain = e.b >= 64;
        }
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
    "MIDI-CV", FW_MCV_NUM_IN, FW_MCV_NUM_OUT, FW_MCV_NUM_PARAMS, k_in, k_out, k_params, kb_reset, kb_process,
    fw_midi_cv_midi, FW_MODF_POLY, kb_carry, 0, 0, "SYNTH", FW_MCV_P_LISTEN, kb_release_all, NULL, NULL,
};

void fw_midi_cv_init(FwMidiCv* k, const char* label, float sample_rate) {
    atomic_init(&k->sounding, -1);
    k->bend_coeff = fw_onepole_coeff(BEND_SMOOTH_MS, sample_rate);
    k->mod_coeff = fw_onepole_coeff(MOD_SMOOTH_MS, sample_rate);
    k->ji_coeff = fw_onepole_coeff(FW_JI_GLIDE_MS / 3.0f, sample_rate); // ~FW_JI_GLIDE_MS to arrive
    fw_tuning_keys_init(&k->keys);
    fw_module_init(&k->m, &fw_midi_cv_class, label, sample_rate);
    for (int j = 0; j < FW_MCV_NUM_OUT; ++j)
        if (j != FW_MCV_OUT_MOD && j != FW_MCV_OUT_BEND) fw_module_poly_out(&k->m, j, k->poly[j]);
}

int fw_midi_cv_sounding(const FwMidiCv* k) {
    return atomic_load_explicit(&((FwMidiCv*)k)->sounding, memory_order_relaxed);
}
