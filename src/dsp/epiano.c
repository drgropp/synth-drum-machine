#include "dsp/epiano.h"
#include "dsp/tuning_mod.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "midi/midi.h"

static const FwPortDesc k_in[FW_EP_NUM_IN] = {
    {"tuning", FW_PORT_CV, 0.0f, 0},
};
static const FwPortDesc k_out[FW_EP_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_EP_NUM_PARAMS] = {
    {"MODEL", "|REED|TINE", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"TONE", "", 0.0f, 1.0f, 0.65f, FW_CURVE_LINEAR, 20.0f},
    {"DRIVE", "", 0.0f, 1.0f, 0.3f, FW_CURVE_LINEAR, 20.0f},
    {"DECAY", "", 0.0f, 1.0f, 0.43f, FW_CURVE_LINEAR, 20.0f},
    {"HAMMER", "", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 20.0f},
    {"SPREAD", "", 0.0f, 1.0f, 0.2f, FW_CURVE_LINEAR, 20.0f},
    {"TREM RATE", "Hz", 0.5f, 9.0f, 4.5f, FW_CURVE_EXP, 20.0f},
    {"TREM DEPTH", "", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"LEVEL", "", 0.0f, 1.0f, 0.7f, FW_CURVE_LINEAR, 20.0f},
    {"CHANNEL", "ch", 0.0f, 16.0f, 0.0f, FW_CURVE_STEP, 0.0f}, // 0 = any
    {"LISTEN", "|PLAY|OWN", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"BEND", "st", 0.0f, 12.0f, 2.0f, FW_CURVE_STEP, 0.0f},
    {"MOD DEST", "|TREM DEPTH|DRIVE|TONE|VIBRATO", 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

#define OUT_GAIN 8.0f // volts for a full-scale voice at LEVEL 1

static float knob(const FwEpiano* e, int i) { return fw_param_target_value(&e->m.params[i]); }

const FwEpModel* fw_epiano_model(const FwEpiano* e) {
    return knob(e, FW_EP_P_MODEL) > 0.5f ? &fw_ep_model_tine : &fw_ep_model_reed;
}

float fw_epiano_key_cents(int note, float spread) {
    uint32_t h = (uint32_t)note * 2654435761u ^ 0x9E3779B9u; // stable per key
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    const float u = (float)(h & 0xFFFFu) / 65535.0f * 2.0f - 1.0f;
    return spread * 12.0f * u;
}

int fw_epiano_voices(const FwEpiano* e) { return atomic_load_explicit(&((FwEpiano*)e)->ui_voices, memory_order_relaxed); }

// ---------------------------------------------------------------- voices

static float energy(const FwEpSlot* s) {
    float sum = fabsf(s->v.noise);
    for (int k = 0; k < s->v.n_modes; ++k) sum += s->v.amp[k] * sqrtf(s->v.re[k] * s->v.re[k] + s->v.im[k] * s->v.im[k]);
    return sum;
}

static void damp(FwEpSlot* s) {
    if (s->damped) return;
    s->damped = 1;
    for (int k = 0; k < s->v.n_modes; ++k) s->v.r[k] = s->v.r_damp[k];
}

static void fade_out(FwEpiano* e, FwEpSlot* s) {
    e->ji_dirty = 1;
    s->fading = 1;
    s->fade = 0.0f;
    s->fade_step = 1.0f / (FW_EP_STEAL_MS * 0.001f * 2.0f * e->m.sample_rate);
}

static int count_notes(const FwEpiano* e) {
    int n = 0;
    for (int i = 0; i < FW_EP_SLOTS; ++i) n += e->slot[i].active && !e->slot[i].fading;
    return n;
}

// The voice to give up: a released one (the quietest), else the oldest.
static void steal(FwEpiano* e) {
    FwEpSlot* best = NULL;
    float best_e = 0.0f;
    for (int i = 0; i < FW_EP_SLOTS; ++i) {
        FwEpSlot* s = &e->slot[i];
        if (!s->active || s->fading || s->held || s->sustained) continue;
        const float en = energy(s);
        if (!best || en < best_e) best = s, best_e = en;
    }
    if (!best)
        for (int i = 0; i < FW_EP_SLOTS; ++i) {
            FwEpSlot* s = &e->slot[i];
            if (s->active && !s->fading && (!best || s->age < best->age)) best = s;
        }
    if (best) fade_out(e, best);
}

static FwEpSlot* free_slot(FwEpiano* e) {
    FwEpSlot* quietest = NULL;
    for (int i = 0; i < FW_EP_SLOTS; ++i) {
        FwEpSlot* s = &e->slot[i];
        if (!s->active) return s;
        if (s->fading && (!quietest || s->fade > quietest->fade)) quietest = s; // the furthest into its fade
    }
    return quietest; // every slot busy: reuse a voice that is nearly gone
}

void fw_epiano_note_on(FwEpiano* e, int note, int velocity) {
    if (velocity <= 0) {
        fw_epiano_note_off(e, note);
        return;
    }
    note = note < 0 ? 0 : note > 127 ? 127 : note;
    if (e->keys.degree[note] < 0) return; // a key the tuning leaves unmapped: silent
    for (int i = 0; i < FW_EP_SLOTS; ++i) { // the same key again: the old strike fades as the new one starts
        FwEpSlot* s = &e->slot[i];
        if (s->active && !s->fading && s->note == note) fade_out(e, s);
    }
    if (count_notes(e) >= FW_EP_VOICES) steal(e);
    FwEpSlot* s = free_slot(e);
    const FwEpParams p = {2.0f * e->m.sample_rate,        knob(e, FW_EP_P_TONE),   knob(e, FW_EP_P_DRIVE),
                          knob(e, FW_EP_P_DECAY),         knob(e, FW_EP_P_HAMMER), knob(e, FW_EP_P_SPREAD)};
    const float cents = fw_epiano_key_cents(note, p.spread);
    const float freq = e->keys.standard ? 440.0f * exp2f(((float)(note - 69) + cents * 0.01f) / 12.0f)
                                        : FW_C4_HZ * exp2f(e->keys.volts[note] + cents * (1.0f / 1200.0f));
    memset(s, 0, sizeof *s);
    s->model = fw_epiano_model(e);
    s->model->strike(&s->v, &p, freq, (float)velocity / 127.0f);
    s->v.rng = 0x1234567u + (uint32_t)note * 7919u + e->next_age;
    s->active = 1;
    s->held = 1;
    s->note = note;
    s->age = e->next_age++;
    s->ji_snap = 1;
    e->ji_dirty = 1;
    atomic_fetch_add_explicit(&e->ui_notes, 1u, memory_order_relaxed);
}

void fw_epiano_note_off(FwEpiano* e, int note) {
    for (int i = 0; i < FW_EP_SLOTS; ++i) {
        FwEpSlot* s = &e->slot[i];
        if (!s->active || s->fading || s->note != note || !s->held) continue;
        s->held = 0;
        e->ji_dirty = 1;
        if (e->pedal) s->sustained = 1;
        else damp(s);
    }
}

void fw_epiano_sustain(FwEpiano* e, int down) {
    e->pedal = down;
    e->ji_dirty = 1;
    if (down) return;
    for (int i = 0; i < FW_EP_SLOTS; ++i) {
        FwEpSlot* s = &e->slot[i];
        if (s->active && s->sustained && !s->held) {
            s->sustained = 0;
            damp(s);
        }
    }
}

void fw_epiano_release_all(FwEpiano* e) {
    e->pedal = 0;
    e->ji_dirty = 1;
    for (int i = 0; i < FW_EP_SLOTS; ++i) {
        FwEpSlot* s = &e->slot[i];
        if (!s->active) continue;
        s->held = s->sustained = 0;
        damp(s);
    }
}

void fw_epiano_bend(FwEpiano* e, float amount) { e->bend = fw_clampf(amount, -1.0f, 1.0f); }
void fw_epiano_mod(FwEpiano* e, float amount) { e->mod = fw_clampf(amount, 0.0f, 1.0f); }

void fw_epiano_reset_controllers(FwEpiano* e) {
    e->bend = 0.0f; // the smoothed values glide back: no step
    e->mod = 0.0f;
    fw_epiano_sustain(e, 0);
}

int fw_epiano_midi(FwModule* m, const FwMidiMsg* msg) {
    FwEpiano* e = (FwEpiano*)m;
    const FwMidiEvent ev = fw_midi_decode(*msg);
    const int ch = (int)lroundf(knob(e, FW_EP_P_CHANNEL));
    if (ch != 0 && ev.channel != ch) return 0;
    switch (ev.type) {
    case FW_MIDI_EV_NOTE_ON: fw_epiano_note_on(e, ev.a, ev.b); break;
    case FW_MIDI_EV_NOTE_OFF: fw_epiano_note_off(e, ev.a); break;
    case FW_MIDI_EV_BEND: fw_epiano_bend(e, ev.bend); break;
    case FW_MIDI_EV_CC:
        if (ev.a == 1) fw_epiano_mod(e, (float)ev.b / 127.0f);
        else if (ev.a == 121) fw_epiano_reset_controllers(e);
        else if (ev.a == 64) fw_epiano_sustain(e, ev.b >= 64);
        else if (ev.a == 120) fw_epiano_release_all(e);
        else if (ev.a == 123)
            for (int i = 0; i < FW_EP_SLOTS; ++i)
                if (e->slot[i].active && e->slot[i].held) fw_epiano_note_off(e, e->slot[i].note);
        break;
    default: break;
    }
    return 0;
}

// Per chunk of FW_EP_CHUNK samples: the pitch ratio (bend, vibrato) and the
// mod wheel's drive factor for each model.
typedef struct {
    float ji_c; // adaptive JI glide, per chunk
    float ratio[FW_BLOCK / FW_EP_CHUNK + 1];
    float drive_f[2][FW_BLOCK / FW_EP_CHUNK + 1]; // [REED, TINE]
} EpControl;

// Retune a voice's modes to `ratio` and set its live drive (phases carry on:
// a bend is a glide, never a step).
static void voice_controls(FwEpSlot* s, float ratio, float f) {
    FwEpVoice* v = &s->v;
    if (ratio != v->ratio) {
        for (int k = 0; k < v->n_modes; ++k) {
            const float w = v->w[k] * ratio;
            v->c[k] = cosf(w);
            v->s[k] = sinf(w);
        }
        v->ratio = ratio;
    }
    v->drive = v->drive0 * f;
    float norm = v->norm0;
    if (f != 1.0f) norm *= powf(f, -s->model->norm_exp);
    if (s->model->derivative) norm /= ratio; // a coil reads the rate of change: the same level bent up or down
    v->norm = norm;
}

// One voice, n2 samples at the 2x rate, added into out.
static void render_slot(FwEpSlot* s, float* out, int n2, const EpControl* ctl) {
    FwEpVoice* v = &s->v;
    const int nm = v->n_modes;
    const int tine = s->model == &fw_ep_model_tine;
    for (int i = 0, c = 0, chunk_end = 0; i < n2; ++i) {
        if (i == chunk_end) { // a new chunk: pitch and drive for it
            float ratio = ctl->ratio[c];
            if (s->ji_now != 0.0f || s->ji_target != 0.0f) { // (never with JI off: the ratio as before)
                s->ji_now += (s->ji_target - s->ji_now) * ctl->ji_c;
                if (fabsf(s->ji_now - s->ji_target) < 1e-4f) s->ji_now = s->ji_target;
                ratio *= exp2f(s->ji_now * (1.0f / 1200.0f));
            }
            voice_controls(s, ratio, ctl->drive_f[tine][c]);
            ++c;
            chunk_end += 2 * FW_EP_CHUNK;
        }
        float x = 0.0f;
        for (int k = 0; k < nm; ++k) {
            const float re = v->re[k], im = v->im[k];
            const float nr = (re * v->c[k] - im * v->s[k]) * v->r[k];
            const float ni = (re * v->s[k] + im * v->c[k]) * v->r[k];
            v->re[k] = nr;
            v->im[k] = ni;
            x += v->amp[k] * ni;
        }
        if (v->onset < 1.0f) { // the hammer still pressing: a raised-cosine onset
            x *= 0.5f - 0.5f * cosf(FW_PI * v->onset);
            v->onset += v->onset_step;
        }
        float y = s->model->pickup(v, x);
        if (v->noise > 1e-6f) {
            v->rng ^= v->rng << 13;
            v->rng ^= v->rng >> 17;
            v->rng ^= v->rng << 5;
            const float white = (float)(int32_t)v->rng * (1.0f / 2147483648.0f);
            v->noise_lp += v->noise_coef * (white * v->noise - v->noise_lp);
            v->noise *= v->noise_decay;
        } else if (v->noise_lp != 0.0f) {
            v->noise_lp *= 0.99f;
            if (fabsf(v->noise_lp) < 1e-9f) v->noise_lp = 0.0f; // no denormals
        }
        y = fw_ep_voice(v, y + v->noise_lp); // the model's voicing (pickup circuit, amp)
        if (fabsf(v->lp_z) < 1e-20f) v->lp_z = v->eq_z1 = v->eq_z2 = 0.0f; // no denormals
        if (s->fading) {
            y *= 0.5f + 0.5f * cosf(FW_PI * fw_minf(s->fade, 1.0f));
            s->fade += s->fade_step;
            if (s->fade >= 1.0f) {
                s->active = 0;
                return;
            }
        }
        out[i] += y;
    }
}

static void ep_reset(FwModule* m) {
    FwEpiano* e = (FwEpiano*)m;
    memset(e->slot, 0, sizeof e->slot);
    e->pedal = 0;
    fw_os_init(&e->os);
    e->tone_z = e->dc_x1 = e->dc_y1 = e->dc_x2 = e->dc_y2 = 0.0f;
    e->dc_r = expf(-2.0f * FW_PI * 5.0f / m->sample_rate);
    e->trem_phase = 0.0f;
    e->bend = e->bend_now = e->mod = e->mod_now = 0.0f;
    e->bend_coeff = fw_onepole_coeff(FW_EP_BEND_MS, m->sample_rate);
    e->mod_coeff = fw_onepole_coeff(FW_EP_MOD_MS, m->sample_rate);
    atomic_store_explicit(&e->ui_voices, 0, memory_order_relaxed);
}

static void ep_process(FwModule* m, int n) {
    FwEpiano* e = (FwEpiano*)m;
    for (int i = 0; i <= FW_EP_P_SPREAD; ++i) fw_param_advance(&m->params[i], n);
    const float rate = fw_param_advance(&m->params[FW_EP_P_TREM_RATE], n);
    fw_param_advance(&m->params[FW_EP_P_CHANNEL], n);
    fw_param_advance(&m->params[FW_EP_P_LISTEN], n);
    const float range = fw_param_advance(&m->params[FW_EP_P_BEND], n);
    const int dest = (int)lroundf(fw_param_advance(&m->params[FW_EP_P_MOD_DEST], n));
    const int tine = knob(e, FW_EP_P_MODEL) > 0.5f;
    const float tone = m->params[FW_EP_P_TONE].value;
    const float fc = fminf(900.0f * powf(20.0f, tone), 0.45f * m->sample_rate);
    const float g = tanf(FW_PI * fc / m->sample_rate);
    float G = g / (1.0f + g);
    const float dphase = rate / m->sample_rate;

    // The controllers, smoothed per sample; the voices follow per chunk.
    float modv[FW_BLOCK];
    EpControl ctl;
    ctl.ji_c = 1.0f - expf(-(float)FW_EP_CHUNK / (FW_JI_GLIDE_MS / 3.0f * 0.001f * m->sample_rate));
    if (fw_tuning_keys_take(&e->keys, fw_tuning_of(m, FW_EP_IN_TUNING))) e->ji_dirty = 1;
    if (e->ji_dirty) { // adaptive JI: where each held note goes
        float cents[FW_EP_SLOTS], off[FW_EP_SLOTS];
        int idx[FW_EP_SLOTS], nh = 0;
        for (int i = 0; i < FW_EP_SLOTS; ++i) {
            FwEpSlot* s = &e->slot[i];
            const int chord = s->active && !s->fading && (s->held || s->sustained);
            if (e->keys.adaptive && chord) cents[nh] = e->keys.volts[s->note] * 1200.0f, idx[nh++] = i;
            else if (!e->keys.adaptive) s->ji_target = 0.0f; // (released ones keep theirs while JI is on)
        }
        fw_ji_offsets(cents, nh, off);
        for (int j = 0; j < nh; ++j) e->slot[idx[j]].ji_target = off[j];
        e->ji_dirty = 0;
    }
    for (int i = 0; i < FW_EP_SLOTS; ++i)
        if (e->slot[i].ji_snap) e->slot[i].ji_now = e->slot[i].ji_target, e->slot[i].ji_snap = 0;
    const float drive_knob = m->params[FW_EP_P_DRIVE].value;
    for (int s = 0; s < n; ++s) {
        e->bend_now += (e->bend - e->bend_now) * e->bend_coeff;
        e->mod_now += (e->mod - e->mod_now) * e->mod_coeff;
        if (fabsf(e->bend_now) < 1e-9f && e->bend == 0.0f) e->bend_now = 0.0f; // settle exactly (no denormals)
        if (e->mod_now < 1e-9f && e->mod == 0.0f) e->mod_now = 0.0f;
        modv[s] = e->mod_now;
        if (s % FW_EP_CHUNK == 0) {
            const int c = s / FW_EP_CHUNK;
            float semis = e->bend_now * range;
            if (dest == FW_EP_MOD_VIBRATO && e->mod_now > 0.0f) {
                float ph = e->trem_phase + dphase * (float)s;
                ph -= floorf(ph);
                semis += FW_EP_VIBRATO_ST * e->mod_now * sinf(2.0f * FW_PI * ph);
            }
            ctl.ratio[c] = semis == 0.0f ? 1.0f : exp2f(semis / 12.0f);
            for (int k = 0; k < 2; ++k) {
                const FwEpModel* md = k ? &fw_ep_model_tine : &fw_ep_model_reed;
                ctl.drive_f[k][c] = dest == FW_EP_MOD_DRIVE && e->mod_now > 0.0f
                                        ? md->drive_k(fminf(1.0f, drive_knob + e->mod_now)) / md->drive_k(drive_knob)
                                        : 1.0f;
            }
        }
    }

    float buf2[2 * FW_BLOCK];
    memset(buf2, 0, sizeof(float) * (size_t)(2 * n));
    int sounding = 0;
    for (int i = 0; i < FW_EP_SLOTS; ++i) {
        FwEpSlot* s = &e->slot[i];
        if (!s->active) continue;
        render_slot(s, buf2, 2 * n, &ctl);
        if (s->active && !s->fading && energy(s) < 3e-5f) s->active = 0; // rung out
        sounding += s->active && !s->fading;
    }
    atomic_store_explicit(&e->ui_voices, sounding, memory_order_relaxed);

    float* L = m->out[FW_EP_OUT_L];
    float* R = m->out[FW_EP_OUT_R];
    for (int s = 0; s < n; ++s) {
        if (dest == FW_EP_MOD_TONE && modv[s] > 0.0f) { // the wheel opens TONE on top of the knob
            const float fm = fminf(900.0f * powf(20.0f, fminf(1.0f, tone + modv[s])), 0.45f * m->sample_rate);
            const float gm = tanf(FW_PI * fm / m->sample_rate);
            G = gm / (1.0f + gm);
        } else if (dest == FW_EP_MOD_TONE) {
            G = g / (1.0f + g);
        }
        float x = e->oversample ? fw_os_down(&e->os, &buf2[2 * s]) : buf2[2 * s];
        const float v = (x - e->tone_z) * G; // TONE: one-pole lowpass (TPT)
        x = v + e->tone_z;
        e->tone_z = fabsf(x + v) < 1e-20f ? 0.0f : x + v;
        // DC blocker, two stages (12 dB / octave below 5 Hz): the pickups'
        // asymmetry makes a DC that dies away with the notes; one stage lets
        // its slow decay through.
        const float y1 = x - e->dc_x1 + e->dc_r * e->dc_y1;
        e->dc_x1 = x;
        e->dc_y1 = y1;
        const float y = y1 - e->dc_x2 + e->dc_r * e->dc_y2;
        e->dc_x2 = y1;
        e->dc_y2 = fabsf(y) < 1e-20f ? 0.0f : y;
        float depth = fw_param_next(&m->params[FW_EP_P_TREM_DEPTH]);
        if (dest == FW_EP_MOD_TREM) depth = fminf(1.0f, depth + modv[s]);
        const float level = fw_param_next(&m->params[FW_EP_P_LEVEL]) * OUT_GAIN;
        e->trem_phase += dphase;
        if (e->trem_phase >= 1.0f) e->trem_phase -= 1.0f;
        const float lfo = sinf(2.0f * FW_PI * e->trem_phase);
        if (tine) { // auto-pan, equal power, centre = unity on both sides
            const float th = 0.25f * FW_PI * (1.0f + depth * lfo);
            L[s] = y * level * 1.41421356f * cosf(th);
            R[s] = y * level * 1.41421356f * sinf(th);
        } else { // level tremolo
            const float gtr = 1.0f - depth * 0.5f * (1.0f - lfo);
            L[s] = R[s] = y * level * gtr;
        }
    }
}

static void ep_carry(FwModule* to, const FwModule* from) {
    FwEpiano* d = (FwEpiano*)to;
    const FwEpiano* s = (const FwEpiano*)from;
    memcpy(d->slot, s->slot, sizeof d->slot);
    d->next_age = s->next_age;
    d->pedal = s->pedal;
    d->os = s->os;
    d->tone_z = s->tone_z, d->dc_x1 = s->dc_x1, d->dc_y1 = s->dc_y1, d->trem_phase = s->trem_phase;
    d->dc_x2 = s->dc_x2, d->dc_y2 = s->dc_y2;
    d->bend = s->bend, d->bend_now = s->bend_now, d->mod = s->mod, d->mod_now = s->mod_now;
    d->keys = s->keys;
    d->ji_dirty = 1;
}

// PLAY switched away: let go of the notes, and of the bend and the wheel
// (gliding back), so nothing is left bent when PLAY comes back.
static void ep_release_all(FwModule* m) {
    fw_epiano_release_all((FwEpiano*)m);
    fw_epiano_reset_controllers((FwEpiano*)m);
}

const FwModuleClass fw_epiano_class = {
    "EPIANO", FW_EP_NUM_IN, FW_EP_NUM_OUT, FW_EP_NUM_PARAMS, k_in, k_out, k_params, ep_reset, ep_process, fw_epiano_midi, 0,
    ep_carry, 0, 0, "EPIANO", FW_EP_P_LISTEN, ep_release_all, NULL, NULL,
};

void fw_epiano_init(FwEpiano* e, const char* label, float sample_rate) {
    e->next_age = 0;
    e->oversample = 1;
    atomic_init(&e->ui_voices, 0);
    atomic_init(&e->ui_notes, 0u);
    fw_tuning_keys_init(&e->keys);
    e->ji_dirty = 1;
    fw_module_init(&e->m, &fw_epiano_class, label, sample_rate);
}
