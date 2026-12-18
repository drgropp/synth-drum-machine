#include "io/gamepad_input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int slot_name(const FwGamepadInput* gi, int slot, char* buf, int len) {
    buf[0] = '\0';
    if (!gi->api.available(gi->api.ctx, slot)) return -1;
    if (gi->api.name(gi->api.ctx, slot, buf, len) != 0) snprintf(buf, (size_t)len, "controller %d", slot + 1);
    return 0;
}

// The slot to read now: the current one while it is still the right one,
// else the wanted one by name (or, auto, the first connected).
static int resolve(const FwGamepadInput* gi, char* name) {
    char nm[FW_GP_NAME];
    if (gi->slot >= 0 && slot_name(gi, gi->slot, nm, sizeof nm) == 0 && (gi->want[0] == '\0' || strcmp(nm, gi->want) == 0)) {
        snprintf(name, FW_GP_NAME, "%s", nm);
        return gi->slot;
    }
    for (int s = 0; s < FW_GP_SLOTS; ++s)
        if (slot_name(gi, s, nm, sizeof nm) == 0 && (gi->want[0] == '\0' || strcmp(nm, gi->want) == 0)) {
            snprintf(name, FW_GP_NAME, "%s", nm);
            return s;
        }
    name[0] = '\0';
    return -1;
}

static unsigned read_buttons(const FwGamepadInput* gi, int slot) {
    unsigned m = 0;
    for (int b = 0; b < FW_GP_NUM_BUTTONS; ++b)
        if (gi->api.button(gi->api.ctx, slot, b)) m |= 1u << b;
    return m;
}

static void read_axes(FwGamepadInput* gi, int slot) {
    for (int a = 0; a < FW_GP_NUM_AXES; ++a) {
        float v = gi->api.axis(gi->api.ctx, slot, a);
        if (!(v == v)) v = a >= FW_GP_AXIS_L2 ? -1.0f : 0.0f;
        v = v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
        if (a >= FW_GP_AXIS_L2) {
            const int t = a - FW_GP_AXIS_L2;
            if (v != 0.0f) gi->trigger_live[t] = 1;
            v = gi->trigger_live[t] ? 0.5f * (v + 1.0f) : 0.0f;
        }
        gi->axes[a] = v;
    }
}

static void centre(FwGamepadInput* gi) {
    for (int a = 0; a < FW_GP_NUM_AXES; ++a) gi->axes[a] = 0.0f;
    gi->trigger_live[0] = gi->trigger_live[1] = 0;
}

void fw_gp_input_init(FwGamepadInput* gi, FwGamepadApi api, const char* saved_want) {
    memset(gi, 0, sizeof *gi);
    gi->api = api;
    gi->slot = -1;
    gi->last_poll = -1.0;
    snprintf(gi->want, sizeof gi->want, "%s", saved_want ? saved_want : "");
    gi->state = gi->want[0] ? FW_GP_STATE_MISSING : FW_GP_STATE_NONE;
}

void fw_gp_input_select(FwGamepadInput* gi, const char* name) {
    snprintf(gi->want, sizeof gi->want, "%s", name ? name : "");
    ++gi->changes;
}

int fw_gp_input_poll(FwGamepadInput* gi, double now, FwGpEdge* out, int max) {
    if (gi->last_poll >= 0.0) {
        gi->interval_ms[gi->next_interval] = (float)((now - gi->last_poll) * 1000.0);
        gi->next_interval = (gi->next_interval + 1) % FW_GP_POLL_LOG;
        if (gi->n_intervals < FW_GP_POLL_LOG) ++gi->n_intervals;
    }
    gi->last_poll = now;
    int n = 0;
    char name[FW_GP_NAME];
    const int slot = resolve(gi, name);
    if (slot != gi->slot || (slot >= 0 && strcmp(name, gi->name) != 0)) {
        // Lost or changed controller: let go of everything that was held.
        for (int b = 0; b < FW_GP_NUM_BUTTONS; ++b)
            if ((gi->held >> b & 1u) && n < max) out[n++] = (FwGpEdge){b, 0, now};
        gi->held = 0;
        centre(gi);
        gi->slot = slot;
        snprintf(gi->name, sizeof gi->name, "%s", name);
        ++gi->plugs;
        if (slot >= 0) gi->held = read_buttons(gi, slot); // held at connect: not hits
    }
    if (slot < 0) {
        gi->state = gi->want[0] ? FW_GP_STATE_MISSING : FW_GP_STATE_NONE;
        return n;
    }
    gi->state = FW_GP_STATE_CONNECTED;
    const unsigned cur = read_buttons(gi, slot);
    read_axes(gi, slot);
    const unsigned changed = cur ^ gi->held;
    for (int b = 0; b < FW_GP_NUM_BUTTONS; ++b)
        if ((changed >> b & 1u) && n < max) out[n++] = (FwGpEdge){b, (int)(cur >> b & 1u), now};
    gi->held = cur;
    return n;
}

