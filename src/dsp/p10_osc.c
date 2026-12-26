#include "dsp/p10_osc.h"

#include <math.h>

static float wave(double p, float pw, int waves) {
    float x = 0;
    if (waves & FW_P10_SAW) x += (float)(2 * p - 1);
    if (waves & FW_P10_PULSE) x += p < pw ? 1.0f : -1.0f;
    if (waves & FW_P10_TRI) x += (float)(1 - 4 * fabs(p - 0.5));
    return x;
}

// A jump of `step`, `ago` samples (0..1) before the current sample.
static void blep(float* prev, float* cur, float step, double ago) {
    float t = (float)ago;
    *prev += step * 0.5f * t * t;
    *cur -= step * 0.5f * (1 - t) * (1 - t);
}

// Move `span` samples forward, ending `after` samples before the current one.
static void advance(FwP10Osc* o, double dt, double span, double after, float pw,
                    int waves, float* cur) {
    double p = o->phase, q = p + span * dt;
    if ((waves & FW_P10_PULSE) && p < pw && q >= pw)
        blep(&o->held, cur, -2, (q - pw) / dt + after);
    if (q >= 1) {
        q -= 1;
        double ago = q / dt + after;
        if (waves & FW_P10_SAW) blep(&o->held, cur, -2, ago);
        if (waves & FW_P10_PULSE) {
            blep(&o->held, cur, 2, ago);
            if (q >= pw) blep(&o->held, cur, -2, (q - pw) / dt + after);
        }
    }
    o->phase = q;
}

// sync_ago < 0: no sync this sample. Returns the finished previous sample.
static float tick(FwP10Osc* o, double dt, float pw, int waves, double sync_ago) {
    float cur = 0;
    if (sync_ago < 0) {
        advance(o, dt, 1, 0, pw, waves, &cur);
    } else {
        advance(o, dt, 1 - sync_ago, sync_ago, pw, waves, &cur);
        blep(&o->held, &cur, wave(0, pw, waves) - wave(o->phase, pw, waves), sync_ago);
        o->phase = 0;
        advance(o, dt, sync_ago, 0, pw, waves, &cur);
    }
    cur += wave(o->phase, pw, waves);
    float out = o->held;
    o->held = cur;
    return out;
}

static double step_of(float hz, float sr) {
    return fmin(fmax(hz / sr, 1e-7), 0.45);
}

void fw_p10_osc_tick(FwP10OscPair* p, const FwP10OscSettings* s, float sample_rate,
                     float* out_a, float* out_b) {
    double da = step_of(s->hz_a, sample_rate), db = step_of(s->hz_b, sample_rate);
    float pa = fminf(fmaxf(s->pw_a, 0.01f), 0.99f);
    float pb = fminf(fmaxf(s->pw_b, 0.01f), 0.99f);
    double before = p->b.phase;
    *out_b = tick(&p->b, db, pb, s->waves_b, -1);
    double sync_ago = -1;
    if (s->sync && before + db >= 1) sync_ago = p->b.phase / db;
    *out_a = tick(&p->a, da, pa, s->waves_a, sync_ago);
}
