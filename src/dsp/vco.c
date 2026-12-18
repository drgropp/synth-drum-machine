#include "dsp/vco.h"

#include <math.h>
#include <string.h>

#include "dsp/blep.h"
#include "dsp/dsp_math.h"
#include "dsp/polyblep.h"
#include "dsp/quality.h"
#include "dsp/simd_math.h"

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

// A correction ring: a voice's own (stride 1), or one lane of four voices'
// interleaved rings (stride 4, the SIMD path). n: its sample counter.
typedef struct {
    float* base;
    int stride;
    uint32_t n;
    int ev;
} Ring;

static inline float* ring_at(const Ring* r, int k, int slot) {
    return r->base + (size_t)(k * FW_VCO_RING + slot) * (size_t)r->stride;
}

// A corner at time n + frac (frac in [0, 1]): a jump step[k] and a slope
// change slope[k] (per sample) in each output. Samples from n + after_from
// on already include it in their naive values.
static void corner_at(const Ring* rg, float frac, int after_from, const float* step, const float* slope) {
    const FwBlepKind kind = rg->ev == 2 ? FW_BLEP_HIGH : FW_BLEP_LINEAR;
    const int h = fw_blep_half_width(kind);
    for (int j = 1 - h; j <= h; ++j) {
        const float x = (float)j - frac;
        if (!(fabsf(x) < (float)h)) continue;
        const int after = j >= after_from;
        const float r = fw_blep_step(kind, x, after), q = fw_blep_ramp(kind, x);
        const int slot = (int)((rg->n + (uint32_t)j) & (FW_VCO_RING - 1));
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) *ring_at(rg, k, slot) += step[k] * r + slope[k] * q;
    }
}

static inline void corner(const Ring* rg, float frac, const float* step, const float* slope) {
    corner_at(rg, frac, 1, step, slope);
}

// Threshold c's two sides: value / slope just below (L) and just above (R).
typedef struct {
    double c;
    float vl[FW_VCO_NUM_OUT], vr[FW_VCO_NUM_OUT], sl[FW_VCO_NUM_OUT], sr[FW_VCO_NUM_OUT];
} Threshold;

// The phase moves from p0 by dt per sample over the part [a, b] of this
// sample; every threshold crossed becomes a corner. Returns the end phase.
static double segment(const Ring* rg, double p0, float dt, float a, float b, const Threshold* th, int nth) {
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
            corner(rg, fw_clampf(frac, 0.0f, 1.0f), step, slope);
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

// One voice's block-rate state moves (drift, ANALOG wander, the path).
typedef struct {
    float drift_start, drift_end, an_d0, an_d1;
} Begin;

static Begin voice_begin(FwVcoVoice* v, const Knobs* kn, float sr, int ev, int n) {
    Begin b;
    // Drift is slow: evaluate at block ends and interpolate across the block.
    b.drift_start = v->drift_now;
    fw_drift_advance(&v->drift, (float)n / sr, DRIFT_SPEED_HZ);
    b.drift_end = fw_drift_value(&v->drift);
    v->drift_now = b.drift_end;
    // ANALOG (skipped at 0: the arithmetic is then the pre-6a one).
    b.an_d0 = v->an_drift_from; // wander, cents
    b.an_d1 = kn->an > 0.0f ? fw_analog_wander(&v->analog, kn->an, (float)n / sr) * kn->an_curve * AN_WANDER_CT : 0.0f;
    v->an_drift_from = b.an_d1;
    if (ev != v->ev) {
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k)
            for (int i = 0; i < FW_VCO_RING; ++i) v->ring[k][i] = 0.0f;
        v->ev = ev;
        v->pw_prev = -1.0f;
    }
    return b;
}

// One sample's pitch in volts, and the PW offset from ANALOG.
static inline float sample_volts(FwVcoVoice* v, const Knobs* kn, const Io* io, const Begin* b, int s, int n,
                                 float* pw_an) {
    const float w = (float)(s + 1) / (float)n;
    const float drift = b->drift_start + (b->drift_end - b->drift_start) * w;
    float volts = io->pitch[s] + kn->coarse[s] * (1.0f / 12.0f) + (kn->fine[s] + drift * kn->drift[s]) * (1.0f / 1200.0f) +
                  io->fm[s] * kn->fm[s];
    *pw_an = 0.0f;
    if (kn->an > 0.0f)
        analog_pitch(v, kn->an, b->an_d0 + (b->an_d1 - b->an_d0) * w, kn->an_note, io->pitch[s], io->gate[s], &volts, pw_an);
    return volts;
}

