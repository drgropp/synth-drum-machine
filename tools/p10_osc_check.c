// gcc -std=c17 -O2 -Isrc tools/p10_osc_check.c src/dsp/p10_osc.c -lm
#include <math.h>
#include <stdio.h>
#include "dsp/p10_osc.h"

#define SR 48000
static float a[SR], b[SR];
static int failed;

static void render(FwP10OscSettings s) {
    FwP10OscPair p = {0};
    for (int n = 0; n < SR; n++) fw_p10_osc_tick(&p, &s, SR, &a[n], &b[n]);
}

static void check(const char* what, int ok) {
    printf("%s %s\n", ok ? "pass" : "FAIL", what);
    failed += !ok;
}

int main(void) {
    render((FwP10OscSettings){100, 100, 0.01f, 0.5f, FW_P10_PULSE, FW_P10_SAW, 0});
    int high = 0, rises = 0;
    for (int n = 1; n < SR; n++) {
        high += a[n] > 0;
        rises += b[n - 1] > 0 && b[n] <= 0; // the saw's fall
    }
    check("1% pulse width", fabs(high / (double)SR - 0.01) < 0.003);
    check("100 Hz saw", rises >= 99 && rises <= 101);

    // B at 100 Hz (480 samples): a synced A must repeat with B's period.
    render((FwP10OscSettings){273, 100, 0.9f, 0.5f, FW_P10_SAW | FW_P10_PULSE, FW_P10_SAW, 1});
    float worst = 0, peak = 0;
    for (int n = 960; n < SR; n++) {
        worst = fmaxf(worst, fabsf(a[n] - a[n - 480]));
        peak = fmaxf(peak, fabsf(a[n]));
    }
    check("sync follows B", worst < 0.001f);
    check("stacked waves stay in range", peak > 1.5f && peak < 2.6f);
    return failed != 0;
}
