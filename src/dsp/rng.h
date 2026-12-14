#ifndef FW_RNG_H
#define FW_RNG_H
// Tiny deterministic random generator (xorshift32). No allocation, no globals.

#include <stdint.h>

typedef struct {
    uint32_t state;
} FwRng;

static inline void fw_rng_seed(FwRng* r, uint32_t seed) { r->state = seed ? seed : 0x9E3779B9u; }

static inline uint32_t fw_rng_next(FwRng* r) {
    uint32_t x = r->state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    r->state = x;
    return x;
}

// Uniform in [-1, 1).
static inline float fw_rng_bipolar(FwRng* r) {
    return (float)(fw_rng_next(r) >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

// Uniform in [0, 1).
static inline float fw_rng_unit(FwRng* r) {
    return (float)(fw_rng_next(r) >> 8) * (1.0f / 16777216.0f);
}

// Mix a base seed with an index into a well-spread nonzero seed.
static inline uint32_t fw_seed_mix(uint32_t base, uint32_t index) {
    uint32_t h = base + 0x9E3779B9u * (index + 1u);
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h ? h : 1u;
}

#endif
