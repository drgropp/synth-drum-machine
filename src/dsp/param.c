#include "dsp/param.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/dsp_math.h"

static uint32_t float_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

static float bits_float(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

float fw_param_map(const FwParamDesc* d, float pos) {
    pos = fw_clampf(pos, 0.0f, 1.0f);
    switch (d->curve) {
    case FW_CURVE_EXP:
        return d->min * powf(d->max / d->min, pos);
    case FW_CURVE_SQUARE:
        return d->min + (d->max - d->min) * pos * pos;
    case FW_CURVE_STEP:
        return roundf(d->min + (d->max - d->min) * pos);
    case FW_CURVE_LINEAR:
    default:
        return d->min + (d->max - d->min) * pos;
    }
}

float fw_param_unmap(const FwParamDesc* d, float value) {
    float lo = fw_minf(d->min, d->max), hi = fw_maxf(d->min, d->max);
    value = fw_clampf(value, lo, hi);
    if (d->max == d->min) return 0.0f;
    float pos;
    switch (d->curve) {
    case FW_CURVE_EXP:
        pos = logf(value / d->min) / logf(d->max / d->min);
        break;
    case FW_CURVE_SQUARE:
        pos = sqrtf(fw_maxf(0.0f, (value - d->min) / (d->max - d->min)));
        break;
    case FW_CURVE_STEP:
    case FW_CURVE_LINEAR:
    default:
        pos = (value - d->min) / (d->max - d->min);
        break;
    }
    return fw_clampf(pos, 0.0f, 1.0f);
}

void fw_param_init(FwParam* p, const FwParamDesc* d, float sample_rate) {
    p->desc = d;
    float pos = fw_param_unmap(d, d->def);
    atomic_init(&p->target, float_bits(pos));
    p->pos = pos;
    p->coeff = d->curve == FW_CURVE_STEP ? 1.0f : fw_onepole_coeff(d->smooth_ms, sample_rate);
    p->value = fw_param_map(d, pos);
    p->log2_ratio = d->curve == FW_CURVE_EXP ? log2f(d->max / d->min) : 0.0f;
}

// Audio-thread mapping: same as fw_param_map, without libm calls.
static float map_fast(const FwParam* p, float pos) {
    if (p->desc->curve == FW_CURVE_EXP) return p->desc->min * fw_exp2f(pos * p->log2_ratio);
    return fw_param_map(p->desc, pos);
}

void fw_param_set_norm(FwParam* p, float pos) {
    atomic_store_explicit(&p->target, float_bits(fw_clampf(pos, 0.0f, 1.0f)), memory_order_relaxed);
}

float fw_param_get_norm(const FwParam* p) {
    return bits_float(atomic_load_explicit(&((FwParam*)p)->target, memory_order_relaxed));
}

void fw_param_set_value(FwParam* p, float value) { fw_param_set_norm(p, fw_param_unmap(p->desc, value)); }

float fw_param_target_value(const FwParam* p) { return fw_param_map(p->desc, fw_param_get_norm(p)); }

static float settle(FwParam* p, float target, float c) {
    const float d = target - p->pos;
    const float next = p->pos + d * c;
    // Land exactly once close, or once the step is below float resolution
    // (otherwise the glide stalls a hair short of the target forever).
    p->pos = (fabsf(d) < 1e-6f || next == p->pos) ? target : next;
    return p->pos;
}

float fw_param_next(FwParam* p) {
    float target = fw_param_get_norm(p);
    if (p->pos == target) return p->value;
    settle(p, target, p->coeff);
    p->value = map_fast(p, p->pos);
    return p->value;
}

float fw_param_advance(FwParam* p, int n) {
    float target = fw_param_get_norm(p);
    if (p->pos == target) return p->value;
    // n steps of a one-pole: remaining error shrinks by (1-c)^n.
    float c = p->coeff >= 1.0f ? 1.0f : 1.0f - powf(1.0f - p->coeff, (float)n);
    settle(p, target, c);
    p->value = map_fast(p, p->pos);
    return p->value;
}

int fw_param_is_switch(const FwParamDesc* d) {
    if (!d->unit || d->curve != FW_CURVE_STEP || d->max - d->min != 1.0f) return 0;
    return strcmp(d->unit, "on/off") == 0 || d->unit[0] == '|';
}

void fw_param_snap(FwParam* p) {
    p->pos = fw_param_get_norm(p);
    p->value = fw_param_map(p->desc, p->pos);
}

int fw_param_choice(const FwParamDesc* d, int i, char* buf, int buflen) {
    const char* u = d->unit ? d->unit : "";
    if (buflen > 0) buf[0] = '\0';
    if (u[0] != '|' || i < 0) return 0;
    for (int k = 0; *u; ++k) {
        const char* start = ++u; // past the '|'
        while (*u && *u != '|') ++u;
        if (k == i) {
            snprintf(buf, (size_t)buflen, "%.*s", (int)(u - start), start);
            return 1;
        }
    }
    return 0;
}

void fw_param_format(const FwParamDesc* d, float v, char* buf, int buflen) {
    const char* u = d->unit ? d->unit : "";
    if (strcmp(u, "Hz") == 0 && fabsf(v) >= 1000.0f) {
        snprintf(buf, (size_t)buflen, "%.2f kHz", v / 1000.0f);
    } else if (strcmp(u, "s") == 0 && fabsf(v) < 1.0f) {
        snprintf(buf, (size_t)buflen, "%.*f ms", v < 0.01f ? 1 : 0, v * 1000.0f);
    } else if (strcmp(u, "s") == 0) {
        snprintf(buf, (size_t)buflen, "%.2f s", v);
    } else if (strcmp(u, "%") == 0) {
        snprintf(buf, (size_t)buflen, "%.0f%%", v * 100.0f);
    } else if (strcmp(u, "dB") == 0) {
        // value is a linear gain; shown in dB
        if (v <= 1e-5f) snprintf(buf, (size_t)buflen, "-inf dB");
        else {
            float db = fw_gain_to_db(v);
            if (fabsf(db) < 0.05f) db = 0.0f; // no "-0.0 dB"
            snprintf(buf, (size_t)buflen, "%.1f dB", db);
        }
    } else if (u[0] == '|') { // a choice list: "|sine|tri|saw" (value min = the first)
        char label[32];
        fw_param_choice(d, (int)lroundf(v - d->min), label, (int)sizeof label);
        snprintf(buf, (size_t)buflen, "%s", label);
    } else if (strcmp(u, "on/off") == 0) {
        snprintf(buf, (size_t)buflen, "%s", v > 0.5f ? "on" : "off");
    } else if (d->curve == FW_CURVE_STEP) {
        snprintf(buf, (size_t)buflen, d->min < 0.0f ? "%+.0f %s" : "%.0f %s", v, u);
    } else if (fabsf(v) >= 100.0f) {
        snprintf(buf, (size_t)buflen, "%.0f %s", v, u);
    } else {
        snprintf(buf, (size_t)buflen, "%.2f %s", v, u);
    }
}
