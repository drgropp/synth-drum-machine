#ifndef FW_P10_OSC_H
#define FW_P10_OSC_H
// The Prophet-10 style oscillator pair of one voice. Waves stack at full
// level, pulse width 1..99%, and A can hard sync to B. Saw, pulse and sync
// steps are band-limited (PolyBLEP); triangle corners are not yet.
// Output is one sample late.

enum { FW_P10_SAW = 1, FW_P10_PULSE = 2, FW_P10_TRI = 4 };

typedef struct {
    double phase;
    float held; // the sample waiting for a possible correction
} FwP10Osc;

typedef struct {
    float hz_a, hz_b;
    float pw_a, pw_b;     // 0.01..0.99
    int waves_a, waves_b; // FW_P10_* bits (A has no triangle on the panel)
    int sync;
} FwP10OscSettings;

typedef struct {
    FwP10Osc a, b;
} FwP10OscPair;

void fw_p10_osc_tick(FwP10OscPair* p, const FwP10OscSettings* s, float sample_rate,
                     float* out_a, float* out_b);

#endif
