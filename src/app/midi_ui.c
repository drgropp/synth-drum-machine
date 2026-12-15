#include "app/midi_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/clock.h"
#include "io/midi_settings.h"
#include "platform/midi_in.h"

#define ROW_H 17
#define VISIBLE_PORTS 5
#define MENU_W 170
#define MENU_ITEM_H 20

static const Color k_accent = {150, 160, 236, 255};

// Driver / test-player thread -> engine inbox (lock-free).
static void on_midi(void* user, double t, FwMidiMsg msg) {
    fw_engine_send_at((FwEngine*)user, FW_MIDI_SRC_DEVICE, t, msg);
}

// A param of the first module of a type in the patch, NULL if none.
static FwParam* first_param(const MidiUi* m, const char* type, const char* param) {
    FwNode* n = fw_graph_find_type(&m->engine->graph, type);
    const int i = n ? fw_find_param(n->m, param) : -1;
    return i >= 0 ? &n->m->params[i] : NULL;
}

static int param_int(const MidiUi* m, const char* type, const char* param, int fallback) {
    FwParam* p = first_param(m, type, param);
    return p ? (int)lroundf(fw_param_target_value(p)) : fallback;
}

int midi_ui_synth_channel(const MidiUi* m) {
    const int c = param_int(m, "MIDI-CV", "CHANNEL", 1);
    return c == 0 ? 1 : c;
}
int midi_ui_kick_channel(const MidiUi* m) {
    const int c = param_int(m, "MIDI-TRIG", "CHANNEL", 10);
    return c == 0 ? 10 : c;
}
int midi_ui_kick_note(const MidiUi* m) { return param_int(m, "MIDI-TRIG", "NOTE", 36); }

void midi_ui_rescan(MidiUi* m) {
    m->n_ports = fw_midi_port_count(FW_MIDI_DIR_IN);
    if (m->n_ports > MIDI_UI_MAX_PORTS) m->n_ports = MIDI_UI_MAX_PORTS;
    for (int i = 0; i < m->n_ports; ++i)
        if (fw_midi_port_name(FW_MIDI_DIR_IN, i, m->ports[i], sizeof m->ports[i]) != 0)
            snprintf(m->ports[i], sizeof m->ports[i], "(port %d)", i);
    if (m->selected >= m->n_ports) m->selected = m->n_ports - 1;
    if (m->selected < 0) m->selected = 0;
    m->scroll = 0;
}

int midi_ui_connect(MidiUi* m, int port) {
    if (port < 0 || port >= m->n_ports) return -1;
    // A new device: release anything the old one held.
    fw_engine_send(m->engine, FW_MIDI_SRC_UI, fw_midi_cc(midi_ui_synth_channel(m), 123, 0));
    if (fw_midi_in_open(port, on_midi, m->engine) != 0) return -1;
    snprintf(m->device, sizeof m->device, "%s", m->ports[port]);
    m->selected = port;
    m->last_received = 0;
    m->dirty = true;
    return 0;
}

void midi_ui_disconnect(MidiUi* m) {
    fw_midi_in_close();
    fw_engine_send(m->engine, FW_MIDI_SRC_UI, fw_midi_cc(midi_ui_synth_channel(m), 123, 0));
    m->device[0] = '\0';
    m->dirty = true;
}

static void save(MidiUi* m) {
    m->dirty = false;
    if (m->persist) fw_midi_settings_save(m->path, m->device);
}

void midi_ui_init(MidiUi* m, FwEngine* e, bool persist, const char* app_dir) {
    memset(m, 0, sizeof *m);
    m->engine = e;
    m->persist = persist;
    snprintf(m->path, sizeof m->path, "%s%s", app_dir ? app_dir : "", FW_MIDI_SETTINGS_FILE);
    if (persist) fw_midi_settings_load(m->path, m->device, sizeof m->device);
    midi_ui_rescan(m);
    if (m->device[0]) {
        char want[128];
        snprintf(want, sizeof want, "%s", m->device);
        int found = -1;
        for (int i = 0; i < m->n_ports && found < 0; ++i)
            if (strcmp(m->ports[i], want) == 0) found = i;
        if (found < 0 || midi_ui_connect(m, found) != 0) snprintf(m->device, sizeof m->device, "%s", want);
        m->dirty = false; // keep remembering it even if it isn't plugged in now
    }
}

