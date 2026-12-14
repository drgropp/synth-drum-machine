#ifndef FW_OUTPUT_H
#define FW_OUTPUT_H
// Output stage: volts -> digital full scale.
//
//   in (V) * 0.1  -> DC blocker (5 Hz) -> LEVEL -> soft limiter (2x oversampled)
//
// A 10 Vpp signal sits at -6 dBFS. The limiter is a soft knee: transparent
// below the knee (-3 dBFS), then bends smoothly toward a -0.1 dBFS ceiling.
// Being a nonlinearity it runs at 2x and is decimated, so it does not alias.
//
// Outputs "l" and "r" are the final samples (+/-1.0, not volts). The R input
// is normalled to L: unpatched R copies L, giving mono to both sides.
//
// Meters: per-channel peak (post-limiter) and pre-limiter peak, kept as
// atomics. The UI reads-and-resets them with fw_output_take_peaks().

#include <stdatomic.h>

#include "dsp/module.h"
#include "dsp/oversample.h"

#define FW_OUT_KNEE 0.7071f     // -3 dBFS
#define FW_OUT_CEILING 0.98855f // -0.1 dBFS
#define FW_OUT_VOLTS_TO_FS 0.1f

enum { FW_OUT_IN_L, FW_OUT_IN_R, FW_OUT_NUM_IN };
enum { FW_OUT_OUT_L, FW_OUT_OUT_R, FW_OUT_NUM_OUT };
enum { FW_OUT_P_LEVEL, FW_OUT_NUM_PARAMS };

typedef struct {
    FwModule m;
    float dc_x1[2], dc_y1[2], dc_r;
    FwOversampler2x os[2];
    atomic_uint peak[2];   // float bits
    atomic_uint peak_pre;  // float bits, max of both channels before the limiter
} FwOutput;

extern const FwModuleClass fw_output_class;

void fw_output_init(FwOutput* o, const char* label, float sample_rate);

// The limiter's transfer curve (memoryless), for tests.
float fw_soft_limit(float x);

// UI thread: read the peaks since the last call and reset them.
void fw_output_take_peaks(FwOutput* o, float* peak_l, float* peak_r, float* peak_pre);

#endif
