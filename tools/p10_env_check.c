// gcc -std=c17 -O2 -Isrc tools/p10_env_check.c src/dsp/p10_env.c -lm
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "dsp/p10_env.h"

#define SR 48000
static int failed;

static void check(const char* what, int ok) {
    printf("%s %s\n", ok ? "pass" : "FAIL", what);
    failed += !ok;
}

int main(void) {
    check("knob 0 is 1 ms", fabsf(fw_p10_env_seconds(0) - 0.001f) < 1e-6f);
    check("knob 10 is 30 s", fabsf(fw_p10_env_seconds(10) - 30.0f) < 0.01f);

    FwP10Env e = {0};
    FwP10EnvSettings s = {5, 5, 5, 5};
    int want = (int)(fw_p10_env_seconds(5) * SR), n = 0;
    while (fw_p10_env_tick(&e, &s, 1, SR) < 1.0f && n < 10 * SR) n++;
    check("attack reaches peak on time", abs(n - want) < want / 50);

    for (n = 0; n < 2 * want; n++) fw_p10_env_tick(&e, &s, 1, SR);
    check("settles at sustain", fabsf(e.level - 0.5f) < 0.001f);

    for (n = 0; n < want; n++) fw_p10_env_tick(&e, &s, 0, SR);
    check("release is -60 dB on time", fabsf(e.level - 0.0005f) < 0.00005f);

    // A new note during release carries on from where it is: no jump.
    float before = e.level, after = fw_p10_env_tick(&e, &s, 1, SR);
    check("retrigger does not click", after > before && after - before < 0.02f);

    check("VCA is silent when closed", fw_p10_vca(1.0f, 0.0f) == 0.0f);
    return failed != 0;
}
