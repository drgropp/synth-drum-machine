#include "dsp/vco.h"

#include <math.h>

#include "dsp/blep.h"
#include "dsp/dsp_math.h"
#include "dsp/polyblep.h"
#include "dsp/quality.h"

#define DRIFT_SPEED_HZ 0.35f
#define MAX_DT 0.45f // keep the BLEP kernels from overlapping too much

static const FwPortDesc k_in[FW_VCO_NUM_IN] = {
    {"pitch", FW_PORT_PITCH, 0.0f, 0},
    {"fm", FW_PORT_CV, 0.0f, 0},
    {"pwm", FW_PORT_CV, 0.0f, 0},
    {"sync", FW_PORT_AUDIO, 0.0f, 0},
    {"soft", FW_PORT_AUDIO, 0.0f, 0},
    {"lin", FW_PORT_CV, 0.0f, 0},
    {"gate", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_VCO_NUM_OUT] = {
    {"saw", FW_PORT_AUDIO, 0.0f, 0},
    {"pulse", FW_PORT_AUDIO, 0.0f, 0},
    {"tri", FW_PORT_AUDIO, 0.0f, 0},
    {"sine", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_VCO_NUM_PARAMS] = {
    {"COARSE", "st", -24.0f, 24.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"FINE", "ct", -100.0f, 100.0f, 0.0f, FW_CURVE_LINEAR, 20.0f},
    {"PW", "%", 0.05f, 0.95f, 0.5f, FW_CURVE_LINEAR, 15.0f},
    {"PWM", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_LINEAR, 15.0f},
    {"FM", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_SQUARE, 15.0f},
    {"DRIFT", "ct", 0.0f, 20.0f, 3.0f, FW_CURVE_SQUARE, 50.0f},
    {"LIN FM", "%", 0.0f, 1.0f, 0.0f, FW_CURVE_SQUARE, 15.0f},
    FW_ANALOG_PARAM,
};

// ANALOG at full (dsp/analog.h). Fixed parts, linear in the knob (each
// scaled by a fixed random -1..1):
#define AN_TUNE_CT 12.0f     // tuning offset
#define AN_SCALE 0.008f      // 1 V/oct scale error (0.8%: 10 cents an octave)
#define AN_PW 0.06f          // pulse width offset
// ... and by fw_analog_curve (15%: 8.5%, 50%: 41%):
#define AN_WANDER_CT 20.0f   // slow drift + flutter, peak
#define AN_NOTE_CT 10.0f     // per-note scatter, +/-

static void voice_reset(FwVcoVoice* v) {
    v->phase = fw_rng_unit(&v->rng); // free-running analog oscillators start anywhere
    v->drift_now = 0.0f;
    for (int k = 0; k < FW_VCO_NUM_OUT; ++k)
        for (int i = 0; i < FW_VCO_RING; ++i) v->ring[k][i] = 0.0f;
    v->n = 0;
    v->ev = 0;
    v->sync_prev = v->soft_prev = 0.0f;
    v->pw_prev = -1.0f;
    v->an_drift_from = 0.0f;
    v->an_gate_high = 0;
}

static void vco_reset(FwModule* m) {
    FwVco* v = (FwVco*)m;
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) voice_reset(&v->v[c]);
    v->n_ch = 1;
}

// ---------------------------------------------------------------- events
//
// The naive waveforms at phase t (unit amplitude) and their slopes (per
// unit of phase). At a threshold the value is the one just above it.

static inline void naive_at(double t, float pw, float* w) {
    const float tf = (float)t;
    w[FW_VCO_OUT_SAW] = 2.0f * tf - 1.0f;
    w[FW_VCO_OUT_PULSE] = tf < pw ? 1.0f : -1.0f;
    w[FW_VCO_OUT_TRI] = tf < 0.5f ? 4.0f * tf - 1.0f : 3.0f - 4.0f * tf;
    w[FW_VCO_OUT_SINE] = fw_sin2pi(tf);
}

static inline void slope_at(double t, float* d) {
    d[FW_VCO_OUT_SAW] = 2.0f;
    d[FW_VCO_OUT_PULSE] = 0.0f;
    d[FW_VCO_OUT_TRI] = t < 0.5 ? 4.0f : -4.0f;
    d[FW_VCO_OUT_SINE] = 2.0f * FW_PI * cosf(2.0f * FW_PI * (float)t);
}

// A corner at time n + frac (frac in [0, 1]): a jump step[k] and a slope
// change slope[k] (per sample) in each output. Samples from n + after_from
// on already include it in their naive values.
static void corner_at(FwVcoVoice* v, float frac, int after_from, const float* step, const float* slope) {
    const FwBlepKind kind = v->ev == 2 ? FW_BLEP_HIGH : FW_BLEP_LINEAR;
    const int h = fw_blep_half_width(kind);
    for (int j = 1 - h; j <= h; ++j) {
        const float x = (float)j - frac;
        if (!(fabsf(x) < (float)h)) continue;
        const int after = j >= after_from;
        const float r = fw_blep_step(kind, x, after), q = fw_blep_ramp(kind, x);
        const int slot = (int)((v->n + (uint32_t)j) & (FW_VCO_RING - 1));
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) v->ring[k][slot] += step[k] * r + slope[k] * q;
    }
}

