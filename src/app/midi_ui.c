#include "app/midi_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/clock.h"
#include "dsp/quality.h"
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

// The real ports, for io/midi_conn.
static int api_count(void* ctx) {
    (void)ctx;
    return fw_midi_port_count(FW_MIDI_DIR_IN);
}
static int api_name(void* ctx, int i, char* buf, int len) {
    (void)ctx;
    return fw_midi_port_name(FW_MIDI_DIR_IN, i, buf, len);
}
static int api_open(void* ctx, int i) { return fw_midi_in_open(i, on_midi, ctx); }
static void api_close(void* ctx) {
    (void)ctx;
    fw_midi_in_close();
}
static int api_lost(void* ctx) {
    (void)ctx;
    return fw_midi_in_lost();
}

static void clamp_selected(MidiUi* m) {
    if (m->selected >= m->conn.n_ports) m->selected = m->conn.n_ports - 1;
    if (m->selected < 0) m->selected = 0;
}

void midi_ui_rescan(MidiUi* m) {
    fw_midi_conn_rescan(&m->conn);
    clamp_selected(m);
    m->scroll = 0;
}

static void notes_off(MidiUi* m) {
    fw_engine_send(m->engine, FW_MIDI_SRC_UI, fw_midi_cc(midi_ui_synth_channel(m), 123, 0));
}

static void push_line(MidiUi* m, const char* text);

int midi_ui_connect_name(MidiUi* m, const char* name) {
    notes_off(m); // a new device: release anything the old one held
    const int r = fw_midi_conn_connect(&m->conn, name);
    const int i = fw_midi_conn_find(&m->conn, name);
    if (i >= 0) m->selected = i;
    clamp_selected(m);
    m->last_received = 0;
    if (r == FW_MIDI_OPEN_BUSY)
        push_line(m, "in use by another program: retrying");
    else if (r == FW_MIDI_OPEN_FAILED)
        push_line(m, TextFormat("driver error %d: retrying", fw_midi_in_error()));
    else if (r == FW_MIDI_OPEN_NO_PORT)
        push_line(m, "not plugged in: waiting for it");
    return r;
}

int midi_ui_connect(MidiUi* m, int port) {
    if (port < 0 || port >= m->conn.n_ports) return FW_MIDI_OPEN_NO_PORT;
    char name[FW_MIDI_CONN_NAME];
    snprintf(name, sizeof name, "%s", m->conn.ports[port]);
    return midi_ui_connect_name(m, name);
}

void midi_ui_disconnect(MidiUi* m) {
    fw_midi_conn_disconnect(&m->conn);
    notes_off(m);
}

void midi_ui_label(const MidiUi* m, char* buf, int len) { fw_midi_conn_label(&m->conn, buf, len); }

static void save(MidiUi* m) {
    m->saved_changes = m->conn.changes;
    if (m->persist) fw_midi_settings_save(m->path, m->conn.want, fw_quality_name(fw_quality()));
}

void midi_ui_save_settings(MidiUi* m) { save(m); }

void midi_ui_init(MidiUi* m, FwEngine* e, bool persist, const char* config_dir, const char* const* legacy_dirs) {
    memset(m, 0, sizeof *m);
    m->engine = e;
    m->persist = persist;
    snprintf(m->path, sizeof m->path, "%s%s", config_dir ? config_dir : "", FW_MIDI_SETTINGS_FILE);
    char device[FW_MIDI_CONN_NAME] = "";
    char quality[16] = "";
    if (persist && fw_midi_settings_load(m->path, device, sizeof device, quality, sizeof quality) != 0) {
        // First run with the per-user file: take the device an older copy remembered.
        for (int i = 0; legacy_dirs && legacy_dirs[i] && !device[0]; ++i) {
            char old[600];
            snprintf(old, sizeof old, "%s%s", legacy_dirs[i], FW_MIDI_SETTINGS_FILE);
            if (fw_midi_settings_load(old, device, sizeof device, NULL, 0) == 0 &&
                strcmp(device, FW_MIDI_TEST_PLAYER_NAME) == 0)
                device[0] = '\0'; // a test run, not a keyboard: keep looking
        }
        if (device[0]) m->saved_changes = (unsigned)-1; // write it to the new place
    }
    FwQuality q;
    if (persist && fw_quality_parse(quality, &q) == 0) fw_quality_set(q); // this computer's choice
    const FwMidiPortApi api = {e, api_count, api_name, api_open, api_close, api_lost};
    fw_midi_conn_init(&m->conn, api, device); // remembered even if it isn't plugged in now
    const int i = fw_midi_conn_find(&m->conn, device);
    m->selected = i >= 0 ? i : 0;
    clamp_selected(m);
}