// Event path: the pulse width moved across the phase since the last sample
// (fast PWM): that is an edge too, here (within half a sample of its time).
static inline void ev_pw_edge(FwVcoVoice* v, const Ring* rg, float pw) {
    if (v->pw_prev >= 0.0f) {
        const int was_high = (float)v->phase < v->pw_prev, high = (float)v->phase < pw;
        if (was_high != high) {
            const float st[FW_VCO_NUM_OUT] = {0.0f, high ? 2.0f : -2.0f, 0.0f, 0.0f};
            const float none[FW_VCO_NUM_OUT] = {0};
            corner_at(rg, 0.0f, 0, st, none);
        }
    }
    v->pw_prev = pw;
}

// Event path, after this sample's naive values are in the ring: thresholds
// crossed, sync, and the phase moved on.
static inline void ev_advance(FwVcoVoice* v, const Ring* rg, float dt, float pw, float sync_in, float soft_in) {
    // Most samples cross nothing: then this is segment()'s own arithmetic
    // without building the thresholds (the same comparisons, the same sum).
    if (!(v->sync_prev < FW_VCO_SYNC_V && sync_in >= FW_VCO_SYNC_V) &&
        !(v->soft_prev < FW_VCO_SYNC_V && soft_in >= FW_VCO_SYNC_V)) {
        const double p0 = v->phase, delta = (double)dt * (1.0f - 0.0f);
        if (delta == 0.0) {
            v->sync_prev = sync_in, v->soft_prev = soft_in;
            return;
        }
        const double cs[3] = {0.0, pw, 0.5};
        int crossed = 0;
        for (int i = 0; i < 3 && !crossed; ++i)
            for (int k = -1; k <= 1; ++k) {
                const double pos = cs[i] + k;
                if (delta > 0.0 ? (pos > p0 && pos <= p0 + delta) : (pos > p0 + delta && pos <= p0)) crossed = 1;
            }
        if (!crossed) {
            v->sync_prev = sync_in, v->soft_prev = soft_in;
            double p = p0 + delta;
            if (p >= 1.0) p -= 1.0;
            else if (p < 0.0) p += 1.0;
            v->phase = p;
            return;
        }
    }
    // The thresholds: the wrap (0), the pulse edge (pw), the triangle's top (0.5).
    Threshold th[3] = {
        {0.0, {1.0f, -1.0f, -1.0f, 0.0f}, {-1.0f, 1.0f, -1.0f, 0.0f}, {2.0f, 0.0f, -4.0f, 2.0f * FW_PI},
         {2.0f, 0.0f, 4.0f, 2.0f * FW_PI}},
        {pw, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f, 0.0f}, {0}, {0}},
        {0.5, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 4.0f, 0.0f}, {0.0f, 0.0f, -4.0f, 0.0f}},
    };
    // Sync: restart at the edge's time (one sample late: the master's
    // edge is found between its last two samples).
    const float e_hard = edge(v->sync_prev, sync_in);
    const float e_soft = e_hard < 0.0f ? edge(v->soft_prev, soft_in) : -1.0f;
    v->sync_prev = sync_in;
    v->soft_prev = soft_in;
    const float e = e_hard >= 0.0f ? e_hard : e_soft;
    if (e >= 0.0f) {
        const double pe = segment(rg, v->phase, dt, 0.0f, e, th, 3);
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
            corner(rg, e, step, slope);
            v->phase = segment(rg, target, dt, e, 1.0f, th, 3);
        } else {
            v->phase = segment(rg, pe, dt, e, 1.0f, th, 3);
        }
    } else {
        v->phase = segment(rg, v->phase, dt, 0.0f, 1.0f, th, 3);
    }
}

