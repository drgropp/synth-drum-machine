#include "dsp/tempclock.h"

#include "dsp/dsp_math.h"

#define TRIG_MS 2.0f

static const FwPortDesc k_out[FW_CLOCK_NUM_OUT] = {
    {"trig", FW_PORT_GATE},
    {"accent", FW_PORT_CV},
};
static const FwParamDesc k_params[FW_CLOCK_NUM_PARAMS] = {
    {"RUN", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"BPM", "bpm", 40.0f, 240.0f, 124.0f, FW_CURVE_STEP, 0.0f},
};

static void clock_reset(FwModule* m) {
    FwTempClock* c = (FwTempClock*)m;
    c->running = 0;
    c->phase = 0.0;
    c->beat = 0;
    c->trig_remaining = 0;
    c->accent = FW_CLOCK_ACCENT_DOWNBEAT;
}

static void fire(FwTempClock* c) {
    c->accent = c->beat == 0 ? FW_CLOCK_ACCENT_DOWNBEAT : FW_CLOCK_ACCENT_BEAT;
    c->trig_remaining = (int)(TRIG_MS * 0.001f * c->m.sample_rate);
    c->beat = (c->beat + 1) & 3;
}

static void clock_process(FwModule* m, int n) {
    FwTempClock* c = (FwTempClock*)m;
    const int run = fw_param_advance(&m->params[FW_CLOCK_P_RUN], n) > 0.5f;
    const double inc = fw_param_advance(&m->params[FW_CLOCK_P_BPM], n) / 60.0 / m->sample_rate;
    float* trig = m->out[FW_CLOCK_OUT_TRIG];
    float* accent = m->out[FW_CLOCK_OUT_ACCENT];

    if (run && !c->running) { // start: downbeat now
        c->phase = 0.0;
        c->beat = 0;
        fire(c);
    }
    c->running = run;

    for (int s = 0; s < n; ++s) {
        if (run) {
            c->phase += inc;
            if (c->phase >= 1.0) {
                c->phase -= 1.0;
                fire(c);
            }
        }
        if (c->trig_remaining > 0) {
            trig[s] = FW_GATE_HIGH_V;
            --c->trig_remaining;
        } else {
            trig[s] = 0.0f;
        }
        accent[s] = c->accent;
    }
}

const FwModuleClass fw_tempclock_class = {
    "TEST CLOCK", FW_CLOCK_NUM_IN, FW_CLOCK_NUM_OUT, FW_CLOCK_NUM_PARAMS, NULL, k_out, k_params, clock_reset,
    clock_process,
};

void fw_tempclock_init(FwTempClock* c, const char* label, float sample_rate) {
    fw_module_init(&c->m, &fw_tempclock_class, label, sample_rate);
}
