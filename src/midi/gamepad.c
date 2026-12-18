#include "midi/gamepad.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "midi/midi.h"

static const FwPortDesc k_out[FW_GP_NUM_OUT] = {
    {"tri", FW_PORT_GATE, 0.0f, 0},   {"tri.a", FW_PORT_CV, 0.0f, 0}, {"cir", FW_PORT_GATE, 0.0f, 0},
    {"cir.a", FW_PORT_CV, 0.0f, 0},   {"sqr", FW_PORT_GATE, 0.0f, 0}, {"sqr.a", FW_PORT_CV, 0.0f, 0},
    {"x", FW_PORT_GATE, 0.0f, 0},     {"x.a", FW_PORT_CV, 0.0f, 0},   {"up", FW_PORT_GATE, 0.0f, 0},
    {"up.a", FW_PORT_CV, 0.0f, 0},    {"dn", FW_PORT_GATE, 0.0f, 0},  {"dn.a", FW_PORT_CV, 0.0f, 0},
    {"lt", FW_PORT_GATE, 0.0f, 0},    {"lt.a", FW_PORT_CV, 0.0f, 0},  {"rt", FW_PORT_GATE, 0.0f, 0},
    {"rt.a", FW_PORT_CV, 0.0f, 0},    {"lx", FW_PORT_CV, 0.0f, 0},    {"ly", FW_PORT_CV, 0.0f, 0},
    {"rx", FW_PORT_CV, 0.0f, 0},      {"ry", FW_PORT_CV, 0.0f, 0},    {"l2", FW_PORT_CV, 0.0f, 0},
    {"r2", FW_PORT_CV, 0.0f, 0},
};
#define AXES "|OFF|X|Y|X+Y"
static const FwParamDesc k_params[FW_GP_NUM_PARAMS] = {
    {"KEY VEL", "", 1.0f, 127.0f, 100.0f, FW_CURVE_STEP, 0.0f},
    {"L DEAD", "%", 0.0f, 0.5f, 0.1f, FW_CURVE_LINEAR, 20.0f},
    {"L SLEW", "s", 0.002f, 1.0f, 0.02f, FW_CURVE_EXP, 20.0f},
    {"L RANGE", "V", 0.0f, 5.0f, 5.0f, FW_CURVE_LINEAR, 20.0f},
    {"L INV", AXES, 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"L QUANT", AXES, 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"R DEAD", "%", 0.0f, 0.5f, 0.1f, FW_CURVE_LINEAR, 20.0f},
    {"R SLEW", "s", 0.002f, 1.0f, 0.02f, FW_CURVE_EXP, 20.0f},
    {"R RANGE", "V", 0.0f, 5.0f, 5.0f, FW_CURVE_LINEAR, 20.0f},
    {"R INV", AXES, 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"R QUANT", AXES, 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"OPTIONS", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"SHARE", "on/off", 0.0f, 1.0f, 1.0f, FW_CURVE_STEP, 0.0f},
    {"TO PADS", "on/off", 0.0f, 1.0f, 0.0f, FW_CURVE_STEP, 0.0f},
};

// ------------------------------------------------------------ pure helpers

void fw_gp_stick(float raw_x, float raw_y, float dead, int invert, float* out_x, float* out_y) {
    float x = raw_x, y = -raw_y; // up = +
    if (!(x == x)) x = 0.0f;     // (NaN from a broken driver: centre)
    if (!(y == y)) y = 0.0f;
    const float mag = sqrtf(x * x + y * y);
    dead = fw_clampf(dead, 0.0f, 0.95f);
    if (mag <= dead || mag <= 0.0f) {
        x = y = 0.0f;
    } else {
        const float m = fw_minf((mag - dead) / (1.0f - dead), 1.0f); // edge of the deadzone = 0, full throw = 1
        x *= m / mag;
        y *= m / mag;
    }
    if (invert & FW_GP_AXES_X) x = -x;
    if (invert & FW_GP_AXES_Y) y = -y;
    *out_x = x;
    *out_y = y;
}

float fw_gp_quantize(float volts, int* state) {
    const float st = volts * 12.0f;
    if (fabsf(st - (float)*state) > 0.5f + FW_GP_QUANT_HYST) *state = (int)lroundf(st);
    return (float)*state / 12.0f;
}

