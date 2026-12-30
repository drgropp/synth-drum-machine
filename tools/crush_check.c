// Build with the engine sources (see the DSP list in the Makefile).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "dsp/crush.h"
#include "engine/engine.h"
#include "engine/patch_file.h"

static FwEngine e;
static FwCrush c;

// 4 bits and 12 kHz at 48 kHz: at most 17 levels, each held 4 samples.
static int check_sound(void) {
    static float in[FW_BLOCK];
    for (int i = 0; i < FW_BLOCK; ++i) in[i] = 5.0f * sinf(i * 0.11f);
    fw_crush_init(&c, "c", 48000);
    fw_param_set_value(&c.m.params[FW_CRUSH_P_BITS], 4.0f);
    for (int k = 0; k < 200; ++k) fw_module_process(&c.m, FW_BLOCK); // knobs settle
    c.m.in[0] = c.m.in[1] = in;
    fw_module_process(&c.m, FW_BLOCK);
    const float* out = c.m.out[0];
    int bad = 0, changes = 0;
    for (int i = 0; i < FW_BLOCK; ++i) {
        const float q = out[i] / 0.625f; // the 4-bit step
        bad += fabsf(q - roundf(q)) > 1e-4f;
        changes += i > 0 && out[i] != out[i - 1];
    }
    const int ok = !bad && changes > 0 && changes <= FW_BLOCK / 4;
    printf("%s 4 bits, held samples (%d changes in %d)\n", ok ? "pass" : "FAIL", changes, FW_BLOCK);
    return !ok;
}

int main(void) {
    fw_engine_init(&e, 48000);
    FwPatchLoadInfo info = {0};
    const char* patch = "fernwire-patch 2\nmodule 1 CRUSH 0 0 \"CRUSH\"\nparam 1 \"BITS\" 4\n";
    FILE* f = fopen("crush_check.fwp", "w");
    if (!f) return 1;
    fputs(patch, f);
    fclose(f);
    int r = fw_patch_load_file(&e, "crush_check.fwp", &info);
    remove("crush_check.fwp");
    printf("%s CRUSH loads from a patch\n", r == 0 && info.skipped == 0 ? "pass" : "FAIL");
    return check_sound() || r != 0 || info.skipped != 0;
}