static inline void corner(FwVcoVoice* v, float frac, const float* step, const float* slope) {
    corner_at(v, frac, 1, step, slope);
}

// Threshold c's two sides: value / slope just below (L) and just above (R).
typedef struct {
    double c;
    float vl[FW_VCO_NUM_OUT], vr[FW_VCO_NUM_OUT], sl[FW_VCO_NUM_OUT], sr[FW_VCO_NUM_OUT];
} Threshold;

// The phase moves from p0 by dt per sample over the part [a, b] of this
// sample; every threshold crossed becomes a corner. Returns the end phase.
static double segment(FwVcoVoice* v, double p0, float dt, float a, float b, const Threshold* th, int nth) {
    const double delta = (double)dt * (b - a);
    if (delta == 0.0) return p0;
    for (int i = 0; i < nth; ++i)
        for (int k = -1; k <= 1; ++k) {
            const double pos = th[i].c + k;
            const int fwd = delta > 0.0;
            if (fwd ? !(pos > p0 && pos <= p0 + delta) : !(pos > p0 + delta && pos <= p0)) continue;
            const float frac = a + (float)((pos - p0) / (double)dt);
            float step[FW_VCO_NUM_OUT], slope[FW_VCO_NUM_OUT];
            for (int o = 0; o < FW_VCO_NUM_OUT; ++o) {
                // in time order: from the side we come from to the side we go to
                step[o] = fwd ? th[i].vr[o] - th[i].vl[o] : th[i].vl[o] - th[i].vr[o];
                slope[o] = (fwd ? th[i].sr[o] - th[i].sl[o] : th[i].sl[o] - th[i].sr[o]) * dt;
            }
            corner(v, fw_clampf(frac, 0.0f, 1.0f), step, slope);
        }
    double p = p0 + delta;
    if (p >= 1.0) p -= 1.0;
    else if (p < 0.0) p += 1.0;
    return p;
}

// A rising edge through the sync threshold between the last sample and this
// one: its position in [0, 1] (acted on one sample later), or -1.
static inline float edge(float prev, float cur) {
    if (!(prev < FW_VCO_SYNC_V && cur >= FW_VCO_SYNC_V)) return -1.0f;
    const float f = (FW_VCO_SYNC_V - prev) / (cur - prev);
    return f >= 0.0f && f <= 1.0f ? f : 1.0f; // (an infinite input: at the sample)
}

// ANALOG on one sample's pitch: the 1 V/oct scale error, the part's tuning,
// the wander (cents) and this note's scatter; and the PW offset.
static inline void analog_pitch(FwVcoVoice* v, float an, float wander_ct, float note_ct, float pitch_in, float gate_in,
                                float* volts, float* pw_an) {
    fw_analog_watch_pitch(&v->analog, pitch_in);
    const int high = fw_gate_read(v->an_gate_high, gate_in);
    if (high && !v->an_gate_high) v->analog.note = fw_rng_bipolar(&v->analog.note_rng); // a new strike
    v->an_gate_high = high;
    *volts = *volts * (1.0f + an * AN_SCALE * v->analog.tol[1]) +
             (an * AN_TUNE_CT * v->analog.tol[0] + wander_ct + note_ct * v->analog.note) * (1.0f / 1200.0f);
    *pw_an = an * AN_PW * v->analog.tol[2];
}

// The knobs for one block (shared by every channel).
typedef struct {
    float coarse[FW_BLOCK], fine[FW_BLOCK], pw[FW_BLOCK], pwm[FW_BLOCK], fm[FW_BLOCK], drift[FW_BLOCK], lin[FW_BLOCK];
    float an, an_curve, an_note;
} Knobs;

// One channel's inputs and outputs.
typedef struct {
    const float *pitch, *gate, *fm, *pwm, *sync, *soft, *lin;
    float* out[FW_VCO_NUM_OUT];
} Io;

