#ifndef FW_OVERSAMPLE_H
#define FW_OVERSAMPLE_H
// 2x oversampling for nonlinear stages, using a windowed-sinc half-band FIR
// for both interpolation and decimation. Run the nonlinearity on the two
// samples in between: the harmonics it creates above the original Nyquist
// are filtered out instead of folding back as aliasing.
//
// 127 taps, Kaiser window (beta 8.5): flat (+/-0.01 dB) to ~21 kHz, about
// -85 dB stopband from ~26 kHz (at 48 kHz base rate). Latency: 63 base-rate
// samples (1.3 ms) round trip.
//
// Implemented polyphase. In a half-band filter every other tap is zero
// except the centre (0.5), so each direction is one 64-tap FIR on one phase
// plus a pure delay on the other phase: 128 multiply-adds per sample in and
// out, instead of 381 for the direct form.

#define FW_OS_TAPS 127 // must be 4k + 3 for a half-band with nonzero end taps
#define FW_OS_PHASE ((FW_OS_TAPS + 1) / 2) // 64 nonzero side taps
#define FW_OS_DELAY ((FW_OS_TAPS - 1) / 4) // 31: centre tap delay in base samples
#define FW_OS_KAISER_BETA 8.5

// Doubled history buffer: the newest FW_OS_PHASE samples are always
// contiguous at hist[pos .. pos + FW_OS_PHASE), newest first.
typedef struct {
    float hist[FW_OS_PHASE * 2];
    int pos;
} FwFirLine;

typedef struct {
    FwFirLine up;       // base-rate input, for the interpolator
    FwFirLine down_b;   // second (odd) 2x samples, for the decimator FIR
    FwFirLine down_a;   // first (even) 2x samples, for the decimator delay
} FwOversampler2x;

void fw_os_init(FwOversampler2x* os);
// One base-rate sample in, two 2x-rate samples out.
void fw_os_up(FwOversampler2x* os, float x, float out2[2]);
// Two 2x-rate samples in, one base-rate sample out.
float fw_os_down(FwOversampler2x* os, const float in2[2]);

// The full direct-form kernel (normalized to unity DC gain), for tests.
const float* fw_os_kernel(void);

#endif
