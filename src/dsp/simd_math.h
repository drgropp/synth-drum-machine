#ifndef FW_SIMD_MATH_H
#define FW_SIMD_MATH_H
// dsp_math.h's fast transcendentals on four lanes (dsp/simd.h): the same
// steps, the same constants, so each lane is bit for bit the scalar
// function's result (tests/test_poly.c checks it over many values).

#include "dsp/dsp_math.h"
#include "dsp/simd.h"

// fw_exp2f.
static inline FwV4 fw_v4_exp2f(FwV4 x) {
    const FwV4 zero = fw_v4_set1(0.0f);
    const FwV4 under = fw_v4_lt(x, fw_v4_set1(-126.0f));
    x = fw_v4_select(fw_v4_lt(fw_v4_set1(127.0f), x), fw_v4_set1(127.0f), x);
    const FwV4 half = fw_v4_select(fw_v4_le(zero, x), fw_v4_set1(0.5f), fw_v4_set1(-0.5f));
    const FwV4i i = fw_v4_trunc_i(fw_v4_add(x, half)); // fw_round_int
    const FwV4 f = fw_v4_sub(x, fw_v4i_to_f(i));
    FwV4 p = fw_v4_add(fw_v4_set1(0.00015404f), fw_v4_mul(f, fw_v4_set1(0.0000152527f)));
    p = fw_v4_add(fw_v4_set1(0.00133336f), fw_v4_mul(f, p));
    p = fw_v4_add(fw_v4_set1(0.00961813f), fw_v4_mul(f, p));
    p = fw_v4_add(fw_v4_set1(0.05550411f), fw_v4_mul(f, p));
    p = fw_v4_add(fw_v4_set1(0.24022651f), fw_v4_mul(f, p));
    p = fw_v4_add(fw_v4_set1(0.69314718f), fw_v4_mul(f, p));
    p = fw_v4_add(fw_v4_set1(1.0f), fw_v4_mul(f, p));
    const FwV4 s = fw_v4i_shl23_bits(fw_v4i_add(i, fw_v4i_set1(127)));
    return fw_v4_select(under, zero, fw_v4_mul(p, s));
}

// fw_sin_core.
static inline FwV4 fw_v4_sin_core(FwV4 y) {
    const FwV4 y2 = fw_v4_mul(y, y);
    FwV4 p = fw_v4_add(fw_v4_set1(-1.0f / 39916800.0f), fw_v4_mul(y2, fw_v4_set1(1.0f / 6227020800.0f)));
    p = fw_v4_add(fw_v4_set1(1.0f / 362880.0f), fw_v4_mul(y2, p));
    p = fw_v4_add(fw_v4_set1(-1.0f / 5040.0f), fw_v4_mul(y2, p));
    p = fw_v4_add(fw_v4_set1(1.0f / 120.0f), fw_v4_mul(y2, p));
    p = fw_v4_add(fw_v4_set1(-1.0f / 6.0f), fw_v4_mul(y2, p));
    p = fw_v4_add(fw_v4_set1(1.0f), fw_v4_mul(y2, p));
    return fw_v4_mul(y, p);
}

// fw_sin2pi (t within int range).
static inline FwV4 fw_v4_sin2pi(FwV4 t) {
    const FwV4 zero = fw_v4_set1(0.0f), one = fw_v4_set1(1.0f), tp = fw_v4_set1(FW_TWO_PI);
    FwV4 x = fw_v4_sub(t, fw_v4i_to_f(fw_v4_trunc_i(t)));
    x = fw_v4_select(fw_v4_lt(x, zero), fw_v4_add(x, one), x);
    const FwV4 a1 = fw_v4_mul(tp, x);
    const FwV4 a2 = fw_v4_mul(tp, fw_v4_sub(fw_v4_set1(0.5f), x));
    const FwV4 a3 = fw_v4_mul(tp, fw_v4_sub(x, one));
    const FwV4 arg = fw_v4_select(fw_v4_lt(x, fw_v4_set1(0.25f)), a1, fw_v4_select(fw_v4_lt(x, fw_v4_set1(0.75f)), a2, a3));
    return fw_v4_sin_core(arg);
}

#endif
