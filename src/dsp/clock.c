#include "dsp/clock.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "midi/midi.h"

#define TRIG_MS 2.0f
#define LOCK_GAIN 0.25   // fraction of the phase error corrected per tick
#define LOCK_SNAP 0.25   // beats: further off than this, jump instead

static const FwPortDesc k_out[FW_CLOCK_NUM_OUT] = {
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
    {"run", FW_PORT_GATE, 0.0f, 0},
    {"accent", FW_PORT_CV, 0.0f, 0},
    {"16th", FW_PORT_GATE, 0.0f, 0},
};
static const FwParamDesc k_params[FW_CLOCK_NUM_PARAMS] = {
    {"RUN", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"BPM", "bpm", 40.0f, 240.0f, 124.0f, FW_CURVE_STEP, 0.0f},
    {"MIDI SYNC", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
};

static float bits_float(unsigned u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static unsigned float_bits(float f) {
    unsigned u;
    memcpy(&u, &f, sizeof u);
    return u;
}

static double ext_bpm(const FwClock* c) {
    const double period = fw_tempo_period(&c->tempo); // samples per tick
    return period > 0.0 ? 60.0 * c->m.sample_rate / (period * FW_CLOCK_PPQN) : 0.0;
}

static void publish(FwClock* c) {
    const int st = !c->ext_active ? FW_CLOCK_EXT_OFF : (c->ext_running ? FW_CLOCK_EXT_RUNNING : FW_CLOCK_EXT_STOPPED);
    atomic_store_explicit(&c->ext_state, st, memory_order_relaxed);
    atomic_store_explicit(&c->ext_bpm_bits, float_bits((float)ext_bpm(c)), memory_order_relaxed);
}

static void clock_reset(FwModule* m) {
    FwClock* c = (FwClock*)m;
    c->running = 0;
    c->phase = 0.0;
    c->acc16 = 0;
    c->beat = 0;
    c->trig_remaining = 0;
    c->trig16_remaining = 0;
    c->sub = 0;
    c->reset_remaining = 0;
    c->accent = FW_CLOCK_ACCENT_DOWNBEAT;
    c->now = 0;
    c->ext_active = c->ext_running = c->ext_armed = 0;
    c->ext_last = 0;
    c->ext_ticks = 0;
    c->ext_pos = 0.0;
    c->ext_fired = 0;
    c->ext_fired16 = 0;
    fw_tempo_reset(&c->tempo);
    publish(c);
}

static void fire16(FwClock* c) { c->trig16_remaining = (int)(TRIG_MS * 0.001f * c->m.sample_rate); }

static void fire(FwClock* c) {
    c->accent = c->beat == 0 ? FW_CLOCK_ACCENT_DOWNBEAT : FW_CLOCK_ACCENT_BEAT;
    c->trig_remaining = (int)(TRIG_MS * 0.001f * c->m.sample_rate);
    c->beat = (c->beat + 1) & 3;
    atomic_fetch_add_explicit(&c->beats, 1u, memory_order_relaxed);
    fire16(c); // every beat is also a sixteenth
}

unsigned fw_clock_beats(const FwClock* c) { return atomic_load_explicit(&((FwClock*)c)->beats, memory_order_relaxed); }

static void ext_take_over(FwClock* c) {
    if (!c->ext_active) {
        c->ext_active = 1;
        c->ext_running = 0;
        c->running = 0; // internal transport parked
    }
}

void fw_clock_ext_tick(FwClock* c) {
    ext_take_over(c);
    fw_tempo_tick(&c->tempo, (double)c->now);
    c->ext_last = c->now;
    if (c->ext_armed) { // first tick after Start: the downbeat, right here
        c->ext_armed = 0;
        c->ext_running = 1;
        c->ext_ticks = 0;
        c->ext_pos = 0.0;
        c->ext_fired = 0;
        c->ext_fired16 = 0;
        c->beat = 0;
        fire(c);
        c->reset_remaining = c->trig_remaining;
    } else if (c->ext_running) {
        ++c->ext_ticks;
        const double target = (double)c->ext_ticks / FW_CLOCK_PPQN;
        const double err = target - c->ext_pos;
        c->ext_pos += fabs(err) > LOCK_SNAP ? err : LOCK_GAIN * err;
    }
    publish(c);
}

void fw_clock_ext_start(FwClock* c) {
    ext_take_over(c);
    c->ext_armed = 1;
    c->ext_running = 0;
    c->ext_last = c->now;
    publish(c);
}

void fw_clock_ext_stop(FwClock* c) {
    ext_take_over(c);
    c->ext_running = 0;
    c->ext_armed = 0;
    c->ext_last = c->now;
    publish(c);
}

void fw_clock_ext_continue(FwClock* c) {
    ext_take_over(c);
    c->ext_armed = 0;
    c->ext_running = 1;
    c->ext_last = c->now;
    publish(c);
}

void fw_clock_ext_release(FwClock* c) {
    c->ext_active = c->ext_running = c->ext_armed = 0;
    c->running = 0; // internal restarts on a downbeat if RUN is on
    fw_tempo_reset(&c->tempo);
    publish(c);
}

// Patch loaded while playing: keep the transport (internal or MIDI clock),
// its phase and the tracked tempo.
static void clock_carry(FwModule* to, const FwModule* from) {
    FwClock* d = (FwClock*)to;
    const FwClock* s = (const FwClock*)from;
    d->running = s->running;
    d->phase = s->phase;
    d->acc16 = s->acc16;
    d->beat = s->beat;
    d->accent = s->accent;
    d->now = s->now;
    d->ext_active = s->ext_active;
    d->ext_running = s->ext_running;
    d->ext_armed = s->ext_armed;
    d->ext_last = s->ext_last;
    d->ext_ticks = s->ext_ticks;
    d->ext_pos = s->ext_pos;
    d->ext_fired = s->ext_fired;
    d->ext_fired16 = s->ext_fired16;
    d->sub = s->sub;
    d->tempo = s->tempo;
    publish(d);
}

int fw_clock_midi(FwModule* m, const FwMidiMsg* msg) {
    FwClock* c = (FwClock*)m;
    if (fw_param_target_value(&m->params[FW_CLOCK_P_SYNC]) < 0.5f) return 0;
    switch (msg->status) {
    case 0xF8: fw_clock_ext_tick(c); break;
    case 0xFA: fw_clock_ext_start(c); break;
    case 0xFB: fw_clock_ext_continue(c); break;
    case 0xFC: fw_clock_ext_stop(c); break;
    default: break;
    }
    return 0;
}

// Pulses and gates of one sample.
static void outputs(FwClock* c, int s, int running) {
    float* o = c->m.out[FW_CLOCK_OUT_CLOCK];
    if (c->trig_remaining > 0) {
        o[s] = FW_GATE_HIGH_V;
        --c->trig_remaining;
    } else {
        o[s] = 0.0f;
    }
    float* r = c->m.out[FW_CLOCK_OUT_RESET];
    if (c->reset_remaining > 0) {
        r[s] = FW_GATE_HIGH_V;
        --c->reset_remaining;
    } else {
        r[s] = 0.0f;
    }
    float* q = c->m.out[FW_CLOCK_OUT_16TH];
    if (c->trig16_remaining > 0) {
        q[s] = FW_GATE_HIGH_V;
        --c->trig16_remaining;
    } else {
        q[s] = 0.0f;
    }
    c->m.out[FW_CLOCK_OUT_RUN][s] = running ? FW_GATE_HIGH_V : 0.0f;
    c->m.out[FW_CLOCK_OUT_ACCENT][s] = c->accent;
}

static void clock_process(FwModule* m, int n) {
    FwClock* c = (FwClock*)m;
    const int run = fw_param_advance(&m->params[FW_CLOCK_P_RUN], n) > 0.5f;
    const float bpm_knob = fw_param_advance(&m->params[FW_CLOCK_P_BPM], n);
    const int sync = fw_param_advance(&m->params[FW_CLOCK_P_SYNC], n) > 0.5f;

    if (c->ext_active && (!sync || (double)(c->now - c->ext_last) > FW_CLOCK_EXT_TIMEOUT_S * m->sample_rate))
        fw_clock_ext_release(c); // the clock went away, or sync was switched off

    if (c->ext_active) {
        const double bpm = ext_bpm(c) > 0.0 ? ext_bpm(c) : bpm_knob;
        const double inc = bpm / 60.0 / m->sample_rate;
        // Between ticks the beat runs on at the tracked tempo, but only for a
        // few tick periods: if the ticks stop, so do the beats.
        const double tick_len = 60.0 * m->sample_rate / (bpm * FW_CLOCK_PPQN);
        for (int s = 0; s < n; ++s) {
            if (c->ext_running && (double)(c->now + s - c->ext_last) < 3.0 * tick_len) {
                c->ext_pos += inc;
                const int64_t b = (int64_t)floor(c->ext_pos);
                const int64_t q = (int64_t)floor(c->ext_pos * 4.0);
                if (b > c->ext_fired) {
                    c->ext_fired = b;
                    c->ext_fired16 = 4 * b;
                    c->beat = (int)(b & 3);
                    fire(c);
                } else if (q > c->ext_fired16) {
                    c->ext_fired16 = q;
                    fire16(c);
                }
            }
            outputs(c, s, c->ext_running);
        }
        c->now += n;
        return;
    }

    // Internal timing in whole numbers: BPM is a whole number (a step param)
    // and so is the sample rate, so 16ths fall on exact samples forever.
    const int64_t step = (int64_t)lroundf(bpm_knob) * 4;
    const int64_t den = (int64_t)lroundf(60.0f * m->sample_rate);
    if (run && !c->running) { // start: downbeat now
        c->phase = 0.0;
        c->acc16 = -step; // this sample is the downbeat: the count starts after it
        c->sub = 0;
        c->beat = 0;
        fire(c);
        c->reset_remaining = c->trig_remaining;
    }
    c->running = run;

    for (int s = 0; s < n; ++s) {
        if (run) {
            c->acc16 += step;
            if (c->acc16 >= den) {
                c->acc16 -= den;
                if (++c->sub == 4) {
                    c->sub = 0;
                    fire(c); // a beat (and its 16th)
                } else {
                    fire16(c);
                }
            }
            c->phase = ((double)c->sub + (double)(c->acc16 > 0 ? c->acc16 : 0) / (double)den) * 0.25;
        }
        outputs(c, s, run);
    }
    c->now += n;
}

const FwModuleClass fw_clock_class = {
    "CLOCK", FW_CLOCK_NUM_IN, FW_CLOCK_NUM_OUT, FW_CLOCK_NUM_PARAMS, NULL, k_out, k_params, clock_reset,
    clock_process, fw_clock_midi, 0, clock_carry, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_clock_init(FwClock* c, const char* label, float sample_rate) {
    atomic_init(&c->ext_state, FW_CLOCK_EXT_OFF);
    atomic_init(&c->ext_bpm_bits, 0u);
    fw_module_init(&c->m, &fw_clock_class, label, sample_rate);
}

int fw_clock_ext_state(const FwClock* c) {
    return atomic_load_explicit(&((FwClock*)c)->ext_state, memory_order_relaxed);
}

float fw_clock_ext_bpm(const FwClock* c) {
    return bits_float(atomic_load_explicit(&((FwClock*)c)->ext_bpm_bits, memory_order_relaxed));
}
