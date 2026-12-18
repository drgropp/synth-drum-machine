#ifndef FW_SIMD_H
#define FW_SIMD_H
// Four floats at once (milestone 7a: the poly loops, one voice per lane).
//
// Back ends, chosen at compile time:
//   SSE2  (x86-64 always has it)           FW_SIMD_SSE2
//   NEON  (ARMv7 with NEON, AArch64)       FW_SIMD_NEON
//   plain C, four floats in a struct       otherwise, or with -DFW_SIMD_PLAIN
// FW_SIMD_NAME says which.
//
// Every operation is the IEEE single-precision one the plain C code does
// (add, sub, mul, div, sqrt are correctly rounded on every back end; no
// fused multiply-add: C17 mode does not contract a * b + c), so a lane
// computes bit for bit what the same scalar code computes, given the same
// order of operations. The poly loops rely on that: their SIMD path matches
// their plain C path exactly (tests/test_poly.c checks it). On NEON, AArch64
// has IEEE division and sqrt; 32-bit ARMv7 NEON does not (it would use the
// plain C back end for exactness: FW_SIMD_PLAIN).
//
// Only what the loops need. No allocation, no state: header only.

#include <stdint.h>
#include <string.h>

#if !defined(FW_SIMD_PLAIN) && (defined(__SSE2__) || defined(_M_X64))
#define FW_SIMD_SSE2 1
#include <emmintrin.h>
#define FW_SIMD_NAME "SSE2"
typedef __m128 FwV4;
static inline FwV4 fw_v4_load(const float* p) { return _mm_loadu_ps(p); }
static inline void fw_v4_store(float* p, FwV4 a) { _mm_storeu_ps(p, a); }
static inline FwV4 fw_v4_set1(float x) { return _mm_set1_ps(x); }
static inline FwV4 fw_v4_add(FwV4 a, FwV4 b) { return _mm_add_ps(a, b); }
static inline FwV4 fw_v4_sub(FwV4 a, FwV4 b) { return _mm_sub_ps(a, b); }
static inline FwV4 fw_v4_mul(FwV4 a, FwV4 b) { return _mm_mul_ps(a, b); }
static inline FwV4 fw_v4_div(FwV4 a, FwV4 b) { return _mm_div_ps(a, b); }
static inline FwV4 fw_v4_sqrt(FwV4 a) { return _mm_sqrt_ps(a); }
static inline FwV4 fw_v4_abs(FwV4 a) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), a); }
// Comparisons give a mask per lane (all ones where true, zeros where not).
static inline FwV4 fw_v4_le(FwV4 a, FwV4 b) { return _mm_cmple_ps(a, b); }
static inline FwV4 fw_v4_lt(FwV4 a, FwV4 b) { return _mm_cmplt_ps(a, b); }
// mask ? a : b
static inline FwV4 fw_v4_select(FwV4 mask, FwV4 a, FwV4 b) {
    return _mm_or_ps(_mm_and_ps(mask, a), _mm_andnot_ps(mask, b));
}
// 0x5F3759DF - (bits >> 1), per lane (the fw_rsqrt1p guess).
static inline FwV4 fw_v4_rsqrt_guess(FwV4 y) {
    const __m128i i = _mm_sub_epi32(_mm_set1_epi32(0x5F3759DF), _mm_srli_epi32(_mm_castps_si128(y), 1));
    return _mm_castsi128_ps(i);
}
// Four ints: (int)x (truncation, as the C cast), back to float, add, and the
// float whose bits are i << 23 (an exponent field).
typedef __m128i FwV4i;
static inline FwV4i fw_v4_trunc_i(FwV4 a) { return _mm_cvttps_epi32(a); }
static inline FwV4 fw_v4i_to_f(FwV4i a) { return _mm_cvtepi32_ps(a); }
static inline FwV4i fw_v4i_add(FwV4i a, FwV4i b) { return _mm_add_epi32(a, b); }
static inline FwV4i fw_v4i_set1(int x) { return _mm_set1_epi32(x); }
static inline FwV4 fw_v4i_shl23_bits(FwV4i a) { return _mm_castsi128_ps(_mm_slli_epi32(a, 23)); }