// The event path's dt and PW for one sample.
static inline void ev_dt_pw(const Knobs* kn, const Io* io, int s, float volts, float pw_an, float sr, float* dt_out,
                            float* pw_out) {
    float dt = fw_volts_to_hz(volts) / sr;
    dt *= 1.0f + kn->lin[s] * io->lin[s] * (2.0f / FW_AUDIO_V);
    dt = fw_clampf(dt, -MAX_DT, MAX_DT);
    const float adt = fabsf(dt);
    float pw = kn->pw[s] + pw_an + io->pwm[s] * (0.09f * kn->pwm[s]);
    const float pw_guard = fw_minf(2.0f * adt, 0.25f);
    *pw_out = fw_clampf(pw, fw_maxf(0.02f, pw_guard), fw_minf(0.98f, 1.0f - pw_guard));
    *dt_out = dt;
}

// The pre-6a path's dt and PW for one sample.
static inline void eco_dt_pw(const Knobs* kn, const Io* io, int s, float volts, float pw_an, float sr, float* dt_out,
                             float* pw_out) {
    float dt = fw_volts_to_hz(volts) / sr;
    dt = fw_clampf(dt, 0.0f, MAX_DT);
    // PW: knob +/- PWM (5 V of CV sweeps 0.45 at full depth), clamped so
    // both edges stay at least two samples apart.
    float pw = kn->pw[s] + io->pwm[s] * (0.09f * kn->pwm[s]);
    if (kn->an > 0.0f) pw += pw_an;
    const float pw_guard = fw_minf(2.0f * dt, 0.25f);
    *pw_out = fw_clampf(pw, fw_maxf(0.02f, pw_guard), fw_minf(0.98f, 1.0f - pw_guard));
    *dt_out = dt;
}

// One voice, plain C.
static void voice_process(FwVcoVoice* v, const Knobs* kn, const Io* io, float sr, int ev, int n) {
    const Begin b = voice_begin(v, kn, sr, ev, n);
    if (ev) {
        const Ring rg0 = {&v->ring[0][0], 1, 0, ev};
        const int delay = fw_blep_half_width(ev == 2 ? FW_BLEP_HIGH : FW_BLEP_LINEAR) - 1;
        for (int s = 0; s < n; ++s) {
            float pw_an, dt, pw;
            const float volts = sample_volts(v, kn, io, &b, s, n, &pw_an);
            ev_dt_pw(kn, io, s, volts, pw_an, sr, &dt, &pw);
            Ring rg = rg0;
            rg.n = v->n;
            ev_pw_edge(v, &rg, pw);
            // This sample's naive values, into the ring.
            float nv[FW_VCO_NUM_OUT];
            naive_at(v->phase, pw, nv);
            const int slot = (int)(v->n & (FW_VCO_RING - 1));
            for (int k = 0; k < FW_VCO_NUM_OUT; ++k) v->ring[k][slot] += nv[k];
            ev_advance(v, &rg, dt, pw, io->sync[s], io->soft[s]);
            // Out: the sample whose corrections are complete.
            const int os = (int)((v->n - (uint32_t)delay) & (FW_VCO_RING - 1));
            for (int k = 0; k < FW_VCO_NUM_OUT; ++k) {
                io->out[k][s] = v->ring[k][os] * FW_AUDIO_V;
                v->ring[k][os] = 0.0f;
            }
            ++v->n;
        }
        return;
    }
    for (int s = 0; s < n; ++s) {
        float pw_an, dt, pw;
        const float volts = sample_volts(v, kn, io, &b, s, n, &pw_an);
        eco_dt_pw(kn, io, s, volts, pw_an, sr, &dt, &pw);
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

        io->out[FW_VCO_OUT_SAW][s] = saw * FW_AUDIO_V;
        io->out[FW_VCO_OUT_PULSE][s] = pulse * FW_AUDIO_V;
        io->out[FW_VCO_OUT_TRI][s] = tri * FW_AUDIO_V;
        io->out[FW_VCO_OUT_SINE][s] = sine * FW_AUDIO_V;

        v->phase += dt;
        if (v->phase >= 1.0) v->phase -= 1.0;
    }
}

// ---------------------------------------------------------------- four voices at once (7a perf)
//
// The same oscillator on four voices, one per SIMD lane: per voice (scalar)
// only what is stateful or branchy (the ANALOG note watch, the double
// phase, threshold crossings and their corrections); the frequency, PW and
// the waveforms on the lanes, operation for operation as above, so each
// lane is bit for bit its voice's plain C result (test_poly_vco_simd).