void midi_ui_shutdown(MidiUi* m) {
    if (m->dirty) save(m);
    fw_midi_in_close();
}

static void push_line(MidiUi* m, const char* text) {
    if (m->n_lines == MIDI_UI_MONITOR_LINES) {
        memmove(m->lines[0], m->lines[1], sizeof m->lines[0] * (MIDI_UI_MONITOR_LINES - 1));
        --m->n_lines;
    }
    snprintf(m->lines[m->n_lines++], sizeof m->lines[0], "%s", text);
}

void midi_ui_update(MidiUi* m) {
    FwMidiMonitorItem it;
    while (fw_midi_monitor_read(&m->engine->router, &it)) {
        char d[48], line[64];
        fw_midi_describe(it.msg, d, sizeof d);
        snprintf(line, sizeof line, "%s  %s", it.source == FW_MIDI_SRC_DEVICE ? "IN" : "UI", d);
        push_line(m, line);
    }
    const unsigned rx = fw_midi_in_received();
    if (rx != m->last_received) {
        m->last_received = rx;
        m->activity_until = GetTime() + 0.08;
    }
    if (!fw_learn_armed(&m->engine->router.learn, NULL)) m->learn_title[0] = '\0';
    if (IsKeyPressed(KEY_ESCAPE)) fw_learn_cancel(&m->engine->router.learn);
    if (m->dirty) save(m);
}

// [<] value [>] stepper. Returns -1, 0 or +1.
static int stepper(Rectangle r, const char* label, const char* value) {
    DrawText(label, (int)r.x, (int)r.y, 10, UI_TEXT_DIM);
    const Rectangle l = {r.x, r.y + 14, 20, 20}, v = {r.x + 22, r.y + 14, r.width - 44, 20},
                    rr = {r.x + r.width - 20, r.y + 14, 20, 20};
    int d = 0;
    if (ui_button_small(l, "<", (Color){44, 48, 46, 255}, UI_TEXT)) d = -1;
    if (ui_button_small(rr, ">", (Color){44, 48, 46, 255}, UI_TEXT)) d = +1;
    DrawRectangleRec(v, (Color){24, 27, 25, 255});
    ui_text_centered(value, v.x + v.width / 2, v.y + 5, 10, k_accent);
    if (!ui_blocked() && CheckCollisionPointRec(GetMousePosition(), v)) {
        const float w = GetMouseWheelMove();
        if (w > 0) d = +1;
        if (w < 0) d = -1;
    }
    return d;
}

// Step a whole-number param (channel, note, on/off) of the patch.
static void step_param(FwParam* p, int d) {
    if (!p || !d) return;
    fw_param_set_value(p, fw_param_target_value(p) + (float)d);
}

static const char* channel_text(FwParam* p) {
    if (!p) return "no module";
    const int c = (int)lroundf(fw_param_target_value(p));
    return c ? TextFormat("ch %d", c) : "OMNI";
}

