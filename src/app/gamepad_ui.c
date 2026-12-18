#include "app/gamepad_ui.h"

#include <stdio.h>
#include <string.h>

#include "dsp/clock.h"
#include "io/midi_settings.h"
#include "midi/gamepad.h"
#include "midi/pads.h"
#include "raylib.h"

// ---------------------------------------------------------------- raylib

static const int k_rl_button[FW_GP_NUM_BUTTONS] = {
    [FW_GP_TRIANGLE] = GAMEPAD_BUTTON_RIGHT_FACE_UP,  [FW_GP_CIRCLE] = GAMEPAD_BUTTON_RIGHT_FACE_RIGHT,
    [FW_GP_SQUARE] = GAMEPAD_BUTTON_RIGHT_FACE_LEFT,  [FW_GP_CROSS] = GAMEPAD_BUTTON_RIGHT_FACE_DOWN,
    [FW_GP_UP] = GAMEPAD_BUTTON_LEFT_FACE_UP,         [FW_GP_DOWN] = GAMEPAD_BUTTON_LEFT_FACE_DOWN,
    [FW_GP_LEFT] = GAMEPAD_BUTTON_LEFT_FACE_LEFT,     [FW_GP_RIGHT] = GAMEPAD_BUTTON_LEFT_FACE_RIGHT,
    [FW_GP_OPTIONS] = GAMEPAD_BUTTON_MIDDLE_RIGHT,    [FW_GP_SHARE] = GAMEPAD_BUTTON_MIDDLE_LEFT,
};
static const int k_rl_axis[FW_GP_NUM_AXES] = {
    [FW_GP_AXIS_LX] = GAMEPAD_AXIS_LEFT_X,         [FW_GP_AXIS_LY] = GAMEPAD_AXIS_LEFT_Y,
    [FW_GP_AXIS_RX] = GAMEPAD_AXIS_RIGHT_X,        [FW_GP_AXIS_RY] = GAMEPAD_AXIS_RIGHT_Y,
    [FW_GP_AXIS_L2] = GAMEPAD_AXIS_LEFT_TRIGGER,   [FW_GP_AXIS_R2] = GAMEPAD_AXIS_RIGHT_TRIGGER,
};

static int rl_available(void* ctx, int slot) {
    (void)ctx;
    return IsGamepadAvailable(slot);
}
static int rl_name(void* ctx, int slot, char* buf, int len) {
    (void)ctx;
    const char* n = GetGamepadName(slot);
    if (!n || !n[0]) return -1;
    snprintf(buf, (size_t)len, "%s", n);
    return 0;
}
static int rl_button(void* ctx, int slot, int b) {
    (void)ctx;
    return IsGamepadButtonDown(slot, k_rl_button[b]);
}
static float rl_axis(void* ctx, int slot, int a) {
    (void)ctx;
    return GetGamepadAxisMovement(slot, k_rl_axis[a]);
}

// ---------------------------------------------------------------- the app side

void gamepad_ui_init(GamepadUi* g, FwEngine* e, RackUi* rack, bool persist, const char* settings_path) {
    memset(g, 0, sizeof *g);
    g->engine = e;
    g->rack = rack;
    g->persist = persist;
    snprintf(g->path, sizeof g->path, "%s", settings_path ? settings_path : "");
    char want[FW_GP_NAME] = "";
    if (persist && g->path[0]) fw_settings_get(g->path, "gamepad", want, sizeof want);
    const FwGamepadApi api = {NULL, rl_available, rl_name, rl_button, rl_axis};
    fw_gp_input_init(&g->in, api, want);
    g->saved_changes = g->in.changes;
    rack->gamepad = &g->in;
}

static int any_switch(FwGraph* gr, int param) {
    for (int i = 0; i < gr->n_nodes; ++i) {
        const FwNode* n = gr->node[i];
        if (n->state == FW_NODE_LIVE && n->m->cls == &fw_gamepad_class && fw_param_target_value(&n->m->params[param]) > 0.5f)
            return 1;
    }
    return 0;
}