static inline FwV4 v_polyblep(FwV4 t, FwV4 dt) {
    const FwV4 one = fw_v4_set1(1.0f);
    const FwV4 u1 = fw_v4_div(t, dt);
    const FwV4 r1 = fw_v4_sub(fw_v4_sub(fw_v4_add(u1, u1), fw_v4_mul(u1, u1)), one);
    const FwV4 u2 = fw_v4_div(fw_v4_sub(t, one), dt);
    const FwV4 r2 = fw_v4_add(fw_v4_add(fw_v4_add(fw_v4_mul(u2, u2), u2), u2), one);
    return fw_v4_select(fw_v4_lt(t, dt), r1, fw_v4_select(fw_v4_lt(fw_v4_sub(one, dt), t), r2, fw_v4_set1(0.0f)));
}

static inline FwV4 v_polyblamp(FwV4 t, FwV4 dt) {
    const FwV4 one = fw_v4_set1(1.0f), sixth = fw_v4_set1(1.0f / 6.0f);
    const FwV4 x1 = fw_v4_sub(one, fw_v4_div(t, dt));
    const FwV4 r1 = fw_v4_mul(fw_v4_mul(fw_v4_mul(x1, x1), x1), sixth);
    const FwV4 x2 = fw_v4_add(fw_v4_div(fw_v4_sub(t, one), dt), one);
    const FwV4 r2 = fw_v4_mul(fw_v4_mul(fw_v4_mul(x2, x2), x2), sixth);
    return fw_v4_select(fw_v4_lt(t, dt), r1, fw_v4_select(fw_v4_lt(fw_v4_sub(one, dt), t), r2, fw_v4_set1(0.0f)));
}

// fw_volts_to_hz(v) / sr on lanes.
static inline FwV4 v_dt(FwV4 volts, float sr) {
    return fw_v4_div(fw_v4_mul(fw_v4_set1(FW_C4_HZ), fw_v4_exp2f(volts)), fw_v4_set1(sr));
}