#elif !defined(FW_SIMD_PLAIN) && (defined(__ARM_NEON) || defined(__ARM_NEON__)) && defined(__aarch64__)
#define FW_SIMD_NEON 1
#include <arm_neon.h>
#define FW_SIMD_NAME "NEON"
typedef float32x4_t FwV4;
static inline FwV4 fw_v4_load(const float* p) { return vld1q_f32(p); }
static inline void fw_v4_store(float* p, FwV4 a) { vst1q_f32(p, a); }
static inline FwV4 fw_v4_set1(float x) { return vdupq_n_f32(x); }
static inline FwV4 fw_v4_add(FwV4 a, FwV4 b) { return vaddq_f32(a, b); }
static inline FwV4 fw_v4_sub(FwV4 a, FwV4 b) { return vsubq_f32(a, b); }
static inline FwV4 fw_v4_mul(FwV4 a, FwV4 b) { return vmulq_f32(a, b); }
static inline FwV4 fw_v4_div(FwV4 a, FwV4 b) { return vdivq_f32(a, b); }
static inline FwV4 fw_v4_sqrt(FwV4 a) { return vsqrtq_f32(a); }
static inline FwV4 fw_v4_abs(FwV4 a) { return vabsq_f32(a); }
static inline FwV4 fw_v4_le(FwV4 a, FwV4 b) { return vreinterpretq_f32_u32(vcleq_f32(a, b)); }
static inline FwV4 fw_v4_lt(FwV4 a, FwV4 b) { return vreinterpretq_f32_u32(vcltq_f32(a, b)); }
static inline FwV4 fw_v4_select(FwV4 mask, FwV4 a, FwV4 b) { return vbslq_f32(vreinterpretq_u32_f32(mask), a, b); }
static inline FwV4 fw_v4_rsqrt_guess(FwV4 y) {
    const uint32x4_t i = vsubq_u32(vdupq_n_u32(0x5F3759DFu), vshrq_n_u32(vreinterpretq_u32_f32(y), 1));
    return vreinterpretq_f32_u32(i);
}
typedef int32x4_t FwV4i;
static inline FwV4i fw_v4_trunc_i(FwV4 a) { return vcvtq_s32_f32(a); }
static inline FwV4 fw_v4i_to_f(FwV4i a) { return vcvtq_f32_s32(a); }
static inline FwV4i fw_v4i_add(FwV4i a, FwV4i b) { return vaddq_s32(a, b); }
static inline FwV4i fw_v4i_set1(int x) { return vdupq_n_s32(x); }
static inline FwV4 fw_v4i_shl23_bits(FwV4i a) { return vreinterpretq_f32_s32(vshlq_n_s32(a, 23)); }

#else
#define FW_SIMD_PLAIN_C 1
#define FW_SIMD_NAME "plain C"
typedef struct {
    float v[4];
} FwV4;
static inline FwV4 fw_v4_load(const float* p) {
    FwV4 r;
    memcpy(r.v, p, sizeof r.v);
    return r;
}
static inline void fw_v4_store(float* p, FwV4 a) { memcpy(p, a.v, sizeof a.v); }
static inline FwV4 fw_v4_set1(float x) { return (FwV4){{x, x, x, x}}; }
#define FW_V4_OP(name, expr)                                                                                    \
    static inline FwV4 name(FwV4 a, FwV4 b) {                                                                   \
        FwV4 r;                                                                                                 \
        for (int i = 0; i < 4; ++i) r.v[i] = (expr);                                                            \
        return r;                                                                                               \
    }