void midi_ui_draw_panel(MidiUi* m, Rectangle r) {
    FwEngine* e = m->engine;
    DrawRectangleRounded(r, 0.06f, 6, UI_PANEL);
    DrawRectangleRoundedLinesEx(r, 0.06f, 6, 1.0f, UI_PANEL_EDGE);
    DrawRectangle((int)r.x + 10, (int)r.y + 10, 4, 14, k_accent);
    DrawText("MIDI", (int)r.x + 20, (int)r.y + 10, 10, UI_TEXT);
    const bool open = fw_midi_in_is_open();
    const bool lit = GetTime() < m->activity_until;
    DrawCircle((int)r.x + 60, (int)r.y + 15, 4, lit ? k_accent : (Color){52, 56, 70, 255});
    const char* tag = open ? TextFormat("%u msgs", m->last_received) : "not connected";
    DrawText(tag, (int)(r.x + r.width - 10 - MeasureText(tag, 10)), (int)r.y + 10, 10, UI_TEXT_DIM);

    // --- ports
    const float lx = r.x + 10, ly = r.y + 32, lw = 200;
    const Rectangle list = {lx, ly, lw, VISIBLE_PORTS * ROW_H};
    DrawRectangleRec(list, (Color){24, 27, 25, 255});
    const Vector2 mouse = GetMousePosition();
    const bool over_list = !ui_blocked() && CheckCollisionPointRec(mouse, list);
    if (over_list) {
        const float w = GetMouseWheelMove();
        if (w < 0 && m->scroll + VISIBLE_PORTS < m->n_ports) ++m->scroll;
        if (w > 0 && m->scroll > 0) --m->scroll;
    }
    for (int row = 0; row < VISIBLE_PORTS; ++row) {
        const int i = m->scroll + row;
        if (i >= m->n_ports) break;
        const Rectangle rr = {lx, ly + row * ROW_H, lw, ROW_H};
        const bool connected = open && strcmp(fw_midi_in_name(), m->ports[i]) == 0;
        if (i == m->selected) DrawRectangleRec(rr, (Color){48, 52, 70, 255});
        if (over_list && CheckCollisionPointRec(mouse, rr) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            if (m->selected == i && !connected) midi_ui_connect(m, i); // second click connects
            m->selected = i;
        }
        char name[40];
        snprintf(name, sizeof name, "%s", m->ports[i]);
        if (MeasureText(name, 10) > (int)lw - 22) snprintf(name + 26, sizeof name - 26, "...");
        if (connected) DrawCircle((int)lx + 7, (int)(rr.y + ROW_H / 2), 3, lit ? k_accent : UI_FERN);
        DrawText(name, (int)lx + 15, (int)rr.y + 4, 10, connected ? UI_TEXT : UI_TEXT_DIM);
    }
    if (m->n_ports == 0) DrawText("no MIDI inputs", (int)lx + 8, (int)ly + 4, 10, UI_TEXT_DIM);

    const float by = ly + VISIBLE_PORTS * ROW_H + 6;
    if (ui_button_small((Rectangle){lx, by, 96, 22}, "RESCAN", (Color){44, 48, 46, 255}, UI_TEXT)) midi_ui_rescan(m);
    const bool sel_connected = open && m->selected < m->n_ports && strcmp(fw_midi_in_name(), m->ports[m->selected]) == 0;
    if (ui_button_small((Rectangle){lx + 104, by, 96, 22}, sel_connected ? "DISCONNECT" : "CONNECT",
                        sel_connected ? (Color){70, 44, 42, 255} : (Color){48, 52, 76, 255}, UI_TEXT)) {
        if (sel_connected)
            midi_ui_disconnect(m);
        else if (midi_ui_connect(m, m->selected) != 0)
            push_line(m, "could not open that port");
    }
    const char* info = open ? (strlen(fw_midi_in_name()) > 28 ? TextFormat("in: %.26s...", fw_midi_in_name())
                                                               : TextFormat("in: %s", fw_midi_in_name()))
                            : (m->device[0] ? TextFormat("waiting for: %.24s", m->device) : "no keyboard? try the test player");
    DrawText(info, (int)lx, (int)(by + 30), 10, UI_TEXT_DIM);

    // --- the patch's MIDI modules (their params: saved with the patch)
    const float sx = r.x + 222, sw = 116;
    FwParam* synth_ch = first_param(m, "MIDI-CV", "CHANNEL");
    step_param(synth_ch, stepper((Rectangle){sx, r.y + 30, sw, 36}, "SYNTH CHANNEL", channel_text(synth_ch)));
    FwParam* kick_ch = first_param(m, "MIDI-TRIG", "CHANNEL");
    step_param(kick_ch, stepper((Rectangle){sx, r.y + 70, sw, 36}, "KICK CHANNEL", channel_text(kick_ch)));
    FwParam* kick_note = first_param(m, "MIDI-TRIG", "NOTE");
    const char* note_text = "no module";
    if (kick_note) {
        char nn[8];
        const int kn = (int)lroundf(fw_param_target_value(kick_note));
        fw_midi_note_name(kn, nn, sizeof nn);
        note_text = TextFormat("%d  %s", kn, nn);
    }
    step_param(kick_note, stepper((Rectangle){sx, r.y + 110, sw, 36}, "KICK NOTE", note_text));
    FwParam* sync = first_param(m, "CLOCK", "MIDI SYNC");
    const int cs = sync && fw_param_target_value(sync) > 0.5f;
    if (stepper((Rectangle){sx, r.y + 150, sw, 36}, "CLOCK SOURCE", !sync ? "no clock" : (cs ? "MIDI" : "INTERNAL")) &&
        sync)
        fw_param_set_value(sync, cs ? 0.0f : 1.0f);

    // --- monitor
    const float mx = r.x + 352, mw = r.x + r.width - 10 - mx;
    DrawText("MONITOR", (int)mx, (int)r.y + 32, 10, UI_TEXT_DIM);
    FwNode* cn = fw_graph_find_type(&e->graph, "CLOCK");
    FwClock* clock = cn ? (FwClock*)cn->m : NULL;
    const int st = clock ? fw_clock_ext_state(clock) : FW_CLOCK_EXT_OFF;
    const char* clk = st == FW_CLOCK_EXT_OFF ? (cs ? "clock: none (internal)" : "clock: internal")
                                             : TextFormat("clock: %.1f bpm %s", fw_clock_ext_bpm(clock),
                                                          st == FW_CLOCK_EXT_RUNNING ? "playing" : "stopped");
    DrawText(clk, (int)mx, (int)r.y + 46, 10, st == FW_CLOCK_EXT_OFF ? UI_TEXT_DIM : UI_WARN);
    const Rectangle box = {mx, r.y + 62, mw, MIDI_UI_MONITOR_LINES * 13 + 8};
    DrawRectangleRec(box, (Color){24, 27, 25, 255});
    for (int i = 0; i < m->n_lines; ++i)
        DrawText(m->lines[i], (int)mx + 6, (int)(box.y + 5 + i * 13), 10,
                 i == m->n_lines - 1 ? UI_TEXT : UI_TEXT_DIM);
}

