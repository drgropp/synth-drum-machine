#ifndef FW_VCF_H
#define FW_VCF_H
// VCF: 2-pole resonant state-variable filter, zero-delay-feedback
// (topology-preserving transform, trapezoidal integrators).
//
// Stable for any cutoff below Nyquist and any resonance, under audio-rate
// modulation, because the TPT structure has no unit delay in its feedback
// loop and its coefficients are recomputed every sample. Low-pass is the main
// output; band- and high-pass come for free.
//
// Cutoff = knob * 2^(cv * env_amt + pitch * keytrack)   (1 V/oct CV)

#include "dsp/module.h"

enum { FW_VCF_IN_AUDIO, FW_VCF_IN_CV, FW_VCF_IN_PITCH, FW_VCF_NUM_IN };
enum { FW_VCF_OUT_LP, FW_VCF_OUT_BP, FW_VCF_OUT_HP, FW_VCF_NUM_OUT };
enum {
    FW_VCF_P_CUTOFF,   // Hz
    FW_VCF_P_RES,      // 0..1
    FW_VCF_P_CV_AMT,   // -1..1 attenuverter on the CV input (1 V/oct at 1)
    FW_VCF_P_KEYTRACK, // 0..1 of the pitch input
    FW_VCF_NUM_PARAMS
};

typedef struct {
    FwModule m;
    float ic1eq, ic2eq; // integrator states
} FwVcf;

extern const FwModuleClass fw_vcf_class;

void fw_vcf_init(FwVcf* f, const char* label, float sample_rate);

// Damping k (= 1/Q) for a resonance in [0, 1].
float fw_vcf_damping(float res);

#endif
