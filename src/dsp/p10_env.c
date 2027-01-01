#include "dsp/p10_env.h"

#include <math.h>

#define OVERSHOOT 0.3f
#define DB60 6.9078f // ln(1000)

float fw_p10_env_seconds(float knob) {
    return 0.001f * powf(30000.0f, knob / 10.0f);
}

// Move level towards goal; `rate` is how many time constants fit in `knob` time.
static float approach(float level, float goal, float knob, float rate, float sr) {
    return goal + (level - goal) * expf(-rate / (fw_p10_env_seconds(knob) * sr));
}

float fw_p10_env_tick(FwP10Env* e, const FwP10EnvSettings* s, int gate, float sample_rate) {
    if (gate && !e->gate) e->stage = FW_P10_ENV_ATTACK; // from the current level
    if (!gate) e->stage = FW_P10_ENV_IDLE;              // releasing or silent
    e->gate = gate;

    switch (e->stage) {
    case FW_P10_ENV_ATTACK: // attack time: silence to peak
        e->level = approach(e->level, 1.0f + OVERSHOOT, s->attack,
                            logf((1.0f + OVERSHOOT) / OVERSHOOT), sample_rate);
        if (e->level >= 1.0f) {
            e->level = 1.0f;
            e->stage = FW_P10_ENV_DECAY;
        }
        break;
    case FW_P10_ENV_DECAY: // follows the sustain knob at the decay rate
        e->level = approach(e->level, s->sustain / 10.0f, s->decay, DB60, sample_rate);
        break;
    case FW_P10_ENV_IDLE:
        e->level = approach(e->level, 0.0f, s->release, DB60, sample_rate);
        if (e->level < 1e-5f) e->level = 0.0f;
        break;
    }
    return e->level;
}

float fw_p10_vca(float in, float env) {
    return in * env;
}