// ---------------------------------------------------------------- learn menu

typedef enum { ITEM_LEARN, ITEM_CLEAR, ITEM_DEFAULT } ItemKind;

static bool armed_here(const MidiUi* m, int id, int index) {
    FwLearnTarget t;
    return fw_learn_armed(&m->engine->router.learn, &t) && t.id == id && t.param == index;
}

static int menu_items(MidiUi* m, ItemKind* kinds, char labels[][48]) {
    FwMidiLearn* l = &m->engine->router.learn;
    int n = 0, ch, cc;
    kinds[n] = ITEM_LEARN;
    snprintf(labels[n++], 48, armed_here(m, m->menu_id, m->menu_index) ? "Cancel MIDI learn" : "MIDI learn");
    if (fw_learn_get(l, m->menu_id, m->menu_index, &ch, &cc)) {
        kinds[n] = ITEM_CLEAR;
        snprintf(labels[n++], 48, "Clear CC%d (ch %d)", cc, ch);
    }
    kinds[n] = ITEM_DEFAULT;
    snprintf(labels[n++], 48, "Reset to default");
    return n;
}

static Rectangle menu_rect(MidiUi* m, int n) {
    Rectangle r = {m->menu_pos.x, m->menu_pos.y, MENU_W, 22 + n * MENU_ITEM_H + 4};
    if (r.x + r.width > GetScreenWidth()) r.x = GetScreenWidth() - r.width - 4;
    if (r.y + r.height > GetScreenHeight()) r.y = GetScreenHeight() - r.height - 4;
    return r;
}

