#ifndef FW_BLEP_H
#define FW_BLEP_H
// Band-limited step (BLEP) and ramp (BLAMP) residuals for corners at any
// sub-sample time (the VCO's event-based anti-aliasing, dsp/vco.c).
//
// A naive waveform with a jump of height h at time tau (in samples) is made
// band-limited by adding h * R(m - tau) to the samples m around it; a slope
// change of c (per sample) by adding c * Q(m - tau). Both vanish outside
// |x| < H, the kernel's half-width:
//
//   FW_BLEP_LINEAR  H = 1: the 2-sample PolyBLEP / PolyBLAMP (a triangular
//                   kernel); no delay. The ECO setting.
//   FW_BLEP_HIGH    H = 3: a Kaiser-windowed sinc (6 samples), much less
//                   aliasing; the samples before the corner are corrected
//                   too, so the output runs H - 1 = 2 samples late. HIGH.
//
// `after`: whether sample m comes after the corner (its naive value already
// includes the jump) - passed in, not derived from the sign of x, so a
// corner exactly on a sample is counted once.

#define FW_BLEP_HIGH_H 3

typedef enum { FW_BLEP_LINEAR = 0, FW_BLEP_HIGH = 1 } FwBlepKind;

// Build the HIGH tables (once; setup time, not the audio thread).
void fw_blep_init(void);
int fw_blep_half_width(FwBlepKind k);
// Step residual (band-limited step minus the naive one), for a step of 1.
float fw_blep_step(FwBlepKind k, float x, int after);
// Ramp residual, for a slope change of 1 per sample (symmetric in x).
float fw_blep_ramp(FwBlepKind k, float x);

#endif