int fw_gp_velocity(int key_vel, int accented) {
    if (accented) return 127;
    return key_vel < 1 ? 1 : key_vel > 127 ? 127 : key_vel;
}

int fw_gp_pad_of(int button) {
    switch (button) {
    case FW_GP_CROSS: return 0;
    case FW_GP_CIRCLE: return 1;
    case FW_GP_SQUARE: return 2;
    case FW_GP_TRIANGLE: return 3;
    case FW_GP_DOWN: return 4;
    case FW_GP_RIGHT: return 5;
    case FW_GP_LEFT: return 6;
    case FW_GP_UP: return 7;
    default: return -1;
    }
}

FwMidiMsg fw_gp_msg(int button, int pressed, int to_pads, float r2) {
    const int b = button < 0 ? 0 : button > 15 ? 15 : button;
    const int v = (int)lroundf(fw_clampf(r2, 0.0f, 1.0f) * 127.0f);
    return (FwMidiMsg){FW_GAMEPAD_STATUS, (uint8_t)(b | (pressed ? 0x10 : 0) | (to_pads ? 0x20 : 0) | (fw_gp_accented(r2) ? 0x40 : 0)), (uint8_t)v, 3};
}

int fw_gp_msg_decode(const FwMidiMsg* msg, FwGpMsg* out) {
    if (msg->status != FW_GAMEPAD_STATUS || msg->len != 3) return 0;
    out->button = msg->d1 & 0x0F;
    out->pressed = (msg->d1 & 0x10) != 0;
    out->to_pads = (msg->d1 & 0x20) != 0;
    out->accent = (msg->d1 & 0x40) != 0;
    out->r2 = (float)(msg->d2 & 0x7F) / 127.0f;
    return 1;
}

// ------------------------------------------------------------ the module

