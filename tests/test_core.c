// Core infrastructure: params + smoothing, SPSC ring, module interface,
// rack, drift.

#include <math.h>
#include <string.h>

#include "dsp/drift.h"
#include "dsp/dsp_math.h"
#include "dsp/module.h"
#include "dsp/param.h"
#include "dsp/rack.h"
#include "dsp/spsc_ring.h"
#include "dsp/vca.h"
#include "test.h"

static const FwParamDesc d_lin = {"LIN", "", -2.0f, 6.0f, 1.0f, FW_CURVE_LINEAR, 10.0f};
static const FwParamDesc d_exp = {"EXP", "Hz", 20.0f, 20000.0f, 1000.0f, FW_CURVE_EXP, 10.0f};
static const FwParamDesc d_sq = {"SQ", "dB", 0.0f, 2.0f, 1.0f, FW_CURVE_SQUARE, 10.0f};
static const FwParamDesc d_step = {"STEP", "st", -24.0f, 24.0f, 0.0f, FW_CURVE_STEP, 0.0f};

void test_param_mapping(void) {
    const FwParamDesc* all[] = {&d_lin, &d_exp, &d_sq, &d_step};
    for (int i = 0; i < 4; ++i) {
        const FwParamDesc* d = all[i];
        CHECK_NEAR(fw_param_map(d, 0.0f), d->min, 1e-3);
        CHECK_NEAR(fw_param_map(d, 1.0f), d->max, 1e-2);
        CHECK_NEAR(fw_param_map(d, fw_param_unmap(d, d->def)), d->def, 1e-2 * fabsf(d->def) + 1e-3);
    }
    // Exponential: the middle of the knob is the geometric mean.
    CHECK_NEAR(fw_param_map(&d_exp, 0.5f), sqrtf(20.0f * 20000.0f), 1.0);
    // Step params land on whole numbers.
    float v = fw_param_map(&d_step, 0.51f);
    CHECK_NEAR(v, roundf(v), 1e-6);
    // Out-of-range positions are clamped.
    CHECK_NEAR(fw_param_map(&d_lin, 1.5f), 6.0f, 1e-6);
}

void test_fast_math(void) {
    // The inline functions used per sample match libm closely.
    double worst_exp2 = 0, worst_sin = 0, worst_tan = 0, worst_tanh = 0;
    for (int i = -20000; i <= 20000; ++i) {
        float x = i * 0.001f; // -20..20 octaves
        double ref = exp2((double)x);
        worst_exp2 = fmax(worst_exp2, fabs(fw_exp2f(x) - ref) / ref);
        float t = i * 0.0001f; // several periods, both signs
        worst_sin = fmax(worst_sin, fabs(fw_sin2pi(t) - sin(2.0 * 3.14159265358979 * t)));
        float th = i * 0.0005f; // -10..10
        worst_tanh = fmax(worst_tanh, fabs(fw_tanh(th) - tanh((double)th)));
    }
    for (int i = 0; i <= 4500; ++i) {
        float x = i * 0.0001f; // 0..0.45 (cutoff up to 0.45 fs)
        double ref = tan(3.14159265358979 * x);
        worst_tan = fmax(worst_tan, fabs(fw_tan_pi(x) - ref) / fmax(ref, 1e-3));
    }
    printf("    worst error: exp2 %.2g rel, sin %.2g abs, tan %.2g rel, tanh %.2g abs\n", worst_exp2, worst_sin,
           worst_tan, worst_tanh);
    CHECK(worst_exp2 < 4e-7);  // < 0.0007 cents of pitch error
    CHECK(worst_sin < 5e-7);   // < -125 dB
    CHECK(worst_tan < 2e-6);
    CHECK(worst_tanh < 2e-6);
    CHECK(fw_exp2f(-200.0f) == 0.0f);
    CHECK(fw_round_int(-2.5f) == -3 && fw_round_int(2.4f) == 2);
}

