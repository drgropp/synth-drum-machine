#ifndef FW_DRIVE_H
#define FW_DRIVE_H
// DRIVE: a stereo saturation / distortion module.
//
//   inputs : l, r (r unpatched: copies l)
//   outputs: l, r
//   knobs  : DRIVE (0..36 dB into the curve), CURVE (SOFT / HARD / FOLD /
//            TUBE: dsp/shaper.h), TONE (tilt after the curve: dark .. flat
//            at 50% .. bright), MIX (dry / driven), LEVEL (output)
//
// The curve runs oversampled (ECO 2x, HIGH 4x: dsp/quality.h), so even FOLD
// at full drive stays clean of aliases; the dry path is delayed to match
// the oversampler (no comb filtering at MIX settings in between). A 10 Hz
// DC blocker after the curve removes TUBE's offset. Signals are scaled so
// +/-5 V is the curve's full level.

#include "dsp/module.h"
#include "dsp/oversample.h"

enum { FW_DRV_IN_L, FW_DRV_IN_R, FW_DRV_NUM_IN };
enum { FW_DRV_OUT_L, FW_DRV_OUT_R, FW_DRV_NUM_OUT };
enum { FW_DRV_P_DRIVE, FW_DRV_P_CURVE, FW_DRV_P_TONE, FW_DRV_P_MIX, FW_DRV_P_LEVEL, FW_DRV_NUM_PARAMS };

#define FW_DRV_DRY_DELAY 64 // ring for the dry path (>= the oversampler latency)

typedef struct {
    FwOversampler os;
    float tone_lp;      // tilt filter state
    float dc_x1, dc_y1; // DC blocker
    float dry[FW_DRV_DRY_DELAY];
} FwDriveChan;

// Poly (7a): channel k of l / r runs through ch[2k] / ch[2k + 1].
typedef struct {
    FwModule m;
    FwDriveChan ch[2 * FW_MAX_CHANNELS];
    int n_ch;
    float poly[FW_DRV_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
    int dry_pos;
    float dc_r;
    int force_1x; // tests: the curve at the base rate (aliasing comparison)
} FwDrive;

extern const FwModuleClass fw_drive_class;
void fw_drive_init(FwDrive* d, const char* label, float sample_rate);

#endif