static void vco_process_events(FwVcoVoice* v, const Knobs* kn, const Io* io, float sr, int n, float drift_start,
                               float drift_end, float an, float an_d0, float an_d1, float an_note) {
    const float* in_pitch = io->pitch;
    const float* in_gate = io->gate;
    const float* in_fm = io->fm;
    const float* in_pwm = io->pwm;
    const float* in_sync = io->sync;
    const float* in_soft = io->soft;
    const float* in_lin = io->lin;
    float* const* out = io->out;
    const int delay = fw_blep_half_width(v->ev == 2 ? FW_BLEP_HIGH : FW_BLEP_LINEAR) - 1;

    for (int s = 0; s < n; ++s) {
        const float coarse = kn->coarse[s];
        const float fine = kn->fine[s];
        const float pw_knob = kn->pw[s];
        const float pwm_amt = kn->pwm[s];
        const float fm_amt = kn->fm[s];
        const float drift_ct = kn->drift[s];
        const float lin_amt = kn->lin[s];

        const float w = (float)(s + 1) / (float)n;
        const float drift = drift_start + (drift_end - drift_start) * w;
        float volts = in_pitch[s] + coarse * (1.0f / 12.0f) + (fine + drift * drift_ct) * (1.0f / 1200.0f) +
                      in_fm[s] * fm_amt;
        float pw_an = 0.0f;
        if (an > 0.0f) analog_pitch(v, an, an_d0 + (an_d1 - an_d0) * w, an_note, in_pitch[s], in_gate[s], &volts, &pw_an);
        float dt = fw_volts_to_hz(volts) / sr;
        dt *= 1.0f + lin_amt * in_lin[s] * (2.0f / FW_AUDIO_V);
        dt = fw_clampf(dt, -MAX_DT, MAX_DT);
        const float adt = fabsf(dt);

        float pw = pw_knob + pw_an + in_pwm[s] * (0.09f * pwm_amt);
        const float pw_guard = fw_minf(2.0f * adt, 0.25f);
        pw = fw_clampf(pw, fw_maxf(0.02f, pw_guard), fw_minf(0.98f, 1.0f - pw_guard));

        // The pulse width moved across the phase since the last sample (fast
        // PWM): that is an edge too, here (within half a sample of its time).
        if (v->pw_prev >= 0.0f) {
            const int was_high = (float)v->phase < v->pw_prev, high = (float)v->phase < pw;
            if (was_high != high) {
                const float st[FW_VCO_NUM_OUT] = {0.0f, high ? 2.0f : -2.0f, 0.0f, 0.0f};
                const float none[FW_VCO_NUM_OUT] = {0};
                corner_at(v, 0.0f, 0, st, none);
            }
        }
        v->pw_prev = pw;

        // This sample's naive values, into the ring.
        float nv[FW_VCO_NUM_OUT];
        naive_at(v->phase, pw, nv);
        const int slot = (int)(v->n & (FW_VCO_RING - 1));
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) v->ring[k][slot] += nv[k];

        // The thresholds: the wrap (0), the pulse edge (pw), the triangle's top (0.5).
        Threshold th[3] = {
            {0.0, {1.0f, -1.0f, -1.0f, 0.0f}, {-1.0f, 1.0f, -1.0f, 0.0f}, {2.0f, 0.0f, -4.0f, 2.0f * FW_PI},
             {2.0f, 0.0f, 4.0f, 2.0f * FW_PI}},
            {pw, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f, 0.0f}, {0}, {0}},
            {0.5, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 4.0f, 0.0f}, {0.0f, 0.0f, -4.0f, 0.0f}},
        };

        // Sync: restart at the edge's time (one sample late: the master's
        // edge is found between its last two samples).
        const float e_hard = edge(v->sync_prev, in_sync[s]);
        const float e_soft = e_hard < 0.0f ? edge(v->soft_prev, in_soft[s]) : -1.0f;
        v->sync_prev = in_sync[s];
        v->soft_prev = in_soft[s];
        const float e = e_hard >= 0.0f ? e_hard : e_soft;
        if (e >= 0.0f) {
            const double pe = segment(v, v->phase, dt, 0.0f, e, th, 3);
            const int fwd = dt >= 0.0f;
            const int go = e_hard >= 0.0f || pe > 0.75 || pe < 0.25; // soft: near its own wrap, either side
            if (go) {
                const double target = fwd ? 0.0 : 1.0 - 1e-12; // the start of the cycle, from the side we run
                float a[FW_VCO_NUM_OUT], b[FW_VCO_NUM_OUT], sa[FW_VCO_NUM_OUT], sb[FW_VCO_NUM_OUT];
                naive_at(pe, pw, a);
                naive_at(target, pw, b);
                slope_at(pe, sa);
                slope_at(target, sb);
                float step[FW_VCO_NUM_OUT], slope[FW_VCO_NUM_OUT];
                for (int k = 0; k < FW_VCO_NUM_OUT; ++k) step[k] = b[k] - a[k], slope[k] = (sb[k] - sa[k]) * dt;
                corner(v, e, step, slope);
                v->phase = segment(v, target, dt, e, 1.0f, th, 3);
            } else {
                v->phase = segment(v, pe, dt, e, 1.0f, th, 3);
            }
        } else {
            v->phase = segment(v, v->phase, dt, 0.0f, 1.0f, th, 3);
        }

        // Out: the sample whose corrections are complete.
        const int os = (int)((v->n - (uint32_t)delay) & (FW_VCO_RING - 1));
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) {
            out[k][s] = v->ring[k][os] * FW_AUDIO_V;
            v->ring[k][os] = 0.0f;
        }
        ++v->n;
    }
}