void test_param_smoothing(void) {
    FwParam p;
    fw_param_init(&p, &d_exp, 48000.0f);
    CHECK_NEAR(fw_param_next(&p), 1000.0f, 0.5);

    // UI jumps the knob to the top: the audio side glides there, with no big step.
    fw_param_set_norm(&p, 1.0f);
    float prev = 1000.0f, max_ratio = 1.0f, v = 0.0f;
    for (int i = 0; i < 48000; ++i) {
        v = fw_param_next(&p);
        float r = v / prev;
        if (r > max_ratio) max_ratio = r;
        prev = v;
    }
    CHECK_NEAR(v, 20000.0f, 1.0);
    // 10 ms smoothing: per-sample change stays well under 1% (no zipper).
    CHECK(max_ratio < 1.01f);
    // After 50 ms (5 time constants), within 1% of the octave span.
    fw_param_set_norm(&p, 0.0f);
    for (int i = 0; i < 2400; ++i) v = fw_param_next(&p);
    CHECK(fw_param_map(&d_exp, p.pos) < 20.0f * powf(1000.0f, 0.01f));

    // Block advance matches the per-sample path.
    FwParam a, b;
    fw_param_init(&a, &d_lin, 48000.0f);
    fw_param_init(&b, &d_lin, 48000.0f);
    fw_param_set_norm(&a, 1.0f);
    fw_param_set_norm(&b, 1.0f);
    float va = 0, vb = 0;
    for (int i = 0; i < 64; ++i) va = fw_param_next(&a);
    vb = fw_param_advance(&b, 64);
    CHECK_NEAR(va, vb, 1e-3);

    // Snap jumps immediately.
    fw_param_set_value(&a, -2.0f);
    fw_param_snap(&a);
    CHECK_NEAR(fw_param_next(&a), -2.0f, 1e-6);

    // Target reads back for the UI.
    fw_param_set_value(&a, 3.0f);
    CHECK_NEAR(fw_param_target_value(&a), 3.0f, 1e-4);
}

void test_param_format(void) {
    char buf[32];
    fw_param_format(&d_exp, 1250.0f, buf, sizeof buf);
    CHECK(strcmp(buf, "1.25 kHz") == 0);
    const FwParamDesc ds = {"T", "s", 0.001f, 10.0f, 0.1f, FW_CURVE_EXP, 0};
    fw_param_format(&ds, 0.35f, buf, sizeof buf);
    CHECK(strcmp(buf, "350 ms") == 0);
    fw_param_format(&d_sq, 0.5f, buf, sizeof buf);
    CHECK(strcmp(buf, "-6.0 dB") == 0);
    fw_param_format(&d_sq, 0.0f, buf, sizeof buf);
    CHECK(strcmp(buf, "-inf dB") == 0);
}

void test_ring(void) {
    FwRing r;
    uint32_t store[8];
    CHECK(fw_ring_init(&r, store, 6, sizeof(uint32_t)) == -1); // not a power of two
    CHECK(fw_ring_init(&r, store, 8, sizeof(uint32_t)) == 0);
    uint32_t in[20], out[20];
    for (uint32_t i = 0; i < 20; ++i) in[i] = 100 + i;

    CHECK(fw_ring_write(&r, in, 5) == 5);
    CHECK(fw_ring_available(&r) == 5);
    CHECK(fw_ring_read(&r, out, 3) == 3);
    CHECK(out[0] == 100 && out[2] == 102);
    // Wrap around the end of storage.
    CHECK(fw_ring_write(&r, in + 5, 6) == 6);
    CHECK(fw_ring_space(&r) == 0);
    // Full: extra items are dropped and counted.
    CHECK(fw_ring_write(&r, in, 3) == 0);
    CHECK(fw_ring_dropped(&r) == 3);
    CHECK(fw_ring_read(&r, out, 20) == 8);
    for (uint32_t i = 0; i < 8; ++i) CHECK(out[i] == 103 + i);
    CHECK(fw_ring_available(&r) == 0);

    fw_ring_write(&r, in, 4);
    fw_ring_discard(&r);
    CHECK(fw_ring_available(&r) == 0);

    // Multi-word items (stereo frames).
    FwRing f;
    float fs[4 * 2];
    fw_ring_init(&f, fs, 4, 2 * sizeof(float));
    float frames[6] = {1, -1, 2, -2, 3, -3}, back[6] = {0};
    CHECK(fw_ring_write(&f, frames, 3) == 3);
    CHECK(fw_ring_read(&f, back, 3) == 3);
    CHECK(back[4] == 3.0f && back[5] == -3.0f);
}

