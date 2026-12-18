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

// ---------------------------------------------------------------- 2x or 4x
//
// For the 6a stages (LADDER, VCF drive, VCA / MIXER saturation): a lighter
// first half-band than the 2x above (63 taps, Kaiser beta 8: flat to 20 kHz,
// -80 dB from 28 kHz; half the work and half the latency), and for 4x a
// second, short half-band (31 taps, Kaiser beta 7) between 2x and 4x: there
// the wanted band (< 24 kHz) is far below that stage's Nyquist (96 kHz), so
// a short filter suffices. Latency, round trip: 2x 31 samples (0.65 ms),
// 4x 38.5 samples (0.8 ms) at the base rate.
//
// The factor can change between calls (fw_osn_set_factor): the second stage
// starts from silence then, a click-sized transient at most (the quality
// setting is changed rarely).

#define FW_OSA_TAPS 63                     // 4k + 3
#define FW_OSA_PHASE ((FW_OSA_TAPS + 1) / 2) // 32
#define FW_OSA_DELAY ((FW_OSA_TAPS - 1) / 4) // 15
#define FW_OSA_KAISER_BETA 8.0
#define FW_OS2_TAPS 31                     // 4k + 3
#define FW_OS2_PHASE ((FW_OS2_TAPS + 1) / 2) // 16
#define FW_OS2_DELAY ((FW_OS2_TAPS - 1) / 4) // 7
#define FW_OS2_KAISER_BETA 7.0
#define FW_OS_MAX_FACTOR 4

typedef struct {
    float hist[FW_OS2_PHASE * 2];
    int pos;
} FwFirLine2;

typedef struct {
    float hist[FW_OSA_PHASE * 2];
    int pos;
} FwFirLineA;

typedef struct {
    FwFirLineA a_up, a_down_a, a_down_b; // 1x <-> 2x
    FwFirLine2 b_up;             // 2x -> 4x interpolator (fed both 2x samples in turn)
    FwFirLine2 b_down_a, b_down_b;
    int factor;                  // 2 or 4
} FwOversampler;

void fw_osn_init(FwOversampler* os, int factor);
void fw_osn_set_factor(FwOversampler* os, int factor); // resets the second stage if it changes
// One base-rate sample in, `factor` oversampled samples out (oldest first).
void fw_osn_up(FwOversampler* os, float x, float* out);
// `factor` oversampled samples in, one base-rate sample out.
float fw_osn_down(FwOversampler* os, const float* in);
// Round-trip delay (up, then down) at factor 2 or 4, in base-rate samples:
// the group delay of the linear-phase filters, measured once from an
// impulse (the centroid of the response). Call from a module's init (not
// the audio thread) the first time.
float fw_osn_latency(int factor);
// The stages' kernels (FW_OSA_TAPS / FW_OS2_TAPS, unity DC gain), for tests.
const float* fw_osa_kernel(void);
const float* fw_os2_kernel(void);

// ---------------------------------------------------------------- four at once (7a)
//
// Four FwOversamplers run side by side, one per SIMD lane (dsp/simd.h): the
// same filters, the same order of operations, so each lane's output is bit
// for bit its own FwOversampler's. The voices keep their own FwOversampler
// (the state that lasts); a block gathers four of them into the lanes and
// scatters them back after (the windows are re-based: same content).

typedef struct {
    float hist[FW_OSA_PHASE * 2][4];
    int pos;
} FwFirLineA4;

typedef struct {
    float hist[FW_OS2_PHASE * 2][4];
    int pos;
} FwFirLine24;

typedef struct {
    FwFirLineA4 a_up, a_down_a, a_down_b;
    FwFirLine24 b_up, b_down_a, b_down_b;
    int factor; // 2 or 4: every lane's (they must agree)
} FwOversampler4;

// v[lane]: the four voices' oversamplers, all at the same factor.
void fw_osn4_gather(FwOversampler4* o, FwOversampler* const v[4]);
void fw_osn4_scatter(const FwOversampler4* o, FwOversampler* const v[4]);
// In and out lane-interleaved: x[lane]; out[k * 4 + lane], k < factor.
void fw_osn4_up(FwOversampler4* o, const float* x, float* out);
void fw_osn4_down(FwOversampler4* o, const float* in, float* y);

#endif
