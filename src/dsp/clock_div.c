#include "dsp/clock_div.h"

#include <string.h>

#include "dsp/dsp_math.h"

#define TRIG_MS 2.0f

static const FwPortDesc k_in[FW_CDIV_NUM_IN] = {
    {"clock", FW_PORT_GATE, 0.0f, 0},
    {"reset", FW_PORT_GATE, 0.0f, 0},
};
static const FwPortDesc k_out[FW_CDIV_NUM_OUT] = {
    {"/2", FW_PORT_GATE, 0.0f, 0}, {"/3", FW_PORT_GATE, 0.0f, 0}, {"/4", FW_PORT_GATE, 0.0f, 0},
    {"/8", FW_PORT_GATE, 0.0f, 0}, {"/16", FW_PORT_GATE, 0.0f, 0}, {"x2", FW_PORT_GATE, 0.0f, 0},
    {"x4", FW_PORT_GATE, 0.0f, 0},
};
static const int k_div[5] = {2, 3, 4, 8, 16};

static void cdiv_reset(FwModule* m) {
    FwClockDiv* d = (FwClockDiv*)m;
    d->clock_high = d->reset_high = 0;
    d->count = 0;
    d->now = 0;
    d->last_edge = -1;
    d->period = 0;
    memset(d->pulse, 0, sizeof d->pulse);
    d->fired_x2 = d->fired_x4 = 0;
}

static void cdiv_process(FwModule* m, int n) {
    FwClockDiv* d = (FwClockDiv*)m;
    const int trig = (int)(TRIG_MS * 0.001f * m->sample_rate);
    const float* clk = m->in[FW_CDIV_IN_CLOCK];
    const float* rst = m->in[FW_CDIV_IN_RESET];
    for (int s = 0; s < n; ++s) {
        const int64_t t = d->now + s;
        const int r = fw_gate_read(d->reset_high, rst[s]);
        if (r && !d->reset_high) d->count = 0;
        d->reset_high = r;
        const int c = fw_gate_read(d->clock_high, clk[s]);
        if (c && !d->clock_high) {
            if (d->last_edge >= 0) d->period = t - d->last_edge;
            d->last_edge = t;
            for (int k = 0; k < 5; ++k)
                if (d->count % k_div[k] == 0) d->pulse[FW_CDIV_OUT_D2 + k] = trig;
            ++d->count;
            d->pulse[FW_CDIV_OUT_X2] = d->pulse[FW_CDIV_OUT_X4] = trig;
            d->fired_x2 = d->fired_x4 = 1;
        }
        d->clock_high = c;
        // Multiplied pulses: at k/2 and k/4 of the measured period after the
        // last input pulse.
        if (d->period > 0 && d->last_edge >= 0) {
            const int64_t since = t - d->last_edge;
            if (d->fired_x2 < 2 && since == (d->period * d->fired_x2 + 1) / 2) {
                d->pulse[FW_CDIV_OUT_X2] = trig;
                ++d->fired_x2;
            }
            if (d->fired_x4 < 4 && since == (d->period * d->fired_x4 + 2) / 4) {
                d->pulse[FW_CDIV_OUT_X4] = trig;
                ++d->fired_x4;
            }
        }
        for (int o = 0; o < FW_CDIV_NUM_OUT; ++o) {
            m->out[o][s] = d->pulse[o] > 0 ? FW_GATE_HIGH_V : 0.0f;
            if (d->pulse[o] > 0) --d->pulse[o];
        }
    }
    d->now += n;
}

const FwModuleClass fw_clock_div_class = {
    "CLOCK DIV", FW_CDIV_NUM_IN, FW_CDIV_NUM_OUT, FW_CDIV_NUM_PARAMS, k_in, k_out, NULL, cdiv_reset, cdiv_process, NULL, 0, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_clock_div_init(FwClockDiv* d, const char* label, float sample_rate) {
    fw_module_init(&d->m, &fw_clock_div_class, label, sample_rate);
}
