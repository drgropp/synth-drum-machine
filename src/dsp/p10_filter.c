#include "dsp/p10_filter.h"

#include <math.h>
#include <string.h>

#define P10_PI 3.14159265f

void fw_p10_filter_init(FwP10Filter* f, float sample_rate) {
    memset(f->s, 0, sizeof f->s);
    f->rate = sample_rate;
    fw_osn_init(&f->os, 4);
}

float fw_p10_cutoff_hz(float knob) {
    return 16.0f * powf(2.0f, knob);
}

float fw_p10_filter_tick(FwP10Filter* f, float in, float cutoff_hz, float res_knob) {
    float buf[FW_OS_MAX_FACTOR];
    float sr = f->rate * 4.0f;
    float fc = fminf(fmaxf(cutoff_hz, 10.0f), 0.45f * f->rate);
    float g = tanf(P10_PI * fc / sr);
    float G = g / (1.0f + g);
    float k = res_knob * (4.0f / 7.0f); // oscillation starts at 7 (manual)
    float G4 = G * G * G * G;

    fw_osn_up(&f->os, in, buf);
    for (int i = 0; i < 4; i++) {
        // Solve the linear feedback loop, then saturate the input pair.
        float S = (G * G * G * f->s[0] + G * G * f->s[1] + G * f->s[2] + f->s[3]) / (1.0f + g);
        // The tiny offset lets self-oscillation start from silence.
        float x = tanhf((buf[i] + 1e-6f - k * S) / (1.0f + k * G4));
        for (int n = 0; n < 4; n++) {
            float v = (x - f->s[n]) * G;
            float y = v + f->s[n];
            f->s[n] = y + v;
            x = y;
        }
        buf[i] = x;
    }
    return fw_osn_down(&f->os, buf);
}
