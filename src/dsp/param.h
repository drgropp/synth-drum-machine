#ifndef FW_PARAM_H
#define FW_PARAM_H
// Parameters: lock-free hand-off from the UI thread to the audio thread, plus
// smoothing.
//
// Every param has a normalized position in [0, 1] (what a knob shows) and a
// value (position mapped through the param's curve into its real range).
//
//   UI thread    : param_set_norm() / param_get_norm()  -> one atomic word
//   audio thread : param_next() per sample or param_advance() per block
//
// The audio thread smooths the *position* with a one-pole filter, then maps
// it. So an exponential param (cutoff, times) glides evenly in octaves/decades,
// and no knob move ever produces a step (zipper noise or clicks).

#include <stdatomic.h>
#include <stdint.h>

typedef enum {
    FW_CURVE_LINEAR, // min + (max - min) * p
    FW_CURVE_EXP,    // min * (max / min)^p      (min, max > 0)
    FW_CURVE_SQUARE, // min + (max - min) * p^2  (fine control near min, allows 0)
    FW_CURVE_STEP    // linear, rounded to whole numbers (no smoothing glide)
} FwCurve;

typedef struct {
    const char* name;  // short label shown under the knob
    const char* unit;  // "Hz", "s", "dB", "st", "ct", "%", "" ... or, for a step
                       // param, a choice list "|sine|tri|saw" (labels of min, min + 1, ...)
    float min, max, def;
    FwCurve curve;
    float smooth_ms;   // smoothing time constant, 0 = none
} FwParamDesc;

typedef struct {
    const FwParamDesc* desc;
    atomic_uint target; // float bits of the target position (written by UI)
    float pos;          // smoothed position (audio thread only)
    float coeff;        // per-sample smoothing coefficient
    float value;        // last mapped value (audio thread only)
    float log2_ratio;   // log2(max / min) for FW_CURVE_EXP (fast mapping)
} FwParam;

void fw_param_init(FwParam* p, const FwParamDesc* d, float sample_rate);
// A two-way param shown as a switch: "on/off", or a choice of two ("|PLAY|OWN").
int fw_param_is_switch(const FwParamDesc* d);

// Position <-> value mapping (pure functions, any thread).
float fw_param_map(const FwParamDesc* d, float pos);
float fw_param_unmap(const FwParamDesc* d, float value);

// --- any thread (lock-free) ---
void fw_param_set_norm(FwParam* p, float pos);
float fw_param_get_norm(const FwParam* p);
void fw_param_set_value(FwParam* p, float value);
float fw_param_target_value(const FwParam* p);

// --- audio thread only ---
// Advance smoothing by one sample, return the mapped value.
float fw_param_next(FwParam* p);
// Advance smoothing by n samples at once, return the mapped value. For
// params whose effect is computed once per block (e.g. envelope rates).
float fw_param_advance(FwParam* p, int n);
// Jump to the target with no smoothing (on reset / patch load).
void fw_param_snap(FwParam* p);

// Format "value unit" for display, e.g. "1.25 kHz", "350 ms", "-6.0 dB".
// Label i of a choice-list param into buf (1), or 0 if it has none.
int fw_param_choice(const FwParamDesc* d, int i, char* buf, int buflen);
void fw_param_format(const FwParamDesc* d, float value, char* buf, int buflen);

#endif
