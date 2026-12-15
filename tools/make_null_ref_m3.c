// Renders the null-test scenario (tests/null_scenario.h) through the
// milestone-3 hard-wired patch and writes the left channel as raw float32
// little-endian to tests/data/null_ref_m3.f32.
//
// It builds against the milestone-3 sources (commit 5e88ca3), e.g.:
//   git archive 5e88ca3 | tar -x -C /tmp/m3
//   gcc -std=c17 -O2 -I/tmp/m3/src -Itests tools/make_null_ref_m3.c \
//       /tmp/m3/src/{dsp,midi,io,engine}/*.c -o make_null_ref -lm
// Not part of the normal build.

#include <stdio.h>
#include <math.h>
#include <stdlib.h>

#include "engine/engine.h"
#include "null_scenario.h"

static double g_now;
static double fake_now(void) { return g_now; }

int main(int argc, char** argv) {
    static FwEngine e;
    fw_engine_init(&e, NULL_SR);
    e.now = fake_now;
    null_scenario(&e);
    float* out = malloc(sizeof(float) * NULL_TOTAL);
    float st[2 * NULL_FRAMES];
    for (int pos = 0; pos < NULL_TOTAL; pos += NULL_FRAMES) {
        g_now = (double)(pos + NULL_FRAMES) / NULL_SR;
        fw_engine_render(&e, st, NULL_FRAMES);
        for (int s = 0; s < NULL_FRAMES; ++s) out[pos + s] = st[2 * s];
    }
    FILE* f = fopen(argc > 1 ? argv[1] : "tests/data/null_ref_m3.f32", "wb");
    if (!f) return 1;
    fwrite(out, sizeof(float), NULL_TOTAL, f);
    fclose(f);
    double peak = 0;
    for (int i = 0; i < NULL_TOTAL; ++i) peak = fabs(out[i]) > peak ? fabs(out[i]) : peak;
    printf("wrote %d samples, peak %.4f, kick hits %u\n", NULL_TOTAL, peak, fw_kick_hits(&e.patch.kick));
    return 0;
}