static void quad_process(FwVcoVoice* const vv[4], const Knobs* kn, const Io* const io[4], float sr, int ev, int n) {
    Begin b[4];
    for (int l = 0; l < 4; ++l) b[l] = voice_begin(vv[l], kn, sr, ev, n);
    // Per voice, scalar: only ANALOG's note watch (stateful: pitch jumps,
    // gate edges, the note's random offset). The rest of sample_volts() on
    // the lanes, the same operations.
    float volts[FW_BLOCK][4], pwan[FW_BLOCK][4], pwm_in[FW_BLOCK][4], lin_in[FW_BLOCK][4];
    float pin[FW_BLOCK][4], fmin[FW_BLOCK][4], note[FW_BLOCK][4];
    const float an = kn->an;
    for (int l = 0; l < 4; ++l) {
        FwVcoVoice* v = vv[l];
        for (int s = 0; s < n; ++s) {
            pin[s][l] = io[l]->pitch[s], fmin[s][l] = io[l]->fm[s];
            pwm_in[s][l] = io[l]->pwm[s], lin_in[s][l] = io[l]->lin[s];
            if (an > 0.0f) { // analog_pitch()'s state part
                fw_analog_watch_pitch(&v->analog, io[l]->pitch[s]);
                const int high = fw_gate_read(v->an_gate_high, io[l]->gate[s]);
                if (high && !v->an_gate_high) v->analog.note = fw_rng_bipolar(&v->analog.note_rng);
                v->an_gate_high = high;
                note[s][l] = v->analog.note;
            }
        }
    }
    {
        float ds[4], de[4], a0[4], a1[4], scale[4], tune[4], pa[4];
        for (int l = 0; l < 4; ++l) {
            ds[l] = b[l].drift_start, de[l] = b[l].drift_end, a0[l] = b[l].an_d0, a1[l] = b[l].an_d1;
            scale[l] = 1.0f + an * AN_SCALE * vv[l]->analog.tol[1];
            tune[l] = an * AN_TUNE_CT * vv[l]->analog.tol[0];
            pa[l] = an * AN_PW * vv[l]->analog.tol[2];
        }
        const FwV4 vds = fw_v4_load(ds), vdd = fw_v4_sub(fw_v4_load(de), vds);
        const FwV4 va0 = fw_v4_load(a0), vad = fw_v4_sub(fw_v4_load(a1), va0);
        const FwV4 vscale = fw_v4_load(scale), vtune = fw_v4_load(tune), vpa = fw_v4_load(pa);
        for (int s = 0; s < n; ++s) {
            const FwV4 w = fw_v4_set1((float)(s + 1) / (float)n);
            const FwV4 drift = fw_v4_add(vds, fw_v4_mul(vdd, w));
            FwV4 vo = fw_v4_add(fw_v4_load(pin[s]), fw_v4_set1(kn->coarse[s] * (1.0f / 12.0f)));
            vo = fw_v4_add(vo, fw_v4_mul(fw_v4_add(fw_v4_set1(kn->fine[s]), fw_v4_mul(drift, fw_v4_set1(kn->drift[s]))),
                                         fw_v4_set1(1.0f / 1200.0f)));
            vo = fw_v4_add(vo, fw_v4_mul(fw_v4_load(fmin[s]), fw_v4_set1(kn->fm[s])));
            FwV4 pav = fw_v4_set1(0.0f);
            if (an > 0.0f) {
                const FwV4 wander = fw_v4_add(va0, fw_v4_mul(vad, w));
                const FwV4 off = fw_v4_add(fw_v4_add(vtune, wander), fw_v4_mul(fw_v4_set1(kn->an_note), fw_v4_load(note[s])));
                vo = fw_v4_add(fw_v4_mul(vo, vscale), fw_v4_mul(off, fw_v4_set1(1.0f / 1200.0f)));
                pav = vpa;
            }
            fw_v4_store(volts[s], vo);
            fw_v4_store(pwan[s], pav);
        }
    }
    // On the lanes: dt and PW for the whole block (they don't depend on the phase).
    float dtv[FW_BLOCK][4], pwv[FW_BLOCK][4];
    const FwV4 zero = fw_v4_set1(0.0f), one = fw_v4_set1(1.0f), two = fw_v4_set1(2.0f);
    const FwV4 quarter = fw_v4_set1(0.25f), lo_pw = fw_v4_set1(0.02f), hi_pw = fw_v4_set1(0.98f);
    for (int s = 0; s < n; ++s) {
        FwV4 dt = v_dt(fw_v4_load(volts[s]), sr);
        const FwV4 pwmv = fw_v4_mul(fw_v4_load(pwm_in[s]), fw_v4_set1(0.09f * kn->pwm[s]));
        FwV4 pw, guard;
        if (ev) {
            const FwV4 linf = fw_v4_mul(fw_v4_mul(fw_v4_set1(kn->lin[s]), fw_v4_load(lin_in[s])), fw_v4_set1(2.0f / FW_AUDIO_V));
            dt = fw_v4_mul(dt, fw_v4_add(one, linf));
            dt = fw_v4_clamp(dt, fw_v4_set1(-MAX_DT), fw_v4_set1(MAX_DT));
            pw = fw_v4_add(fw_v4_add(fw_v4_set1(kn->pw[s]), fw_v4_load(pwan[s])), pwmv);
            guard = fw_v4_min(fw_v4_mul(two, fw_v4_abs(dt)), quarter);
        } else {
            dt = fw_v4_clamp(dt, zero, fw_v4_set1(MAX_DT));
            pw = fw_v4_add(fw_v4_set1(kn->pw[s]), pwmv);
            if (kn->an > 0.0f) pw = fw_v4_add(pw, fw_v4_load(pwan[s]));
            guard = fw_v4_min(fw_v4_mul(two, dt), quarter);
        }
        pw = fw_v4_clamp(pw, fw_v4_max(lo_pw, guard), fw_v4_min(hi_pw, fw_v4_sub(one, guard)));
        fw_v4_store(dtv[s], dt);
        fw_v4_store(pwv[s], pw);
    }
    const FwV4 av = fw_v4_set1(FW_AUDIO_V), half = fw_v4_set1(0.5f), four = fw_v4_set1(4.0f), three = fw_v4_set1(3.0f);
    if (!ev) {
        const FwV4 eight = fw_v4_set1(8.0f), m_one = fw_v4_set1(-1.0f);
        for (int s = 0; s < n; ++s) {
            float tl[4];
            for (int l = 0; l < 4; ++l) tl[l] = (float)vv[l]->phase;
            const FwV4 t = fw_v4_load(tl), dt = fw_v4_load(dtv[s]), pw = fw_v4_load(pwv[s]);
            const FwV4 bl = v_polyblep(t, dt);
            const FwV4 saw = fw_v4_sub(fw_v4_sub(fw_v4_mul(two, t), one), bl);
            FwV4 t2 = fw_v4_sub(t, pw);
            t2 = fw_v4_select(fw_v4_lt(t2, zero), fw_v4_add(t2, one), t2);
            const FwV4 pulse = fw_v4_sub(fw_v4_add(fw_v4_select(fw_v4_lt(t, pw), one, m_one), bl), v_polyblep(t2, dt));
            FwV4 t3 = fw_v4_add(t, half);
            t3 = fw_v4_select(fw_v4_le(one, t3), fw_v4_sub(t3, one), t3);
            FwV4 tri = fw_v4_select(fw_v4_lt(t, half), fw_v4_sub(fw_v4_mul(four, t), one), fw_v4_sub(three, fw_v4_mul(four, t)));
            tri = fw_v4_add(tri, fw_v4_mul(fw_v4_mul(eight, dt), fw_v4_sub(v_polyblamp(t, dt), v_polyblamp(t3, dt))));
            const FwV4 sine = fw_v4_sin2pi(t);
            float o[FW_VCO_NUM_OUT][4];
            fw_v4_store(o[FW_VCO_OUT_SAW], fw_v4_mul(saw, av));
            fw_v4_store(o[FW_VCO_OUT_PULSE], fw_v4_mul(pulse, av));
            fw_v4_store(o[FW_VCO_OUT_TRI], fw_v4_mul(tri, av));
            fw_v4_store(o[FW_VCO_OUT_SINE], fw_v4_mul(sine, av));
            for (int l = 0; l < 4; ++l) {
                for (int k = 0; k < FW_VCO_NUM_OUT; ++k) io[l]->out[k][s] = o[k][l];
                FwVcoVoice* v = vv[l];
                v->phase += dtv[s][l];
                if (v->phase >= 1.0) v->phase -= 1.0;
            }
        }
        return;
    }
    // Event path: the four rings side by side, re-based to a common counter.
    float ring[FW_VCO_NUM_OUT][FW_VCO_RING][4];
    for (int l = 0; l < 4; ++l)
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k)
            for (int x = 0; x < FW_VCO_RING; ++x) ring[k][x][l] = vv[l]->ring[k][(vv[l]->n + (uint32_t)x) & (FW_VCO_RING - 1)];
    const int delay = fw_blep_half_width(ev == 2 ? FW_BLEP_HIGH : FW_BLEP_LINEAR) - 1;
    Ring rg[4];
    for (int l = 0; l < 4; ++l) rg[l] = (Ring){&ring[0][0][l], 4, 0, ev};
    for (int s = 0; s < n; ++s) {
        for (int l = 0; l < 4; ++l) rg[l].n = (uint32_t)s, ev_pw_edge(vv[l], &rg[l], pwv[s][l]);
        float tl[4];
        for (int l = 0; l < 4; ++l) tl[l] = (float)vv[l]->phase;
        const FwV4 tf = fw_v4_load(tl), pw = fw_v4_load(pwv[s]);
        const int slot = s & (FW_VCO_RING - 1);
        const FwV4 nv[FW_VCO_NUM_OUT] = {
            fw_v4_sub(fw_v4_mul(two, tf), one),
            fw_v4_select(fw_v4_lt(tf, pw), one, fw_v4_set1(-1.0f)),
            fw_v4_select(fw_v4_lt(tf, half), fw_v4_sub(fw_v4_mul(four, tf), one), fw_v4_sub(three, fw_v4_mul(four, tf))),
            fw_v4_sin2pi(tf),
        };
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) fw_v4_store(ring[k][slot], fw_v4_add(fw_v4_load(ring[k][slot]), nv[k]));
        for (int l = 0; l < 4; ++l) ev_advance(vv[l], &rg[l], dtv[s][l], pwv[s][l], io[l]->sync[s], io[l]->soft[s]);
        const int os = (int)(((uint32_t)s - (uint32_t)delay) & (FW_VCO_RING - 1));
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) {
            float o[4];
            fw_v4_store(o, fw_v4_mul(fw_v4_load(ring[k][os]), av));
            fw_v4_store(ring[k][os], zero);
            for (int l = 0; l < 4; ++l) io[l]->out[k][s] = o[l];
        }
    }
    for (int l = 0; l < 4; ++l) {
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k)
            for (int x = 0; x < FW_VCO_RING; ++x) vv[l]->ring[k][(vv[l]->n + (uint32_t)x) & (FW_VCO_RING - 1)] = ring[k][x][l];
        vv[l]->n += (uint32_t)n;
    }
}