FW_V4_OP(fw_v4_add, a.v[i] + b.v[i])
FW_V4_OP(fw_v4_sub, a.v[i] - b.v[i])
FW_V4_OP(fw_v4_mul, a.v[i] * b.v[i])
FW_V4_OP(fw_v4_div, a.v[i] / b.v[i])
#undef FW_V4_OP
static inline FwV4 fw_v4_sqrt(FwV4 a) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = __builtin_sqrtf(a.v[i]);
    return r;
}
static inline FwV4 fw_v4_abs(FwV4 a) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = a.v[i] < 0.0f ? -a.v[i] : a.v[i];
    return r;
}
static inline FwV4 fw_v4_mask_(int on) {
    FwV4 r;
    const uint32_t bits = on ? 0xFFFFFFFFu : 0u;
    memcpy(&r.v[0], &bits, 4);
    return r;
}
static inline FwV4 fw_v4_le(FwV4 a, FwV4 b) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = fw_v4_mask_(a.v[i] <= b.v[i]).v[0];
    return r;
}
static inline FwV4 fw_v4_lt(FwV4 a, FwV4 b) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = fw_v4_mask_(a.v[i] < b.v[i]).v[0];
    return r;
}
static inline FwV4 fw_v4_select(FwV4 mask, FwV4 a, FwV4 b) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) {
        uint32_t m, x, y;
        memcpy(&m, &mask.v[i], 4), memcpy(&x, &a.v[i], 4), memcpy(&y, &b.v[i], 4);
        const uint32_t z = (m & x) | (~m & y);
        memcpy(&r.v[i], &z, 4);
    }
    return r;
}
static inline FwV4 fw_v4_rsqrt_guess(FwV4 y) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) {
        uint32_t b;
        memcpy(&b, &y.v[i], 4);
        b = 0x5F3759DFu - (b >> 1);
        memcpy(&r.v[i], &b, 4);
    }
    return r;
}
typedef struct {
    int32_t v[4];
} FwV4i;
static inline FwV4i fw_v4_trunc_i(FwV4 a) {
    FwV4i r;
    for (int i = 0; i < 4; ++i) r.v[i] = (int32_t)a.v[i];
    return r;
}
static inline FwV4 fw_v4i_to_f(FwV4i a) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) r.v[i] = (float)a.v[i];
    return r;
}
static inline FwV4i fw_v4i_add(FwV4i a, FwV4i b) {
    FwV4i r;
    for (int i = 0; i < 4; ++i) r.v[i] = (int32_t)((uint32_t)a.v[i] + (uint32_t)b.v[i]);
    return r;
}
static inline FwV4i fw_v4i_set1(int x) { return (FwV4i){{x, x, x, x}}; }
static inline FwV4 fw_v4i_shl23_bits(FwV4i a) {
    FwV4 r;
    for (int i = 0; i < 4; ++i) {
        const uint32_t u = (uint32_t)a.v[i] << 23;
        memcpy(&r.v[i], &u, 4);
    }
    return r;
}
#endif

// dsp_math.h's fw_minf / fw_maxf / fw_clampf, lane by lane (same comparisons).
static inline FwV4 fw_v4_min(FwV4 a, FwV4 b) { return fw_v4_select(fw_v4_lt(a, b), a, b); }
static inline FwV4 fw_v4_max(FwV4 a, FwV4 b) { return fw_v4_select(fw_v4_lt(b, a), a, b); }
static inline FwV4 fw_v4_clamp(FwV4 x, FwV4 lo, FwV4 hi) {
    return fw_v4_select(fw_v4_lt(x, lo), lo, fw_v4_select(fw_v4_lt(hi, x), hi, x));
}

// fw_rsqrt1p (dsp_math.h) on four lanes, the same steps.
static inline FwV4 fw_v4_rsqrt1p(FwV4 x) {
    const FwV4 one = fw_v4_set1(1.0f), half = fw_v4_set1(0.5f), three_half = fw_v4_set1(1.5f);
    const FwV4 y = fw_v4_add(one, x);
    FwV4 r = fw_v4_rsqrt_guess(y);
    const FwV4 h = fw_v4_mul(half, y);
    r = fw_v4_mul(r, fw_v4_sub(three_half, fw_v4_mul(fw_v4_mul(h, r), r)));
    r = fw_v4_mul(r, fw_v4_sub(three_half, fw_v4_mul(fw_v4_mul(h, r), r)));
    return r;
}

#endif