void midi_ui_shutdown(MidiUi* m) {
    if (m->conn.changes != m->saved_changes) save(m);
    fw_midi_conn_shutdown(&m->conn);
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
    // Keep the wanted device connected; notice it going away.
    const bool was_open = fw_midi_conn_is_open(&m->conn);
    if (fw_midi_conn_poll(&m->conn, GetTime())) {
        clamp_selected(m);
        if (fw_midi_conn_is_open(&m->conn) && !was_open) {
            m->last_received = 0;
            push_line(m, TextFormat("connected: %.40s", m->conn.open));
        } else if (was_open && !fw_midi_conn_is_open(&m->conn)) {
            notes_off(m);
            push_line(m, "device unplugged: waiting for it");
        }
    }
    if (m->conn.changes != m->saved_changes) save(m);
}

// ---------------------------------------------------------------- device picker

#define DROP_W 440.0f
#define DROP_H (32.0f + VISIBLE_PORTS * ROW_H + 40.0f + 26.0f + MIDI_UI_MONITOR_LINES * 13 + 22.0f)

static Rectangle drop_rect(const MidiUi* m) {
    Rectangle r = {m->picker_anchor.x, m->picker_anchor.y + m->picker_anchor.height + 4, DROP_W, DROP_H};
    if (r.x + r.width > GetScreenWidth() - 4) r.x = GetScreenWidth() - 4 - r.width;
    return r;
}

void midi_ui_picker_button(MidiUi* m, Rectangle r) {
    m->picker_anchor = r;
    const bool open = fw_midi_conn_is_open(&m->conn);
    const bool lit = GetTime() < m->activity_until;
    const bool over = !ui_blocked() && CheckCollisionPointRec(GetMousePosition(), r);
    const bool trouble = !open && m->conn.want[0];
    DrawRectangleRounded(r, 0.3f, 6, over || m->picker_open ? (Color){52, 56, 72, 255} : (Color){40, 44, 54, 255});
    DrawRectangleRoundedLinesEx(r, 0.3f, 6, 1.0f, UI_PANEL_EDGE);
    DrawCircle((int)r.x + 11, (int)(r.y + r.height / 2), 4,
               lit ? k_accent : open ? UI_FERN : trouble ? UI_WARN : (Color){70, 60, 60, 255});
    char name[64];
    midi_ui_label(m, name, sizeof name);
    // Too long for the box: cut it, with "..".
    while (MeasureText(TextFormat("MIDI  %s", name), 10) > r.width - 30 && strlen(name) > 4) {
        name[strlen(name) - 3] = '\0';
        strcat(name, "..");
    }
    DrawText(TextFormat("MIDI  %s", name), (int)r.x + 22, (int)(r.y + r.height / 2 - 5), 10,
             open ? UI_TEXT : trouble ? UI_WARN : UI_TEXT_DIM);
    DrawTriangle((Vector2){r.x + r.width - 16, r.y + r.height / 2 - 3}, (Vector2){r.x + r.width - 8, r.y + r.height / 2 - 3},
                 (Vector2){r.x + r.width - 12, r.y + r.height / 2 + 2}, UI_TEXT_DIM);
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        m->picker_open = !m->picker_open;
        m->picker_opened_now = true;
    }
}

