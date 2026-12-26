#ifndef FW_P10_FILTER_H
#define FW_P10_FILTER_H
// 4-pole lowpass in the style of the CEM3320: four OTA stages with feedback.
// First version, from the 1981 manual's behaviour, not yet matched to hardware.
// Knobs use the panel's 0..10 scale. Runs 4x oversampled.

#include "dsp/oversample.h"

typedef struct {
    float s[4];
    float rate; // base sample rate
    FwOversampler os;
} FwP10Filter;

void fw_p10_filter_init(FwP10Filter* f, float sample_rate);
// Cutoff in Hz for a knob position: 10 octaves (knob law is provisional).
float fw_p10_cutoff_hz(float knob);
float fw_p10_filter_tick(FwP10Filter* f, float in, float cutoff_hz, float res_knob);

#endif