void midi_ui_open_menu(MidiUi* m, int id, int index, FwParam* p, const char* title, Vector2 pos) {
    m->menu_open = true;
    m->menu_id = id;
    m->menu_index = index;
    m->menu_param = p;
    m->menu_pos = pos;
    snprintf(m->menu_title, sizeof m->menu_title, "%s", title);
}

bool midi_ui_menu_input(MidiUi* m) {
    if (!m->menu_open) return false;
    const bool left = IsMouseButtonPressed(MOUSE_BUTTON_LEFT), right = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
    if (IsKeyPressed(KEY_ESCAPE)) {
        m->menu_open = false;
        return true;
    }
    if (!left && !right) return true; // the menu owns the mouse while open
    ItemKind kinds[3];
    char labels[3][48];
    const int n = menu_items(m, kinds, labels);
    const Rectangle r = menu_rect(m, n);
    const Vector2 mouse = GetMousePosition();
    FwMidiLearn* l = &m->engine->router.learn;
    for (int i = 0; i < n && left; ++i) {
        const Rectangle it = {r.x, r.y + 22 + i * MENU_ITEM_H, r.width, MENU_ITEM_H};
        if (!CheckCollisionPointRec(mouse, it)) continue;
        if (kinds[i] == ITEM_LEARN) {
            if (armed_here(m, m->menu_id, m->menu_index)) {
                fw_learn_cancel(l);
            } else {
                fw_learn_arm(l, m->menu_id, m->menu_index);
                snprintf(m->learn_title, sizeof m->learn_title, "%s", m->menu_title);
            }
        } else if (kinds[i] == ITEM_CLEAR) {
            fw_learn_clear(l, m->menu_id, m->menu_index);
        } else {
            fw_param_set_value(m->menu_param, m->menu_param->desc->def);
        }
    }
    m->menu_open = false; // any click closes it
    return true;
}

void midi_ui_menu_draw(MidiUi* m) {
    if (!m->menu_open) return;
    ItemKind kinds[3];
    char labels[3][48];
    const int n = menu_items(m, kinds, labels);
    const Rectangle r = menu_rect(m, n);
    DrawRectangleRec((Rectangle){r.x + 3, r.y + 3, r.width, r.height}, Fade(BLACK, 0.4f));
    DrawRectangleRec(r, (Color){40, 44, 42, 255});
    DrawRectangleLinesEx(r, 1.0f, UI_PANEL_EDGE);
    DrawText(m->menu_title, (int)r.x + 8, (int)r.y + 6, 10, UI_TEXT_DIM);
    const Vector2 mouse = GetMousePosition();
    for (int i = 0; i < n; ++i) {
        const Rectangle it = {r.x, r.y + 22 + i * MENU_ITEM_H, r.width, MENU_ITEM_H};
        if (CheckCollisionPointRec(mouse, it)) DrawRectangleRec(it, (Color){60, 66, 92, 255});
        DrawText(labels[i], (int)it.x + 10, (int)it.y + 5, 10, UI_TEXT);
    }
}

void midi_ui_knob_overlay(MidiUi* m, int id, int index, Vector2 c, float radius) {
    FwMidiLearn* l = &m->engine->router.learn;
    if (armed_here(m, id, index)) {
        const float a = 0.5f + 0.5f * sinf((float)GetTime() * 10.0f);
        DrawRing(c, radius + 9, radius + 11, 0, 360, 32, Fade(UI_WARN, 0.35f + 0.65f * a));
        DrawText("LEARN", (int)(c.x + radius - 4), (int)(c.y - radius - 12), 10, UI_WARN);
        return;
    }
    int ch, cc;
    if (fw_learn_get(l, id, index, &ch, &cc))
        DrawText(TextFormat("CC%d", cc), (int)(c.x + radius - 2), (int)(c.y - radius - 10), 10, k_accent);
}

const char* midi_ui_learn_status(MidiUi* m) {
    if (!fw_learn_armed(&m->engine->router.learn, NULL)) return NULL;
    return TextFormat("MIDI learn: move a controller for %s   (Esc or right-click > Cancel to stop)", m->learn_title);
}
