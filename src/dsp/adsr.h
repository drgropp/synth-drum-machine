#ifndef FW_ADSR_H
#define FW_ADSR_H
// ADSR: analog-style envelope generator, 0..10 V out.
//
// Each stage is an RC-style exponential curve aimed past its goal, like a
// capacitor charging through a resistor: the attack is aimed at ~1.3x (so
// it's a fast-then-slowing curve that ends cleanly at the top), decay and
// release aim slightly below their goals so they finish in the set time.
// A new gate (or a trigger while the gate is held) restarts the attack from
// the current level: no jumps, no clicks.

#include "dsp/module.h"

enum { FW_ADSR_IN_GATE, FW_ADSR_IN_TRIG, FW_ADSR_NUM_IN };
enum { FW_ADSR_OUT_ENV, FW_ADSR_NUM_OUT };
enum { FW_ADSR_P_ATTACK, FW_ADSR_P_DECAY, FW_ADSR_P_SUSTAIN, FW_ADSR_P_RELEASE, FW_ADSR_NUM_PARAMS };

typedef enum { FW_ENV_IDLE, FW_ENV_ATTACK, FW_ENV_DECAY, FW_ENV_SUSTAIN, FW_ENV_RELEASE } FwEnvStage;

typedef struct {
    FwModule m;
    FwEnvStage stage;
    float level; // 0..1
    int gate_high, trig_high;
} FwAdsr;

extern const FwModuleClass fw_adsr_class;

void fw_adsr_init(FwAdsr* a, const char* label, float sample_rate);

#endif