void test_module_interface(void) {
    FwVca a, b;
    fw_vca_init(&a, "A", 48000.0f);
    fw_vca_init(&b, NULL, 48000.0f);
    CHECK(strcmp(b.m.label, "VCA") == 0);
    // Unpatched inputs read zeros, never NULL.
    CHECK(!fw_input_connected(&a.m, FW_VCA_IN_AUDIO));
    CHECK(a.m.in[FW_VCA_IN_CV][FW_BLOCK - 1] == 0.0f);
    CHECK(fw_connect(&a.m, FW_VCA_OUT_AUDIO, &b.m, FW_VCA_IN_AUDIO) == 0);
    CHECK(fw_input_connected(&b.m, FW_VCA_IN_AUDIO));
    CHECK(b.m.in[FW_VCA_IN_AUDIO] == a.m.out[FW_VCA_OUT_AUDIO]);
    CHECK(fw_connect(&a.m, 5, &b.m, 0) == -1);
    CHECK(fw_connect(&a.m, 0, &b.m, 7) == -1);
    fw_disconnect(&b.m, FW_VCA_IN_AUDIO);
    CHECK(!fw_input_connected(&b.m, FW_VCA_IN_AUDIO));
    CHECK(fw_find_input(&a.m, "cv") == FW_VCA_IN_CV);
    CHECK(fw_find_output(&a.m, "out") == FW_VCA_OUT_AUDIO);
    CHECK(fw_find_param(&a.m, "RESP") == FW_VCA_P_RESPONSE);
    CHECK(fw_find_param(&a.m, "nope") == -1);
}

// A module that records the order it was processed in.
static int g_order[4], g_order_n;
typedef struct {
    FwModule m;
    int id;
} OrderMod;
static void order_process(FwModule* m, int n) {
    (void)n;
    g_order[g_order_n++] = ((OrderMod*)m)->id;
}
static const FwModuleClass k_order_cls = {"ORDER", 0, 0, 0, NULL, NULL, NULL, NULL, order_process,
                                          NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL};

void test_rack(void) {
    FwRack r;
    OrderMod mods[3];
    fw_rack_init(&r);
    for (int i = 0; i < 3; ++i) {
        fw_module_init(&mods[i].m, &k_order_cls, NULL, 48000.0f);
        mods[i].id = i;
        CHECK(fw_rack_add(&r, &mods[i].m) == i);
    }
    g_order_n = 0;
    fw_rack_process(&r, FW_BLOCK);
    CHECK(g_order_n == 3 && g_order[0] == 0 && g_order[1] == 1 && g_order[2] == 2);
}

void test_drift(void) {
    FwDrift a, b;
    fw_drift_seed(&a, 1234);
    fw_drift_seed(&b, 1234);
    float prev = fw_drift_value(&a), max_step = 0.0f, lo = 0, hi = 0;
    int same = 1;
    for (int i = 0; i < 48000 * 20 / 64; ++i) { // 20 s in 64-sample steps
        fw_drift_advance(&a, 64.0f / 48000.0f, 0.5f);
        fw_drift_advance(&b, 64.0f / 48000.0f, 0.5f);
        float v = fw_drift_value(&a);
        if (v != fw_drift_value(&b)) same = 0;
        if (fabsf(v - prev) > max_step) max_step = fabsf(v - prev);
        lo = fminf(lo, v);
        hi = fmaxf(hi, v);
        prev = v;
    }
    CHECK(same);
    CHECK(lo >= -1.0f && hi <= 1.0f);
    CHECK(hi - lo > 0.5f);     // it actually wanders
    CHECK(max_step < 0.01f);   // and smoothly
}
