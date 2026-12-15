#ifndef FW_CLOCK_DIV_H
#define FW_CLOCK_DIV_H
// CLOCK DIV: one clock in, divided and multiplied clocks out.
//
//   inputs : clock, reset (rising edges)
//   outputs: /2 /3 /4 /8 /16 (2 ms triggers on every Nth input pulse; after
//            a reset the next pulse fires them all), x2 x4 (2 ms triggers
//            spread evenly over the period measured between the last two
//            input pulses, the first on the input pulse itself; nothing
//            more than one period after the last pulse, so they stop when
//            the clock stops)

#include <stdint.h>

#include "dsp/module.h"

enum { FW_CDIV_IN_CLOCK, FW_CDIV_IN_RESET, FW_CDIV_NUM_IN };
enum { FW_CDIV_OUT_D2, FW_CDIV_OUT_D3, FW_CDIV_OUT_D4, FW_CDIV_OUT_D8, FW_CDIV_OUT_D16, FW_CDIV_OUT_X2, FW_CDIV_OUT_X4, FW_CDIV_NUM_OUT };
enum { FW_CDIV_NUM_PARAMS = 0 };

typedef struct {
    FwModule m;
    int clock_high, reset_high;
    int64_t count;      // input pulses since reset (the next pulse is number `count`)
    int64_t now;
    int64_t last_edge;  // -1 = none yet
    int64_t period;     // samples between the last two pulses, 0 = unknown
    int pulse[FW_CDIV_NUM_OUT]; // samples of trigger left per output
    int fired_x2, fired_x4;     // sub-pulses fired since the last input pulse
} FwClockDiv;

extern const FwModuleClass fw_clock_div_class;

void fw_clock_div_init(FwClockDiv* d, const char* label, float sample_rate);

#endif