static void voice_process(FwVco* vco, FwVcoVoice* v, const Knobs* kn, const Io* io, int ev, unsigned patched, int n) {
    const float sr = vco->m.sample_rate;
    const float* in_pitch = io->pitch;
    const float* in_gate = io->gate;
    const float* in_fm = io->fm;
    const float* in_pwm = io->pwm;
    float* o_saw = io->out[FW_VCO_OUT_SAW];
    float* o_pulse = io->out[FW_VCO_OUT_PULSE];
    float* o_tri = io->out[FW_VCO_OUT_TRI];
    float* o_sine = io->out[FW_VCO_OUT_SINE];
    (void)patched;

    // Drift is slow: evaluate at block ends and interpolate across the block.
    const float drift_start = v->drift_now;
    fw_drift_advance(&v->drift, (float)n / sr, DRIFT_SPEED_HZ);
    const float drift_end = fw_drift_value(&v->drift);
    v->drift_now = drift_end;

    // ANALOG (skipped at 0: the arithmetic below is then the pre-6a one).
    const float an = kn->an, an_curve = kn->an_curve, an_note = kn->an_note;
    const float an_d0 = v->an_drift_from; // wander, cents
    const float an_d1 = an > 0.0f ? fw_analog_wander(&v->analog, an, (float)n / sr) * an_curve * AN_WANDER_CT : 0.0f;
    v->an_drift_from = an_d1;

    if (ev != v->ev) {
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k)
            for (int i = 0; i < FW_VCO_RING; ++i) v->ring[k][i] = 0.0f;
        v->ev = ev;
        v->pw_prev = -1.0f;
    }
    if (ev) {
        vco_process_events(v, kn, io, sr, n, drift_start, drift_end, an, an_d0, an_d1, an_note);
        return;
    }

    for (int s = 0; s < n; ++s) {
        const float coarse = kn->coarse[s];
        const float fine = kn->fine[s];
        const float pw_knob = kn->pw[s];
        const float pwm_amt = kn->pwm[s];
        const float fm_amt = kn->fm[s];
        const float drift_ct = kn->drift[s];

        const float w = (float)(s + 1) / (float)n;
        const float drift = drift_start + (drift_end - drift_start) * w;

        float volts = in_pitch[s] + coarse * (1.0f / 12.0f) + (fine + drift * drift_ct) * (1.0f / 1200.0f) +
                      in_fm[s] * fm_amt;
        float pw_an = 0.0f;
        if (an > 0.0f) analog_pitch(v, an, an_d0 + (an_d1 - an_d0) * w, an_note, in_pitch[s], in_gate[s], &volts, &pw_an);
        float dt = fw_volts_to_hz(volts) / sr;
        dt = fw_clampf(dt, 0.0f, MAX_DT);

        // PW: knob +/- PWM (5 V of CV sweeps 0.45 at full depth), clamped so
        // both edges stay at least two samples apart.
        float pw = pw_knob + in_pwm[s] * (0.09f * pwm_amt);
        if (an > 0.0f) pw += pw_an;
        const float pw_guard = fw_minf(2.0f * dt, 0.25f);
        pw = fw_clampf(pw, fw_maxf(0.02f, pw_guard), fw_minf(0.98f, 1.0f - pw_guard));

        const float t = (float)v->phase;

        float saw = 2.0f * t - 1.0f;
        saw -= fw_polyblep(t, dt);

        float pulse = t < pw ? 1.0f : -1.0f;
        pulse += fw_polyblep(t, dt);
        float t2 = t - pw;
        if (t2 < 0.0f) t2 += 1.0f;
        pulse -= fw_polyblep(t2, dt);

        float tri = t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t;
        float t3 = t + 0.5f;
        if (t3 >= 1.0f) t3 -= 1.0f;
        tri += 8.0f * dt * (fw_polyblamp(t, dt) - fw_polyblamp(t3, dt));

        const float sine = fw_sin2pi(t);

        o_saw[s] = saw * FW_AUDIO_V;
        o_pulse[s] = pulse * FW_AUDIO_V;
        o_tri[s] = tri * FW_AUDIO_V;
        o_sine[s] = sine * FW_AUDIO_V;

        v->phase += dt;
        if (v->phase >= 1.0) v->phase -= 1.0;
    }
}

