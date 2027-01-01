#ifndef FW_P10_ENV_H
#define FW_P10_ENV_H
// ADSR in the style of the CEM3310 (one for the filter, one for the amp of
// each voice), plus the VCA. Curves are RC charge and discharge; the attack
// aims 30% past the peak. Not yet matched to hardware: the overshoot and the
// knob law need a readable datasheet or recordings. Knobs use 0..10.

typedef enum { FW_P10_ENV_IDLE, FW_P10_ENV_ATTACK, FW_P10_ENV_DECAY } FwP10EnvStage;

typedef struct {
    FwP10EnvStage stage; // DECAY also covers sustain
    float level;         // 0..1
    int gate;
} FwP10Env;

typedef struct {
    float attack, decay, sustain, release; // knob positions
} FwP10EnvSettings;

// Seconds for a time knob: about 1 ms to 30 s, exponential (manual).
float fw_p10_env_seconds(float knob);
float fw_p10_env_tick(FwP10Env* e, const FwP10EnvSettings* s, int gate, float sample_rate);
// The amp VCA: linear gain from the envelope.
float fw_p10_vca(float in, float env);

#endif
