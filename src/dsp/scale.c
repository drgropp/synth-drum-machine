#include "dsp/scale.h"

#include <math.h>
#include <string.h>

static const FwScale k_builtin[] = {
    {12, 1200.0f, {0, 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100}, "chromatic"},
    {7, 1200.0f, {0, 200, 400, 500, 700, 900, 1100}, "major"},
    {7, 1200.0f, {0, 200, 300, 500, 700, 800, 1000}, "minor"},
    {5, 1200.0f, {0, 200, 400, 700, 900}, "major pentatonic"},
    {5, 1200.0f, {0, 300, 500, 700, 1000}, "minor pentatonic"},
};

int fw_scale_builtin_count(void) { return (int)(sizeof k_builtin / sizeof k_builtin[0]); }

const FwScale* fw_scale_builtin(int i) { return i >= 0 && i < fw_scale_builtin_count() ? &k_builtin[i] : NULL; }

static uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

static float bitsf(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

void fw_scale_to_words(const FwScale* s, uint32_t* w) {
    memset(w, 0, sizeof(uint32_t) * FW_SCALE_WORDS);
    w[0] = (uint32_t)s->n;
    w[1] = fbits(s->period);
    for (int i = 0; i < s->n && i < FW_SCALE_MAX; ++i) w[2 + i] = fbits(s->deg[i]);
    for (int i = 0; i < FW_SCALE_NAME - 1 && s->name[i]; ++i)
        w[2 + FW_SCALE_MAX + i / 4] |= (uint32_t)(unsigned char)s->name[i] << (8 * (i % 4));
}

int fw_scale_from_words(const uint32_t* w, FwScale* s) {
    memset(s, 0, sizeof *s);
    s->n = (int)w[0];
    s->period = bitsf(w[1]);
    if (s->n < 1 || s->n > FW_SCALE_MAX || !(s->period > 1.0f && s->period < 100000.0f)) return -1;
    for (int i = 0; i < s->n; ++i) {
        s->deg[i] = bitsf(w[2 + i]);
        if (!(s->deg[i] >= 0.0f && s->deg[i] < s->period) || (i > 0 && !(s->deg[i] > s->deg[i - 1]))) return -1;
    }
    if (s->deg[0] != 0.0f) return -1;
    for (int i = 0; i < FW_SCALE_NAME - 1; ++i) {
        const char ch = (char)((w[2 + FW_SCALE_MAX + i / 4] >> (8 * (i % 4))) & 0xFFu);
        if (!ch) break;
        s->name[i] = ch;
    }
    return 0;
}

float fw_scale_quantize(const FwScale* s, float root_cents, float cents, int64_t* index) {
    const double x = (double)cents - root_cents;
    const double k = floor(x / s->period);
    const double r = x - k * s->period; // 0 .. period
    int best = 0;
    double best_d = r; // distance to degree 0
    for (int i = 1; i < s->n; ++i) {
        const double d = fabs(r - s->deg[i]);
        if (d < best_d) best_d = d, best = i;
    }
    double kk = k;
    if (s->period - r < best_d) best = 0, kk = k + 1.0; // degree 0 of the next period
    if (index) *index = (int64_t)kk * s->n + best;
    return (float)(kk * s->period + s->deg[best] + root_cents);
}

float fw_scale_pitch(const FwScale* s, float root_cents, int64_t index) {
    int64_t k = index / s->n, d = index % s->n;
    if (d < 0) d += s->n, --k;
    return (float)((double)k * s->period + s->deg[d] + root_cents);
}