static inline unsigned fbits(float f) {
    unsigned u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static inline float bitsf(unsigned u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static void gp_reset(FwModule* m) {
    FwGamepad* g = (FwGamepad*)m;
    memset(g->slew, 0, sizeof g->slew);
    memset(g->trig_s, 0, sizeof g->trig_s);
    memset(g->quant, 0, sizeof g->quant);
    memset(g->trig_left, 0, sizeof g->trig_left);
    memset(g->gap, 0, sizeof g->gap);
    memset(g->acc_v, 0, sizeof g->acc_v);
}

int fw_gamepad_midi(FwModule* m, const FwMidiMsg* msg) {
    FwGamepad* g = (FwGamepad*)m;
    FwGpMsg e;
    if (!fw_gp_msg_decode(msg, &e) || !e.pressed || e.button >= FW_GP_HIT_BUTTONS) return 0;
    const int vel = fw_gp_velocity((int)fw_param_target_value(&m->params[FW_GP_P_KEY_VEL]), e.accent);
    const int k = e.button;
    g->gap[k] = g->trig_left[k] > 0; // still high: low for a sample, so the new edge is seen
    g->trig_left[k] = (int)(FW_GP_TRIG_MS * 0.001f * m->sample_rate);
    g->acc_v[k] = (float)vel / 127.0f * FW_GATE_HIGH_V;
    atomic_fetch_add_explicit(&g->hits, 1u, memory_order_relaxed);
    return 0;
}

static void gp_process(FwModule* m, int n) {
    FwGamepad* g = (FwGamepad*)m;
    const float sr = m->sample_rate;
    for (int k = 0; k < FW_GP_HIT_BUTTONS; ++k) {
        float* t = m->out[FW_GP_OUT_TRIG(k)];
        float* a = m->out[FW_GP_OUT_ACC(k)];
        for (int s = 0; s < n; ++s) {
            if (g->gap[k]) {
                t[s] = 0.0f;
                g->gap[k] = 0;
            } else if (g->trig_left[k] > 0) {
                t[s] = FW_GATE_HIGH_V;
                --g->trig_left[k];
            } else {
                t[s] = 0.0f;
            }
            a[s] = g->acc_v[k];
        }
    }
    // Sticks: shape once per block (the frame's values), slew per sample.
    float raw[FW_GP_NUM_AXES];
    for (int i = 0; i < FW_GP_NUM_AXES; ++i) raw[i] = bitsf(atomic_load_explicit(&g->axis_bits[i], memory_order_relaxed));
    for (int st = 0; st < 2; ++st) {
        const int p0 = st ? FW_GP_P_R_DEAD : FW_GP_P_L_DEAD;
        const float dead = fw_param_advance(&m->params[p0], n);
        const float slew_s = fw_param_advance(&m->params[p0 + 1], n);
        const float range = fw_param_advance(&m->params[p0 + 2], n);
        const int inv = (int)lroundf(fw_param_advance(&m->params[p0 + 3], n));
        const int quant = (int)lroundf(fw_param_advance(&m->params[p0 + 4], n));
        float x, y;
        fw_gp_stick(raw[2 * st], raw[2 * st + 1], dead, inv, &x, &y);
        const float target[2] = {x * range, y * range};
        const float c = 1.0f - fw_expf(-1.0f / (slew_s * sr));
        for (int ax = 0; ax < 2; ++ax) {
            const int i = 2 * st + ax;
            float* o = m->out[FW_GP_OUT_LX + i];
            const int q = quant & (ax ? FW_GP_AXES_Y : FW_GP_AXES_X);
            for (int s = 0; s < n; ++s) {
                g->slew[i] += c * (target[ax] - g->slew[i]);
                o[s] = q ? fw_gp_quantize(g->slew[i], &g->quant[i]) : g->slew[i];
            }
            atomic_store_explicit(&g->out_bits[i], fbits(o[n - 1]), memory_order_relaxed);
        }
    }
    const float ct = 1.0f - fw_expf(-1.0f / (FW_GP_TRIGGER_SMOOTH_MS * 0.001f * sr));
    for (int t = 0; t < 2; ++t) {
        float* o = m->out[FW_GP_OUT_L2 + t];
        const float target = fw_clampf(raw[FW_GP_AXIS_L2 + t], 0.0f, 1.0f) * FW_GATE_HIGH_V;
        for (int s = 0; s < n; ++s) {
            g->trig_s[t] += ct * (target - g->trig_s[t]);
            o[s] = g->trig_s[t];
        }
        atomic_store_explicit(&g->out_bits[FW_GP_AXIS_L2 + t], fbits(o[n - 1]), memory_order_relaxed);
    }
    for (int k = FW_GP_P_OPTIONS; k < FW_GP_NUM_PARAMS; ++k) fw_param_advance(&m->params[k], n);
    fw_param_advance(&m->params[FW_GP_P_KEY_VEL], n);
}

const FwModuleClass fw_gamepad_class = {
    "GAMEPAD", FW_GP_NUM_IN, FW_GP_NUM_OUT, FW_GP_NUM_PARAMS, NULL, k_out, k_params, gp_reset, gp_process,
    fw_gamepad_midi, FW_MODF_GAMEPAD, NULL, 0, 0, NULL, 0, NULL, NULL, NULL,
};

void fw_gamepad_init(FwGamepad* g, const char* label, float sample_rate) {
    for (int i = 0; i < FW_GP_NUM_AXES; ++i) {
        atomic_init(&g->axis_bits[i], fbits(0.0f));
        atomic_init(&g->out_bits[i], fbits(0.0f));
    }
    atomic_init(&g->held, 0u);
    atomic_init(&g->connected, 0);
    atomic_init(&g->hits, 0u);
    snprintf(g->status, sizeof g->status, "no controller");
    fw_module_init(&g->m, &fw_gamepad_class, label, sample_rate);
}

void fw_gamepad_set_frame(FwGamepad* g, const float axes[FW_GP_NUM_AXES], unsigned held, int connected) {
    for (int i = 0; i < FW_GP_NUM_AXES; ++i) atomic_store_explicit(&g->axis_bits[i], fbits(axes[i]), memory_order_relaxed);
    atomic_store_explicit(&g->held, held, memory_order_relaxed);
    atomic_store_explicit(&g->connected, connected, memory_order_relaxed);
}

float fw_gamepad_out(const FwGamepad* g, int axis) {
    return bitsf(atomic_load_explicit(&((FwGamepad*)g)->out_bits[axis], memory_order_relaxed));
}
unsigned fw_gamepad_held(const FwGamepad* g) { return atomic_load_explicit(&((FwGamepad*)g)->held, memory_order_relaxed); }
