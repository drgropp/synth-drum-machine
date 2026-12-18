#ifndef FW_VCA_H
#define FW_VCA_H
// VCA: gain = response( clamp(GAIN knob + cv / 10 V, 0, 1) ).
// RESPONSE blends from linear (0) to exponential (1, ~dB-linear, snappier
// envelopes) like a classic lin/exp VCA.
//
// vel input (0..10 V, e.g. keyboard velocity) scales the level:
//   level = 1 - VEL AMT + VEL AMT * (vel / 10 V)^2
// (square law: velocity feels even in loudness). Unpatched = 10 V = full level.
// The vel CV is smoothed (0.5 ms) so a legato velocity change never clicks,
// yet a new note's attack already has its own velocity.
//
// ANALOG (6a): the soft saturation of a VCA pushed hard (dsp/saturator.h,
// headroom 10 V, oversampled) and a fixed gain tolerance from the module's
// seed (+/-0.5 dB at full). 0 = exact.

#include "dsp/analog.h"
#include "dsp/module.h"
#include "dsp/saturator.h"

enum { FW_VCA_IN_AUDIO, FW_VCA_IN_CV, FW_VCA_IN_VEL, FW_VCA_NUM_IN };
enum { FW_VCA_OUT_AUDIO, FW_VCA_NUM_OUT };
enum { FW_VCA_P_GAIN, FW_VCA_P_RESPONSE, FW_VCA_P_VEL_AMT, FW_VCA_P_ANALOG, FW_VCA_NUM_PARAMS };

typedef struct {
    float vel_now; // smoothed velocity, 0..1
    FwAnalog analog;
    FwSat sat;
} FwVcaVoice;

// Poly (7a): one VCA per channel, each its own analog part.
typedef struct {
    FwModule m;
    float vel_coeff;
    uint32_t seed;
    int n_ch;
    FwVcaVoice v[FW_MAX_CHANNELS];
    float poly[FW_VCA_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwVca;

extern const FwModuleClass fw_vca_class;

void fw_vca_init(FwVca* v, const char* label, float sample_rate);
void fw_vca_seed(FwVca* v, uint32_t seed); // the ANALOG tolerances' seed (init uses 0)

#define FW_VCA_HEADROOM_V 10.0f

// The gain curve, exposed for tests: x in [0, 1], response in [0, 1].
float fw_vca_curve(float x, float response);
// Velocity level: v in [0, 1], amount in [0, 1].
float fw_vca_velocity(float v, float amount);

#endif
