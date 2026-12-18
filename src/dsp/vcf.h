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
// Cutoff = knob * 2^(cv * CV AMT + pitch * KEYTRK + mod * MOD AMT)
// (1 V/oct CVs). The mod input takes the mod wheel by default.
//
// DRIVE (milestone 6a): 0 = the clean filter, exactly as before. Above 0 the
// input hits a soft saturator and the resonance compresses at high levels
// (the band-pass level widens the damping): grit and a rounder peak. The
// driven filter runs oversampled (ECO 2x, HIGH 4x: dsp/quality.h), 1.3-1.5
// ms late; moving DRIVE off 0 or back crossfades over 10 ms.
// ANALOG: a fixed cutoff / resonance offset per module (from its seed) and a
// slow cutoff drift; 0 = exact.

#include "dsp/analog.h"
#include "dsp/module.h"
#include "dsp/oversample.h"

enum { FW_VCF_IN_AUDIO, FW_VCF_IN_CV, FW_VCF_IN_PITCH, FW_VCF_IN_MOD, FW_VCF_NUM_IN };
enum { FW_VCF_OUT_LP, FW_VCF_OUT_BP, FW_VCF_OUT_HP, FW_VCF_NUM_OUT };
enum {
    FW_VCF_P_CUTOFF,   // Hz
    FW_VCF_P_RES,      // 0..1
    FW_VCF_P_CV_AMT,   // -1..1 attenuverter on the CV input (1 V/oct at 1)
    FW_VCF_P_KEYTRACK, // 0..1 of the pitch input
    FW_VCF_P_MOD_AMT,  // -1..1 oct/V on the mod input (0.3: full wheel = +3 oct)
    FW_VCF_P_DRIVE,    // 0..1 (0 = clean)
    FW_VCF_P_ANALOG,   // 0..1
    FW_VCF_NUM_PARAMS
};

typedef struct {
    float ic1eq, ic2eq; // integrator states (the clean filter)
    // The driven filter (oversampled), running while DRIVE > 0 or fading.
    float d1, d2;
    float fade;          // 0 = clean out, 1 = driven out
    int driving;
    FwOversampler os_in, os_lp, os_bp, os_hp;
    FwAnalog analog;
    float an_drift_from;
} FwVcfVoice;

// Poly (7a): one filter per channel, each its own analog part.
typedef struct {
    FwModule m;
    FwVcfVoice v[FW_MAX_CHANNELS];
    int n_ch;
    int force_1x; // tests: the driven filter without oversampling
    float poly[FW_VCF_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwVcf;

extern const FwModuleClass fw_vcf_class;

void fw_vcf_init(FwVcf* f, const char* label, float sample_rate);
// The ANALOG tolerances' seed (the module's; init uses 0).
void fw_vcf_seed(FwVcf* f, uint32_t seed);

// Damping k (= 1/Q) for a resonance in [0, 1].
float fw_vcf_damping(float res);

#endif