// Flip a switch param on every module of a class (one undo step each): to
// the opposite of the first one's state. Returns the new state, -1 if none.
static int toggle_all(GamepadUi* g, const FwModuleClass* cls, int param) {
    FwGraph* gr = &g->engine->graph;
    int to = -1;
    for (int i = 0; i < gr->n_nodes; ++i) {
        const FwNode* n = gr->node[i];
        if (n->state != FW_NODE_LIVE || n->m->cls != cls) continue;
        if (to < 0) to = fw_param_target_value(&n->m->params[param]) > 0.5f ? 0 : 1;
        rk_edit_param_set(&g->rack->edit, n->id, param, (float)to);
        rk_edit_param_end(&g->rack->edit);
    }
    return to;
}

bool gamepad_ui_frame(GamepadUi* g, double now, char* status, int status_len) {
    bool said = false;
    FwGpEdge edges[2 * FW_GP_NUM_BUTTONS];
    const unsigned plugs = g->in.plugs;
    const int n = fw_gp_input_poll(&g->in, now, edges, (int)(sizeof edges / sizeof edges[0]));
    FwGraph* gr = &g->engine->graph;
    int have = 0;
    for (int i = 0; i < gr->n_nodes; ++i) have |= gr->node[i]->state == FW_NODE_LIVE && gr->node[i]->m->cls == &fw_gamepad_class;

    if (have) {
        const int to_pads = any_switch(gr, FW_GP_P_TO_PADS);
        for (int i = 0; i < n; ++i) {
            if (edges[i].button >= FW_GP_HIT_BUTTONS) continue;
            fw_engine_send_at(g->engine, FW_MIDI_SRC_GAMEPAD, edges[i].time,
                              fw_gp_msg(edges[i].button, edges[i].pressed, to_pads, g->in.axes[FW_GP_AXIS_R2]));
            g->presses += edges[i].pressed;
        }
        const FwGpActions act = fw_gp_actions(edges, n, any_switch(gr, FW_GP_P_OPTIONS), any_switch(gr, FW_GP_P_SHARE));
        for (int k = 0; k < act.transport; ++k) {
            const int to = toggle_all(g, &fw_clock_class, FW_CLOCK_P_RUN);
            snprintf(status, (size_t)status_len, to < 0 ? "OPTIONS: no CLOCK in the patch" : to ? "OPTIONS: transport running" : "OPTIONS: transport stopped");
            said = true;
        }
        for (int k = 0; k < act.record; ++k) {
            const int to = toggle_all(g, &fw_pads_class, FW_PADS_P_RECORD);
            snprintf(status, (size_t)status_len, to < 0 ? "SHARE: no PADS in the patch" : to ? "SHARE: PADS RECORD armed" : "SHARE: PADS RECORD off");
            said = true;
        }
    }
    char label[sizeof ((FwGamepad*)0)->status];
    fw_gp_input_label(&g->in, label, sizeof label);
    const int connected = g->in.state == FW_GP_STATE_CONNECTED;
    for (int i = 0; i < gr->n_nodes; ++i) {
        FwNode* nd = gr->node[i];
        if (nd->state != FW_NODE_LIVE || nd->m->cls != &fw_gamepad_class) continue;
        FwGamepad* gp = (FwGamepad*)nd->m;
        fw_gamepad_set_frame(gp, g->in.axes, g->in.held, connected);
        snprintf(gp->status, sizeof gp->status, "%s", label);
    }
    if (g->in.plugs != plugs && have) {
        snprintf(status, (size_t)status_len, "Controller: %s", label);
        said = true;
    }
    if (g->in.changes != g->saved_changes) {
        g->saved_changes = g->in.changes;
        if (g->persist && g->path[0]) fw_settings_set(g->path, "gamepad", g->in.want);
    }
    return said;
}