bool midi_ui_picker_input(MidiUi* m) {
    if (!m->picker_open) return false;
    if (m->picker_opened_now) { // the click that opened it
        m->picker_opened_now = false;
        return true;
    }
    if (IsKeyPressed(KEY_ESCAPE)) {
        m->picker_open = false;
        return true;
    }
    const Vector2 mouse = GetMousePosition();
    const bool inside = CheckCollisionPointRec(mouse, drop_rect(m)) || CheckCollisionPointRec(mouse, m->picker_anchor);
    if (!inside && (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT))) {
        m->picker_open = false; // a click outside closes it (and does nothing else)
        return true;
    }
    return inside;
}

void midi_ui_picker_draw(MidiUi* m) {
    if (!m->picker_open) return;
    const bool was_blocked = ui_blocked();
    ui_set_blocked(false); // the dropdown's own controls work while it owns the mouse
    FwEngine* e = m->engine;
    const Rectangle r = drop_rect(m);
    DrawRectangleRec((Rectangle){r.x + 4, r.y + 4, r.width, r.height}, Fade(BLACK, 0.45f));
    DrawRectangleRec(r, (Color){36, 40, 38, 255});
    DrawRectangleLinesEx(r, 1.0f, UI_PANEL_EDGE);
    const bool open = fw_midi_conn_is_open(&m->conn);
    const bool lit = GetTime() < m->activity_until;
    const int n_ports = m->conn.n_ports;
    DrawText("MIDI INPUT", (int)r.x + 12, (int)r.y + 10, 10, UI_TEXT);
    char state[64];
    midi_ui_label(m, state, sizeof state);
    const char* tag = open ? TextFormat("%u msgs", m->last_received) : state;
    DrawText(tag, (int)(r.x + r.width - 12 - MeasureText(tag, 10)), (int)r.y + 10, 10, UI_TEXT_DIM);

    // --- ports
    const float lx = r.x + 12, ly = r.y + 30, lw = r.width - 24;
    const Rectangle list = {lx, ly, lw, VISIBLE_PORTS * ROW_H};
    DrawRectangleRec(list, (Color){24, 27, 25, 255});
    const Vector2 mouse = GetMousePosition();
    const bool over_list = CheckCollisionPointRec(mouse, list);
    if (over_list) {
        const float w = GetMouseWheelMove();
        if (w < 0 && m->scroll + VISIBLE_PORTS < n_ports) ++m->scroll;
        if (w > 0 && m->scroll > 0) --m->scroll;
    }
    for (int row = 0; row < VISIBLE_PORTS; ++row) {
        const int i = m->scroll + row;
        if (i >= n_ports) break;
        const Rectangle rr = {lx, ly + row * ROW_H, lw, ROW_H};
        const bool connected = open && strcmp(m->conn.open, m->conn.ports[i]) == 0;
        const bool wanted = !open && strcmp(m->conn.want, m->conn.ports[i]) == 0;
        const bool hover = over_list && CheckCollisionPointRec(mouse, rr);
        if (i == m->selected || hover) DrawRectangleRec(rr, hover ? (Color){56, 60, 82, 255} : (Color){48, 52, 70, 255});
        if (hover && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            m->selected = i;
            if (!connected) midi_ui_connect(m, i); // one click connects
        }
        if (connected) DrawCircle((int)lx + 7, (int)(rr.y + ROW_H / 2), 3, lit ? k_accent : UI_FERN);
        if (wanted) DrawCircle((int)lx + 7, (int)(rr.y + ROW_H / 2), 3, UI_WARN);
        DrawText(TextFormat("%.60s", m->conn.ports[i]), (int)lx + 15, (int)rr.y + 4, 10, connected ? UI_TEXT : UI_TEXT_DIM);
    }
    if (n_ports == 0) DrawText("no MIDI inputs", (int)lx + 8, (int)ly + 4, 10, UI_TEXT_DIM);

    const float by = ly + VISIBLE_PORTS * ROW_H + 8;
    if (ui_button_small((Rectangle){lx, by, 96, 22}, "RESCAN", (Color){44, 48, 46, 255}, UI_TEXT)) midi_ui_rescan(m);
    const bool sel_connected = open && m->selected < n_ports && strcmp(m->conn.open, m->conn.ports[m->selected]) == 0;
    const bool sel_wanted = !open && m->conn.want[0] && m->selected < n_ports && strcmp(m->conn.want, m->conn.ports[m->selected]) == 0;
    const bool stop = sel_connected || sel_wanted; // disconnecting also stops the retries
    if (ui_button_small((Rectangle){lx + 104, by, 96, 22}, stop ? "DISCONNECT" : "CONNECT",
                        stop ? (Color){70, 44, 42, 255} : (Color){48, 52, 76, 255}, UI_TEXT)) {
        if (stop)
            midi_ui_disconnect(m);
        else
            midi_ui_connect(m, m->selected);
    }
    const char* info = open ? TextFormat("in: %.40s", m->conn.open)
                       : m->conn.state == FW_MIDI_CONN_BUSY
                           ? "busy: close other MIDI programs (or replug it)"
                       : m->conn.state == FW_MIDI_CONN_FAILED ? TextFormat("driver error %d: retrying", fw_midi_in_error())
                       : m->conn.want[0] ? TextFormat("waiting for: %.30s", m->conn.want)
                                         : "no keyboard? connect the built-in test player";
    DrawText(info, (int)lx + 210, (int)by + 6, 10, UI_TEXT_DIM);

    // --- clock and monitor
    const float my = by + 32;
    FwNode* cn = fw_graph_find_type(&e->graph, "CLOCK");
    FwClock* clock = cn ? (FwClock*)cn->m : NULL;
    const int st = clock ? fw_clock_ext_state(clock) : FW_CLOCK_EXT_OFF;
    const char* clk = !clock ? "clock: no CLOCK module"
                      : st == FW_CLOCK_EXT_OFF
                          ? "clock: internal"
                          : TextFormat("clock: %.1f bpm %s", fw_clock_ext_bpm(clock),
                                       st == FW_CLOCK_EXT_RUNNING ? "playing" : "stopped");
    DrawText("MONITOR", (int)lx, (int)my, 10, UI_TEXT_DIM);
    DrawText(clk, (int)lx + 80, (int)my, 10, st == FW_CLOCK_EXT_OFF ? UI_TEXT_DIM : UI_WARN);
    const Rectangle box = {lx, my + 16, lw, MIDI_UI_MONITOR_LINES * 13 + 8};
    DrawRectangleRec(box, (Color){24, 27, 25, 255});
    for (int i = 0; i < m->n_lines; ++i)
        DrawText(m->lines[i], (int)lx + 6, (int)(box.y + 5 + i * 13), 10, i == m->n_lines - 1 ? UI_TEXT : UI_TEXT_DIM);
    ui_set_blocked(was_blocked);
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
    if (m->menu_param) { // a knob (the PLAY buttons have no value to reset)
        kinds[n] = ITEM_DEFAULT;
        snprintf(labels[n++], 48, "Reset to default");
    }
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
            m->reset_pending = true; // the app applies it (one undo step)
            m->reset_id = m->menu_id;
            m->reset_index = m->menu_index;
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

bool midi_ui_take_reset(MidiUi* m, int* id, int* index) {
    if (!m->reset_pending) return false;
    m->reset_pending = false;
    *id = m->reset_id;
    *index = m->reset_index;
    return true;
}

const char* midi_ui_learn_status(MidiUi* m) {
    if (!fw_learn_armed(&m->engine->router.learn, NULL)) return NULL;
    return TextFormat("MIDI learn: move a controller for %s   (Esc or right-click > Cancel to stop)", m->learn_title);
}
