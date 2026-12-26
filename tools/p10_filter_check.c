// gcc -std=c17 -O2 -Isrc tools/p10_filter_check.c src/dsp/p10_filter.c src/dsp/oversample.c -lm
#include <math.h>
#include <stdio.h>
#include "dsp/p10_filter.h"

#define SR 48000

// hz > 0: the output's level at that frequency. hz = 0: peak with silent input.
static float level(float hz, float cut, float res) {
    FwP10Filter f;
    fw_p10_filter_init(&f, SR);
    double re = 0, im = 0, peak = 0;
    for (int n = 0; n < 2 * SR; n++) {
        double ph = 6.283185307179586 * hz * n / SR;
        float in = hz > 0 ? 0.05f * (float)sin(ph) : 0.0f;
        float out = fw_p10_filter_tick(&f, in, cut, res);
        if (n < SR) continue;
        re += out * cos(ph), im += out * sin(ph);
        if (fabsf(out) > peak) peak = fabsf(out);
    }
    return (float)(hz > 0 ? 2 * sqrt(re * re + im * im) / SR : peak);
}

int main(void) {
    float pass = level(50, 1000, 0), at = level(1000, 1000, 0);
    float a = level(4000, 1000, 0), b = level(8000, 1000, 0);
    printf("at cutoff: %.1f dB (ideal -12)\n", 20 * log10f(at / pass));
    printf("slope 4k-8k: %.1f dB/oct (ideal about -24)\n", 20 * log10f(b / a));
    for (int r = 5; r <= 10; r++) printf("res %d, silent input: peak %.4f\n", r, level(0, 1000, (float)r));
}