static void vco_process(FwModule* m, int n) {
    FwVco* vco = (FwVco*)m;
    Knobs kn;
    kn.an = m->params[FW_VCO_P_ANALOG].value;
    fw_param_advance(&m->params[FW_VCO_P_ANALOG], n);
    kn.an_curve = fw_analog_curve(kn.an);
    kn.an_note = kn.an_curve * AN_NOTE_CT;

    // Which path: events (sync / linear FM patched, or HIGH quality), or the
    // pre-6a one.
    const unsigned ev_ports = (1u << FW_VCO_IN_SYNC) | (1u << FW_VCO_IN_SOFT) | (1u << FW_VCO_IN_LIN);
    int ev = fw_quality() == FW_QUALITY_HIGH ? 2 : ((m->patched & ev_ports) ? 1 : 0);
    if (vco->force_ev >= 0) ev = vco->force_ev;
    // The knobs (LINFM only matters on the event path: there it glides per
    // sample, else it is moved on once a block, as it always was).
    if (!ev) fw_param_advance(&m->params[FW_VCO_P_LINFM], n);
    for (int s = 0; s < n; ++s) {
        kn.coarse[s] = fw_param_next(&m->params[FW_VCO_P_COARSE]);
        kn.fine[s] = fw_param_next(&m->params[FW_VCO_P_FINE]);
        kn.pw[s] = fw_param_next(&m->params[FW_VCO_P_PW]);
        kn.pwm[s] = fw_param_next(&m->params[FW_VCO_P_PWM]);
        kn.fm[s] = fw_param_next(&m->params[FW_VCO_P_FM]);
        kn.drift[s] = fw_param_next(&m->params[FW_VCO_P_DRIFT]);
        if (ev) kn.lin[s] = fw_param_next(&m->params[FW_VCO_P_LINFM]);
    }
    const int nch = fw_poly_channels(m);
    for (int c = vco->n_ch; c < nch; ++c) voice_reset(&vco->v[c]);
    vco->n_ch = nch;
    for (int c = 0; c < nch; ++c) {
        Io io = {fw_in_c(m, FW_VCO_IN_PITCH, c), fw_in_c(m, FW_VCO_IN_GATE, c), fw_in_c(m, FW_VCO_IN_FM, c),
                 fw_in_c(m, FW_VCO_IN_PWM, c),   fw_in_c(m, FW_VCO_IN_SYNC, c), fw_in_c(m, FW_VCO_IN_SOFT, c),
                 fw_in_c(m, FW_VCO_IN_LIN, c),   {NULL, NULL, NULL, NULL}};
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) io.out[k] = fw_out_c(m, k, c);
        voice_process(vco, &vco->v[c], &kn, &io, ev, m->patched, n);
    }
    for (int k = 0; k < FW_VCO_NUM_OUT; ++k) fw_set_out_channels(m, k, nch);
}

const FwModuleClass fw_vco_class = {
    "VCO", FW_VCO_NUM_IN, FW_VCO_NUM_OUT, FW_VCO_NUM_PARAMS, k_in, k_out, k_params, vco_reset, vco_process, NULL, FW_MODF_POLY, NULL, 0, 0, NULL, 0, NULL,
};

void fw_vco_init(FwVco* v, const char* label, float sample_rate, unsigned seed) {
    for (int c = 0; c < FW_MAX_CHANNELS; ++c) {
        const uint32_t k = 0x1000u * (uint32_t)c; // channel 0: the mono VCO's own seeds
        fw_rng_seed(&v->v[c].rng, fw_seed_mix(seed, 1u + k));
        fw_drift_seed(&v->v[c].drift, fw_seed_mix(seed, 2u + k));
    }
    fw_analog_seed_voices(&v->v[0].analog, sizeof v->v[0], FW_MAX_CHANNELS, fw_seed_mix(seed, 3));
    fw_blep_init();
    v->force_ev = -1;
    fw_module_init(&v->m, &fw_vco_class, label, sample_rate);
    for (int k = 0; k < FW_VCO_NUM_OUT; ++k) fw_module_poly_out(&v->m, k, v->poly[k]);
}