static void vco_process(FwModule* m, int n) {
    FwVco* vco = (FwVco*)m;
    const float sr = m->sample_rate;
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
        kn.lin[s] = ev ? fw_param_next(&m->params[FW_VCO_P_LINFM]) : 0.0f;
    }
    const int nch = fw_poly_channels(m);
    for (int c = vco->n_ch; c < nch; ++c) voice_reset(&vco->v[c]);
    vco->n_ch = nch;
    Io io[FW_MAX_CHANNELS];
    for (int c = 0; c < nch; ++c) {
        io[c] = (Io){fw_in_c(m, FW_VCO_IN_PITCH, c), fw_in_c(m, FW_VCO_IN_GATE, c), fw_in_c(m, FW_VCO_IN_FM, c),
                     fw_in_c(m, FW_VCO_IN_PWM, c),   fw_in_c(m, FW_VCO_IN_SYNC, c), fw_in_c(m, FW_VCO_IN_SOFT, c),
                     fw_in_c(m, FW_VCO_IN_LIN, c),   {NULL, NULL, NULL, NULL}};
        for (int k = 0; k < FW_VCO_NUM_OUT; ++k) io[c].out[k] = fw_out_c(m, k, c);
    }
    // Voice skipping (dsp/module.h): channels nothing will hear are left
    // as they are, 0 V out.
    int run[FW_MAX_CHANNELS], nrun = 0;
    for (int c = 0; c < nch; ++c) {
        if (nch > 1 && ((m->skip >> c) & 1u)) {
            for (int k = 0; k < FW_VCO_NUM_OUT; ++k) memset(io[c].out[k], 0, sizeof(float) * (size_t)n);
            continue;
        }
        run[nrun++] = c;
    }
    if (nch == 1 || vco->force_scalar) { // mono (exactly the pre-7a oscillator), or tests' plain C
        for (int r = 0; r < nrun; ++r) voice_process(&vco->v[run[r]], &kn, &io[run[r]], sr, ev, n);
    } else {
        // Poly: four voices a time; a short last group runs spare lanes on
        // scratch (whose output is dropped).
        static _Thread_local FwVcoVoice scratch_v;
        static _Thread_local float scratch_out[FW_VCO_NUM_OUT][FW_BLOCK];
        for (int r0 = 0; r0 < nrun; r0 += 4) {
            FwVcoVoice* vv[4];
            const Io* ip[4];
            Io spare;
            for (int l = 0; l < 4; ++l) {
                if (r0 + l < nrun) {
                    const int c = run[r0 + l];
                    vv[l] = &vco->v[c], ip[l] = &io[c];
                } else {
                    spare = io[run[r0]];
                    for (int k = 0; k < FW_VCO_NUM_OUT; ++k) spare.out[k] = scratch_out[k];
                    vv[l] = &scratch_v, ip[l] = &spare;
                }
            }
            quad_process(vv, &kn, ip, sr, ev, n);
        }
    }
    for (int k = 0; k < FW_VCO_NUM_OUT; ++k) fw_set_out_channels(m, k, nch);
}

const FwModuleClass fw_vco_class = {
    "VCO", FW_VCO_NUM_IN, FW_VCO_NUM_OUT, FW_VCO_NUM_PARAMS, k_in, k_out, k_params, vco_reset, vco_process, NULL, FW_MODF_POLY | FW_MODF_VOICE, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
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
    v->force_scalar = 0;
    fw_module_init(&v->m, &fw_vco_class, label, sample_rate);
    for (int k = 0; k < FW_VCO_NUM_OUT; ++k) fw_module_poly_out(&v->m, k, v->poly[k]);
}