int fw_gp_input_list(const FwGamepadInput* gi, char names[][FW_GP_NAME], int max) {
    int n = 0;
    for (int s = 0; s < FW_GP_SLOTS && n < max; ++s)
        if (slot_name(gi, s, names[n], FW_GP_NAME) == 0) ++n;
    return n;
}

void fw_gp_input_label(const FwGamepadInput* gi, char* buf, int len) {
    switch (gi->state) {
    case FW_GP_STATE_CONNECTED: snprintf(buf, (size_t)len, "%s", gi->name); break;
    case FW_GP_STATE_MISSING: snprintf(buf, (size_t)len, "%.100s: not connected", gi->want); break;
    default: snprintf(buf, (size_t)len, "no controller"); break;
    }
}

static int cmp_float(const void* a, const void* b) {
    const float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

FwGpActions fw_gp_actions(const FwGpEdge* edges, int n, int options_on, int share_on) {
    FwGpActions a = {0, 0};
    for (int i = 0; i < n; ++i) {
        if (!edges[i].pressed) continue;
        if (edges[i].button == FW_GP_OPTIONS && options_on) ++a.transport;
        if (edges[i].button == FW_GP_SHARE && share_on) ++a.record;
    }
    return a;
}

float fw_gp_input_press_delay(const FwGamepadInput* gi, float* mean, float* p99, float* worst) {
    *mean = *p99 = *worst = 0.0f;
    const int n = gi->n_intervals;
    if (n < 2) return 0.0f;
    // The intervals in time order, oldest first.
    double span = 0.0;
    const int first = n < FW_GP_POLL_LOG ? 0 : gi->next_interval;
    for (int i = 0; i < n; ++i) span += gi->interval_ms[(first + i) % FW_GP_POLL_LOG];
    enum { PRESSES = 4096 };
    static float d[PRESSES]; // (UI thread only)
    unsigned rng = 0x9E3779B9u;
    double sum = 0.0;
    float best = 1e9f;
    for (int k = 0; k < PRESSES; ++k) {
        rng = rng * 1664525u + 1013904223u;
        double t = (double)(rng >> 8) / 16777216.0 * span, edge = 0.0;
        for (int i = 0; i < n; ++i) {
            edge += gi->interval_ms[(first + i) % FW_GP_POLL_LOG];
            if (edge > t) break;
        }
        d[k] = (float)(edge - t);
        sum += d[k];
        if (d[k] < best) best = d[k];
    }
    qsort(d, PRESSES, sizeof d[0], cmp_float);
    *mean = (float)(sum / PRESSES);
    *p99 = d[PRESSES * 99 / 100];
    *worst = d[PRESSES - 1];
    return *worst - best;
}

int fw_gp_input_poll_stats(const FwGamepadInput* gi, float* mean, float* p99, float* worst) {
    const int n = gi->n_intervals;
    if (n == 0) {
        *mean = *p99 = *worst = 0.0f;
        return 0;
    }
    float v[FW_GP_POLL_LOG];
    double s = 0.0;
    for (int i = 0; i < n; ++i) v[i] = gi->interval_ms[i], s += v[i];
    qsort(v, (size_t)n, sizeof v[0], cmp_float);
    *mean = (float)(s / n);
    *p99 = v[(n * 99) / 100 < n ? (n * 99) / 100 : n - 1];
    *worst = v[n - 1];
    return n;
}
