// Fernwire app: window, knob panels, computer-keyboard piano, kick pad,
// MIDI panel, record button, output meter, patch Load / Save / Save As and
// a debug list of the patch graph. The UI thread only talks to the audio
// thread through lock-free paths: the engine's plan hand-off (patch
// edits), param atomics, the MIDI inbox (computer keys, piano and pad send
// MIDI messages, the same path as a MIDI device), the recorder ring and the
// meter / kick hit atomics.
//
// Milestone 4a: the panels are built from the loaded patch's modules, at
// the positions saved in the patch. (Jacks, cables and a rack view: 4b.)

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/midi_ui.h"
#include "app/ui.h"
#include "dsp/clock.h"
#include "dsp/kick.h"
#include "dsp/output.h"
#include "engine/alloc.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "midi/midi_cv.h"
#include "platform/audio_out.h"
#include "platform/clock.h"
#include "platform/midi_in.h"
#include "raylib.h"

#define WIN_W 1560
#define WIN_H 800 // fits a 1600x900 screen with the title bar and taskbar
#define KNOB_R 18.0f
#define CELL_W 74
#define CELL_H 80
#define PAD_W 96
#define PANEL_HEAD 34
#define PANEL_GAP 14
#define MAX_PANELS 64
#define MAX_FILES 64
#define PERIOD_FRAMES 256 // 5.3 ms at 48 kHz
#define FW_KB_NOTES 25    // on-screen / computer keyboard: C3..C5
#define KB_BASE_NOTE 48   // MIDI note of its lowest key (C3)
#define KEY_VELOCITY 100  // computer keys

static FwEngine g_engine; // large (recorder ring): static, never on the stack

// Two-octave computer keyboard, tracker style: Z row = C3..B3, Q row = C4..C5.
static const int k_note_keys[FW_KB_NOTES] = {
    KEY_Z, KEY_S, KEY_X, KEY_D, KEY_C, KEY_V, KEY_G, KEY_B, KEY_H, KEY_N, KEY_J, KEY_M,
    KEY_Q, KEY_TWO, KEY_W, KEY_THREE, KEY_E, KEY_R, KEY_FIVE, KEY_T, KEY_SIX, KEY_Y, KEY_SEVEN, KEY_U,
    KEY_I,
};
static const char* k_note_key_names[FW_KB_NOTES] = {
    "Z", "S", "X", "D", "C", "V", "G", "B", "H", "N", "J", "M",
    "Q", "2", "W", "3", "E", "R", "5", "T", "6", "Y", "7", "U", "I",
};

typedef struct {
    int id;          // module id (MIDI learn is keyed by it)
    FwModule* m;
    Color accent;
    Rectangle rect;
    int cols;
    bool has_pad;    // the kick pad, after the knobs
    const char* tag; // small text at the right of the header
} Panel;

typedef enum { MODAL_NONE, MODAL_LOAD, MODAL_SAVE_AS } Modal;

typedef struct {
    UiState ui;
    Panel panels[MAX_PANELS];
    int n_panels;
    unsigned graph_version; // panels built for this graph version
    float piano_y;
    Rectangle midi_rect;
    bool key_down[FW_KB_NOTES]; // held on the computer keyboard
    int mouse_note;             // held with the mouse on the piano, -1 = none
    int mouse_vel;              // its velocity (from where the key was hit)
    bool sounding[FW_KB_NOTES]; // what we've told the engine is held
    int sent_channel;           // channel those notes went out on
    float meter[2], hold[2];
    double hold_time[2];
    double limit_lamp_until;
    char status[600];
    bool audio_ok;
    unsigned kick_hits_seen;
    float pad_flash;
    int pad_note;               // kick note held on the pad / 1 key, -1 = none
    MidiUi midi;

    // Patch file.
    char patch_dir[512];
    char patch_path[600];
    uint64_t saved_hash; // patch_hash() when last loaded / saved
    bool persist;        // false in smoke mode
    Modal modal;
    char files[MAX_FILES][256];
    int n_files;
    char save_name[48];

    // Debug list of the graph.
    bool show_graph;
    FwPlan* debug_plan; // compiled here for display (the audio thread has its own)
    unsigned debug_version;
} App;

// ---------------------------------------------------------------- patch access

static FwModule* first_of(const char* type) {
    FwNode* n = fw_graph_find_type(&g_engine.graph, type);
    return n ? n->m : NULL;
}
static FwMidiCv* first_midi_cv(void) { return (FwMidiCv*)first_of("MIDI-CV"); }

// Changes since the last load / save: structure, MIDI mappings, knobs.
static uint64_t patch_hash(void) {
    const FwGraph* g = &g_engine.graph;
    uint64_t h = 1469598103934665603ull;
    h = (h ^ g->version) * 1099511628211ull;
    h = (h ^ fw_learn_version(&g_engine.router.learn)) * 1099511628211ull;
    for (int i = 0; i < g->n_nodes; ++i) {
        FwModule* m = g->node[i]->m;
        for (int k = 0; k < m->cls->n_params; ++k)
            h = (h ^ atomic_load_explicit(&m->params[k].target, memory_order_relaxed)) * 1099511628211ull;
    }
    return h;
}

// ---------------------------------------------------------------- layout

static Panel* add_panel(App* a, FwNode* n) {
    Panel* p = &a->panels[a->n_panels++];
    memset(p, 0, sizeof *p);
    p->id = n->id;
    p->m = n->m;
    const uint32_t c = n->type->color;
    p->accent = (Color){(unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c, 255};
    if (strcmp(n->label, n->type->name) != 0) p->tag = n->type->name;      // e.g. "ADSR"
    if (n->m->cls == &fw_kick_class) p->tag = ((FwKick*)n->m)->model->name; // the sound model
    const int np = n->m->cls->n_params;
    // Up to 4 knobs in a row; 5-6 in rows of 3; more in two rows.
    p->cols = np <= 4 ? (np ? np : 1) : (np <= 6 ? 3 : (np + 1) / 2);
    const int rows = np ? (np + p->cols - 1) / p->cols : 1;
    p->rect = (Rectangle){n->x, n->y, (float)(p->cols * CELL_W + 20), (float)(PANEL_HEAD + rows * CELL_H + 6)};
    if (n->m->cls == &fw_kick_class) {
        p->has_pad = true;
        p->rect.width += PAD_W + 8;
    }
    return p;
}

// Panels for every module of the patch, at the patch's positions. OUTPUT
// panels become a tall column holding the meters; the MIDI panel fills
// the rest of the bottom row.
static void build_panels(App* a) {
    const FwGraph* g = &g_engine.graph;
    a->n_panels = 0;
    for (int i = 0; i < g->n_nodes && a->n_panels < MAX_PANELS; ++i)
        if (g->node[i]->state == FW_NODE_LIVE) add_panel(a, g->node[i]);
    float bottom = 72 + 120, last_y = 72;
    for (int i = 0; i < a->n_panels; ++i) {
        const Panel* p = &a->panels[i];
        if (p->m->cls == &fw_output_class) continue;
        bottom = fmaxf(bottom, p->rect.y + p->rect.height);
        last_y = fmaxf(last_y, p->rect.y);
    }
    float row_right = 20, row_h = 120;
    for (int i = 0; i < a->n_panels; ++i) {
        Panel* p = &a->panels[i];
        if (p->m->cls == &fw_output_class) {
            p->rect.width = 106;
            p->rect.height = fmaxf(bottom - p->rect.y, 260);
        } else if (p->rect.y == last_y) {
            row_right = fmaxf(row_right, p->rect.x + p->rect.width);
            row_h = fmaxf(row_h, p->rect.height);
        }
    }
    a->midi_rect = (Rectangle){row_right + PANEL_GAP, last_y, WIN_W - 150 - (row_right + PANEL_GAP), row_h};
    if (a->midi_rect.width < 430) a->midi_rect.width = 430; // (an odd layout may overlap: 4b brings a rack view)
    a->piano_y = fminf(bottom + 24, WIN_H - 126);
    a->graph_version = g->version;
}

// ---------------------------------------------------------------- notes

static void send_ui(FwMidiMsg msg) { fw_engine_send(&g_engine, FW_MIDI_SRC_UI, msg); }

// Computer keys and the on-screen piano send MIDI notes on the synth
// channel: exactly what a MIDI keyboard would.
static void sync_notes(App* a) {
    const int ch = midi_ui_synth_channel(&a->midi);
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        const bool want = a->key_down[n] || a->mouse_note == n;
        if (want && !a->sounding[n]) {
            const int vel = a->mouse_note == n && !a->key_down[n] ? a->mouse_vel : KEY_VELOCITY;
            send_ui(fw_midi_note_on(ch, KB_BASE_NOTE + n, vel));
            a->sent_channel = ch;
        }
        if (!want && a->sounding[n]) send_ui(fw_midi_note_off(a->sent_channel, KB_BASE_NOTE + n));
        a->sounding[n] = want;
    }
}

static void kick_press(App* a, int velocity) {
    if (a->pad_note >= 0) return;
    a->pad_note = midi_ui_kick_note(&a->midi);
    send_ui(fw_midi_note_on(midi_ui_kick_channel(&a->midi), a->pad_note, velocity));
}

static void kick_release(App* a) {
    if (a->pad_note < 0) return;
    send_ui(fw_midi_note_off(midi_ui_kick_channel(&a->midi), a->pad_note));
    a->pad_note = -1;
}

static void handle_note_keys(App* a) {
    if (!IsWindowFocused() || a->modal != MODAL_NONE) {
        // Keys released while unfocused never arrive: drop everything.
        memset(a->key_down, 0, sizeof a->key_down);
        a->mouse_note = -1;
        return;
    }
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        if (IsKeyPressed(k_note_keys[n])) a->key_down[n] = true;
        if (IsKeyReleased(k_note_keys[n])) a->key_down[n] = false;
    }
    FwMidiCv* kb = first_midi_cv();
    if (kb) {
        FwParam* oct = &kb->m.params[FW_MCV_P_OCTAVE];
        const float step = 1.0f / 6.0f; // the octave knob spans -3..+3
        if (IsKeyPressed(KEY_UP)) fw_param_set_norm(oct, fw_param_get_norm(oct) + step);
        if (IsKeyPressed(KEY_DOWN)) fw_param_set_norm(oct, fw_param_get_norm(oct) - step);
    }
    if (IsKeyPressed(KEY_ONE)) kick_press(a, 127);
    if (IsKeyReleased(KEY_ONE)) kick_release(a);
}

// ---------------------------------------------------------------- record

static void toggle_record(App* a) {
    FwRecorder* rec = &g_engine.rec;
    if (fw_recorder_is_recording(rec)) {
        const double secs = fw_recorder_seconds(rec);
        if (fw_recorder_stop(rec) == 0)
            snprintf(a->status, sizeof a->status, "Saved %s  (%.1f s, 24-bit 48 kHz stereo)", rec->path, secs);
        else
            snprintf(a->status, sizeof a->status, "Error finishing %s", rec->path);
        return;
    }
    char path[512];
    if (fw_recorder_make_path(path, sizeof path, "recordings") != 0 || fw_recorder_start(rec, path) != 0) {
        snprintf(a->status, sizeof a->status, "Could not open a WAV file in ./recordings");
        return;
    }
    snprintf(a->status, sizeof a->status, "Recording to %s", path);
}

// ---------------------------------------------------------------- patch files

static void after_load(App* a) {
    build_panels(a);
    a->saved_hash = patch_hash(); // (held notes carry over to the new patch's MIDI-CV)
    a->kick_hits_seen = 0;
}

static void load_patch(App* a, const char* path) {
    FwPatchLoadInfo info;
    if (fw_patch_load_file(&g_engine, path, &info) != 0) {
        snprintf(a->status, sizeof a->status, "Could not load %s: %s", path, info.problem);
        return;
    }
    snprintf(a->patch_path, sizeof a->patch_path, "%s", path);
    after_load(a);
    if (info.skipped)
        snprintf(a->status, sizeof a->status, "Loaded %s (%d modules, %d cables) - %d lines skipped, first: %s",
                 GetFileName(path), info.modules, info.cables, info.skipped, info.problem);
    else
        snprintf(a->status, sizeof a->status, "Loaded %s: %d modules, %d cables%s%s", GetFileName(path),
                 info.modules, info.cables, info.problem[0] ? " - " : "", info.problem);
}

static void save_patch(App* a, const char* path) {
    if (!a->persist) return;
    if (!DirectoryExists(a->patch_dir)) MakeDirectory(a->patch_dir);
    if (fw_patch_save_file(&g_engine, path) != 0) {
        snprintf(a->status, sizeof a->status, "Could not save %s", path);
        return;
    }
    snprintf(a->patch_path, sizeof a->patch_path, "%s", path);
    a->saved_hash = patch_hash();
    snprintf(a->status, sizeof a->status, "Saved %s", path);
}

static void open_load(App* a) {
    a->n_files = 0;
    if (DirectoryExists(a->patch_dir)) {
        FilePathList list = LoadDirectoryFilesEx(a->patch_dir, ".fwp", false);
        for (unsigned i = 0; i < list.count && a->n_files < MAX_FILES; ++i)
            snprintf(a->files[a->n_files++], sizeof a->files[0], "%s", list.paths[i]);
        UnloadDirectoryFiles(list);
    }
    a->modal = MODAL_LOAD;
}

static void open_save_as(App* a) {
    snprintf(a->save_name, sizeof a->save_name, "%s", GetFileNameWithoutExt(a->patch_path));
    a->modal = MODAL_SAVE_AS;
}

// Modal dialogs: a list of patches to load, or a name to save as.
static void draw_modal(App* a) {
    if (a->modal == MODAL_NONE) return;
    DrawRectangle(0, 0, WIN_W, WIN_H, Fade(BLACK, 0.55f));
    const bool loading = a->modal == MODAL_LOAD;
    const int rows = a->n_files > 12 ? 12 : (a->n_files ? a->n_files : 1);
    const float h = loading ? 90.0f + (float)rows * 22.0f : 130.0f;
    const Rectangle r = {WIN_W / 2.0f - 220, 140, 440, h};
    DrawRectangleRounded(r, 0.04f, 6, UI_PANEL);
    DrawRectangleRoundedLinesEx(r, 0.04f, 6, 1.0f, UI_PANEL_EDGE);
    DrawText(loading ? "LOAD PATCH" : "SAVE PATCH AS", (int)r.x + 16, (int)r.y + 14, 10, UI_TEXT);
    DrawText(TextFormat("in %s/", a->patch_dir), (int)r.x + 120, (int)r.y + 14, 10, UI_TEXT_DIM);
    const Rectangle cancel = {r.x + r.width - 96, r.y + r.height - 34, 80, 22};
    if (ui_button_small(cancel, "CANCEL", (Color){44, 48, 46, 255}, UI_TEXT) || IsKeyPressed(KEY_ESCAPE)) {
        a->modal = MODAL_NONE;
        return;
    }
    if (loading) {
        if (a->n_files == 0) DrawText("no .fwp files here", (int)r.x + 16, (int)r.y + 40, 10, UI_TEXT_DIM);
        if (patch_hash() != a->saved_hash)
            DrawText("unsaved changes to the current patch will be lost", (int)r.x + 16,
                     (int)(r.y + r.height - 28), 10, UI_WARN);
        for (int i = 0; i < a->n_files && i < 12; ++i) {
            const Rectangle row = {r.x + 12, r.y + 36 + i * 22.0f, r.width - 24, 20};
            const bool over = CheckCollisionPointRec(GetMousePosition(), row);
            DrawRectangleRec(row, over ? (Color){48, 52, 70, 255} : (Color){24, 27, 25, 255});
            DrawText(GetFileName(a->files[i]), (int)row.x + 8, (int)row.y + 5, 10, UI_TEXT);
            if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                char path[256];
                snprintf(path, sizeof path, "%s", a->files[i]);
                a->modal = MODAL_NONE;
                load_patch(a, path);
                return;
            }
        }
        return;
    }
    // Save as: letters, digits, space, - and _.
    for (int c = GetCharPressed(); c; c = GetCharPressed()) {
        const size_t len = strlen(a->save_name);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' ||
                        c == '-' || c == '_';
        if (ok && len + 1 < sizeof a->save_name) {
            a->save_name[len] = (char)c;
            a->save_name[len + 1] = '\0';
        }
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && a->save_name[0])
        a->save_name[strlen(a->save_name) - 1] = '\0';
    const Rectangle field = {r.x + 16, r.y + 40, r.width - 32, 26};
    DrawRectangleRec(field, (Color){24, 27, 25, 255});
    DrawText(TextFormat("%s%s.fwp", a->save_name, fmod(GetTime(), 1.0) < 0.5 ? "|" : " "), (int)field.x + 8,
             (int)field.y + 8, 10, UI_TEXT);
    const Rectangle ok = {r.x + r.width - 184, r.y + r.height - 34, 80, 22};
    if ((ui_button_small(ok, "SAVE", (Color){48, 52, 76, 255}, UI_TEXT) || IsKeyPressed(KEY_ENTER)) &&
        a->save_name[0]) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s.fwp", a->patch_dir, a->save_name);
        a->modal = MODAL_NONE;
        save_patch(a, path);
    }
}

// The debug list: modules in execution order, every cable, feedback marked.
static void draw_graph_debug(App* a) {
    FwGraph* g = &g_engine.graph;
    if (!a->debug_plan || a->debug_version != g->version) {
        fw_plan_free(a->debug_plan);
        a->debug_plan = fw_graph_compile(g);
        a->debug_version = g->version;
    }
    const FwPlan* p = a->debug_plan;
    if (!p) return;
    const Rectangle r = {20, 64, 900, a->piano_y - 76};
    DrawRectangleRec(r, Fade((Color){14, 16, 15, 255}, 0.94f));
    DrawRectangleLinesEx(r, 1.0f, UI_PANEL_EDGE);
    const int sub = atomic_load(&g_engine.sub_block);
    DrawText(TextFormat("PATCH GRAPH   %d modules, %d cables (%d feedback: %d samples late)   sub-block %d   plan #%llu",
                        p->n, g->n_cables, p->n_fb, sub, sub, (unsigned long long)g->seq),
             (int)r.x + 12, (int)r.y + 10, 10, UI_TEXT);
    DrawText("ORDER  ID  TYPE        LABEL", (int)r.x + 12, (int)r.y + 32, 10, UI_TEXT_DIM);
    for (int k = 0; k < p->n && 48 + k * 13 < r.height - 10; ++k) {
        const FwNode* n = p->entry[k].node;
        DrawText(TextFormat("%5d %3d  %-10s  %s%s", k + 1, n->id, n->type->name, n->label,
                            n->state == FW_NODE_LIVE ? "" : "  (removing)"),
                 (int)r.x + 12, (int)r.y + 48 + k * 13, 10, n->state == FW_NODE_LIVE ? UI_TEXT : UI_TEXT_DIM);
    }
    DrawText("CABLES  (from > to)", (int)r.x + 330, (int)r.y + 32, 10, UI_TEXT_DIM);
    int row = 0;
    for (int k = 0; k < p->n; ++k) {
        const FwNode* d = p->entry[k].node;
        for (int i = 0; i < d->m->cls->n_in; ++i) {
            const FwCable* c = fw_graph_cable_into(g, d->id, i);
            const FwNode* s = c ? fw_graph_node(g, c->src_id) : NULL;
            if (!s) continue;
            const int col = row / 40, line = row % 40;
            if (48 + line * 13 < r.height - 10 && col < 2)
                DrawText(TextFormat("%s.%s > %s.%s%s", s->label, s->m->cls->outputs[c->src_port].name, d->label,
                                    d->m->cls->inputs[i].name, p->entry[k].bind[i].fb ? "  [feedback]" : ""),
                         (int)r.x + 330 + col * 290, (int)r.y + 48 + line * 13, 10,
                         p->entry[k].bind[i].fb ? UI_WARN : UI_TEXT);
            ++row;
        }
    }
}

// ---------------------------------------------------------------- drawing

static void draw_panel(App* a, Panel* p, int panel_index) {
    FwModule* m = p->m;
    DrawRectangleRounded(p->rect, 0.06f, 6, UI_PANEL);
    DrawRectangleRoundedLinesEx(p->rect, 0.06f, 6, 1.0f, UI_PANEL_EDGE);
    DrawRectangle((int)p->rect.x + 10, (int)p->rect.y + 10, 4, 14, p->accent);
    DrawText(m->label, (int)p->rect.x + 20, (int)p->rect.y + 10, 10, UI_TEXT);
    if (p->tag) {
        int w = MeasureText(p->tag, 10);
        DrawText(p->tag, (int)(p->rect.x + p->rect.width - 10 - w), (int)p->rect.y + 10, 10, UI_TEXT_DIM);
    }
    for (int i = 0; i < m->cls->n_params; ++i) {
        const int col = i % p->cols, row = i / p->cols;
        Vector2 c = {p->rect.x + 10 + col * CELL_W + CELL_W / 2.0f,
                     p->rect.y + PANEL_HEAD + row * CELL_H + KNOB_R + 8};
        FwParam* prm = &m->params[i];
        const int id = (panel_index + 1) * 100 + i + 1;
        if (prm->desc->unit && strcmp(prm->desc->unit, "on/off") == 0)
            ui_toggle(&a->ui, id, c, KNOB_R, prm, p->accent);
        else
            ui_knob(&a->ui, id, c, KNOB_R, prm, p->accent);
        midi_ui_knob_overlay(&a->midi, p->id, i, c, KNOB_R);
        if (a->ui.context_id == id) {
            char title[64];
            snprintf(title, sizeof title, "%s / %s", m->label, prm->desc->name);
            midi_ui_open_menu(&a->midi, p->id, i, prm, title, GetMousePosition());
        }
    }
}

// The kick pad: click to hit; higher on the pad = harder (velocity 38..127).
// It sends the kick note like a MIDI pad would, and flashes on every hit,
// whatever started it (pad, 1 key, MIDI, clock).
static void draw_kick_pad(App* a, Panel* p) {
    FwKick* kick = (FwKick*)p->m;
    Rectangle r = {p->rect.x + 10 + p->cols * CELL_W + 4, p->rect.y + PANEL_HEAD, PAD_W,
                   p->rect.height - PANEL_HEAD - 12};
    const Vector2 mouse = GetMousePosition();
    const bool over = !ui_blocked() && CheckCollisionPointRec(mouse, r);
    if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && a->ui.active == 0) {
        const float rel = (mouse.y - r.y) / r.height; // 0 top .. 1 bottom
        kick_press(a, (int)lroundf(127.0f * (1.0f - 0.7f * rel)));
    }
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && !IsKeyDown(KEY_ONE)) kick_release(a);
    const unsigned hits = fw_kick_hits(kick);
    if (hits != a->kick_hits_seen) {
        a->kick_hits_seen = hits;
        a->pad_flash = 1.0f;
    }
    a->pad_flash = fmaxf(0.0f, a->pad_flash - GetFrameTime() * 6.0f);
    Color base = over ? (Color){62, 58, 50, 255} : (Color){50, 47, 41, 255};
    DrawRectangleRounded(r, 0.12f, 6, base);
    if (a->pad_flash > 0.0f) DrawRectangleRounded(r, 0.12f, 6, Fade(UI_WARN, 0.75f * a->pad_flash));
    DrawRectangleRoundedLinesEx(r, 0.12f, 6, 1.0f, UI_PANEL_EDGE);
    ui_text_centered("KICK", r.x + r.width / 2, r.y + r.height / 2 - 14, 20, UI_TEXT);
    ui_text_centered("click or 1", r.x + r.width / 2, r.y + r.height / 2 + 10, 10, UI_TEXT_DIM);
    ui_text_centered("loud", r.x + r.width / 2, r.y + 6, 10, UI_TEXT_DIM);
    ui_text_centered("soft", r.x + r.width / 2, r.y + r.height - 16, 10, UI_TEXT_DIM);
}

static bool is_black(int note) {
    const int k = note % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

static void draw_piano(App* a, float x0, float y0) {
    const float ww = 42, wh = 110, bw = 26, bh = 68;
    FwMidiCv* kb = first_midi_cv();
    const int sounding = kb ? fw_midi_cv_sounding(kb) : -1;
    const int octave = kb ? (int)lroundf(fw_param_target_value(&kb->m.params[FW_MCV_P_OCTAVE])) : 0;
    Rectangle rects[FW_KB_NOTES];
    int white = 0;
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        if (!is_black(n)) {
            rects[n] = (Rectangle){x0 + white * ww, y0, ww - 2, wh};
            ++white;
        } else {
            rects[n] = (Rectangle){x0 + white * ww - bw / 2 - 1, y0, bw, bh};
        }
    }
    // Mouse: black keys sit on top, so test them first.
    const Vector2 mouse = GetMousePosition();
    int hover = -1;
    for (int pass = 0; pass < 2 && hover < 0; ++pass)
        for (int n = 0; n < FW_KB_NOTES; ++n)
            if (is_black(n) == (pass == 0) && CheckCollisionPointRec(mouse, rects[n])) {
                hover = n;
                break;
            }
    if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && a->ui.active == 0 && !ui_blocked()) {
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || a->mouse_note >= 0) {
            if (hover != a->mouse_note && hover >= 0) { // lower on the key = louder, like a real key
                const float rel = (mouse.y - rects[hover].y) / rects[hover].height;
                a->mouse_vel = (int)lroundf(40.0f + 87.0f * fminf(fmaxf(rel, 0.0f), 1.0f));
            }
            a->mouse_note = hover;
        }
    } else {
        a->mouse_note = -1;
    }

    for (int pass = 0; pass < 2; ++pass) {
        for (int n = 0; n < FW_KB_NOTES; ++n) {
            if (is_black(n) != (pass == 1)) continue;
            const bool held = a->sounding[n];
            const bool lead = n + KB_BASE_NOTE == sounding;
            Color body = is_black(n) ? (Color){28, 30, 29, 255} : (Color){226, 228, 218, 255};
            if (held) body = is_black(n) ? (Color){70, 120, 66, 255} : (Color){168, 220, 160, 255};
            if (lead) body = UI_FERN;
            DrawRectangleRounded(rects[n], 0.08f, 4, body);
            const Color label = is_black(n) ? UI_TEXT_DIM : (Color){90, 96, 88, 255};
            ui_text_centered(k_note_key_names[n], rects[n].x + rects[n].width / 2,
                             rects[n].y + rects[n].height - 20, 10, label);
            if (n % 12 == 0) {
                char name[16];
                snprintf(name, sizeof name, "C%d", 3 + n / 12 + octave);
                ui_text_centered(name, rects[n].x + rects[n].width / 2, rects[n].y + rects[n].height - 36, 10,
                                 (Color){120, 126, 116, 255});
            }
        }
    }
}

static void update_meters(App* a) {
    float pk[2] = {0, 0}, pre = 0;
    FwModule* out = first_of("OUTPUT");
    if (out) fw_output_take_peaks((FwOutput*)out, &pk[0], &pk[1], &pre);
    const double now = GetTime();
    const float fall = powf(10.0f, -26.0f * GetFrameTime() / 20.0f); // 26 dB/s fall
    for (int c = 0; c < 2; ++c) {
        a->meter[c] = fmaxf(pk[c], a->meter[c] * fall);
        if (pk[c] >= a->hold[c] || now > a->hold_time[c]) {
            a->hold[c] = pk[c];
            a->hold_time[c] = now + 1.5;
        }
    }
    if (pre > FW_OUT_KNEE) a->limit_lamp_until = now + 0.25;
}

static void draw_meters(App* a, float x, float y, float h) {
    ui_meter((Rectangle){x, y, 22, h}, a->meter[0], a->hold[0]);
    ui_meter((Rectangle){x + 28, y, 22, h}, a->meter[1], a->hold[1]);
    ui_text_centered("L", x + 11, y + h + 6, 10, UI_TEXT_DIM);
    ui_text_centered("R", x + 39, y + h + 6, 10, UI_TEXT_DIM);
    const int ticks[] = {0, -6, -12, -24, -48};
    for (int i = 0; i < 5; ++i) {
        float ty = y + h * (-(float)ticks[i] / 60.0f);
        DrawText(TextFormat("%d", ticks[i]), (int)x + 56, (int)ty - 4, 10, UI_TEXT_DIM);
    }
    const float peak_db = 20.0f * log10f(fmaxf(fmaxf(a->hold[0], a->hold[1]), 1e-6f));
    DrawText(peak_db > -99 ? TextFormat("%+.1f dB", peak_db) : "-inf dB", (int)x, (int)(y + h + 22), 10, UI_TEXT);
    const bool limiting = GetTime() < a->limit_lamp_until;
    DrawCircle((int)x + 6, (int)(y + h + 46), 5, limiting ? UI_WARN : (Color){60, 56, 44, 255});
    DrawText("LIMIT", (int)x + 16, (int)(y + h + 41), 10, limiting ? UI_WARN : UI_TEXT_DIM);
}

static void draw_top_bar(App* a) {
    DrawRectangle(0, 0, WIN_W, 56, (Color){24, 27, 25, 255});
    DrawText("FERNWIRE", 20, 14, 30, UI_FERN);
    DrawText("modular synth + kick  /  milestone 4a", 20 + MeasureText("FERNWIRE", 30) + 14, 26, 10, UI_TEXT_DIM);

    FwRecorder* rec = &g_engine.rec;
    const bool recording = fw_recorder_is_recording(rec);
    Rectangle btn = {440, 12, 110, 32};
    if (ui_button(btn, recording ? "STOP" : "REC", recording ? (Color){90, 30, 28, 255} : (Color){44, 48, 46, 255},
                  recording ? UI_TEXT : UI_REC))
        toggle_record(a);
    if (recording) {
        const bool blink = fmod(GetTime(), 1.0) < 0.6;
        DrawCircle(574, 28, 8, blink ? UI_REC : Fade(UI_REC, 0.25f));
        const double s = fw_recorder_seconds(rec);
        DrawText(TextFormat("REC  %02d:%04.1f", (int)(s / 60), fmod(s, 60.0)), 590, 14, 20, UI_REC);
        if (fw_recorder_dropped(rec) > 0)
            DrawText(TextFormat("%u frames dropped", fw_recorder_dropped(rec)), 760, 18, 10, UI_WARN);
    } else {
        DrawCircle(574, 28, 8, (Color){60, 40, 38, 255});
    }
    const char* learn = midi_ui_learn_status(&a->midi);
    if (learn)
        DrawText(learn, 590, 38, 10, UI_WARN);
    else
        DrawText(a->status, 590, 38, 10, recording ? UI_TEXT_DIM : UI_TEXT);

    // Patch: Load / Save / Save As, and the graph's debug list.
    const Color fill = {44, 48, 46, 255};
    const float px = 880, py = 10;
    if (ui_button_small((Rectangle){px, py, 56, 22}, "LOAD", fill, UI_TEXT)) open_load(a);
    if (ui_button_small((Rectangle){px + 62, py, 56, 22}, "SAVE", fill, a->persist ? UI_TEXT : UI_TEXT_DIM))
        save_patch(a, a->patch_path);
    if (ui_button_small((Rectangle){px + 124, py, 70, 22}, "SAVE AS", fill, a->persist ? UI_TEXT : UI_TEXT_DIM) &&
        a->persist)
        open_save_as(a);
    if (ui_button_small((Rectangle){px + 200, py, 64, 22}, "GRAPH", a->show_graph ? (Color){70, 66, 40, 255} : fill,
                        a->show_graph ? UI_WARN : UI_TEXT))
        a->show_graph = !a->show_graph;
    const bool modified = patch_hash() != a->saved_hash;
    DrawText(TextFormat("patch: %s%s", GetFileName(a->patch_path), modified ? "  (modified)" : ""), (int)px + 274,
             (int)py + 6, 10, modified ? UI_WARN : UI_TEXT_DIM);
    const char* dev = fw_audio_description();
    DrawText(dev, WIN_W - 20 - MeasureText(dev, 10), 38, 10, a->audio_ok ? UI_TEXT_DIM : UI_REC);
}

// ---------------------------------------------------------------- main

int main(void) {
    static App app;
    App* a = &app;
    memset(a, 0, sizeof *a);
    a->mouse_note = -1;
    a->pad_note = -1;
    snprintf(a->status, sizeof a->status, "Press SPACE or REC to record a 24-bit WAV");

    // Smoke-test mode (FERNWIRE_SMOKE=shot.png): hold notes, hit the kick,
    // connect the built-in MIDI test player, save and reload the patch
    // while it plays (to build/), remove a module, record, save screenshots
    // and exit. It never writes the user's patches or MIDI settings.
    const char* smoke = getenv("FERNWIRE_SMOKE");
    a->persist = smoke == NULL;

    fw_engine_init(&g_engine, FW_SAMPLE_RATE);
    g_engine.now = fw_time_now; // one clock for MIDI, UI events and audio
    // Patches live in ./patches (run from the project folder), else next to the exe's folder.
    snprintf(a->patch_dir, sizeof a->patch_dir, "%s", FW_PATCH_DIR);
    if (!DirectoryExists(a->patch_dir)) {
        const char* alt = TextFormat("%s../%s", GetApplicationDirectory(), FW_PATCH_DIR);
        if (DirectoryExists(alt)) snprintf(a->patch_dir, sizeof a->patch_dir, "%s", alt);
    }
    snprintf(a->patch_path, sizeof a->patch_path, "%.500s/default.fwp", a->patch_dir);
    FwPatchLoadInfo info;
    if (fw_patch_load_file(&g_engine, a->patch_path, &info) != 0) {
        fw_patch_load_default(&g_engine);
        snprintf(a->status, sizeof a->status, "%.400s not found: playing the built-in default (SAVE writes it)",
                 a->patch_path);
    } else if (info.skipped) {
        snprintf(a->status, sizeof a->status, "default.fwp: %d lines skipped, first: %s", info.skipped, info.problem);
    }
    after_load(a);

    // No VSYNC hint: on some drivers it fights SetTargetFPS and halves the
    // frame rate (measured 45 ms frames vs a steady 16.7 ms without it).
    SetConfigFlags(FLAG_MSAA_4X_HINT);
    InitWindow(WIN_W, WIN_H, "Fernwire");
    SetExitKey(KEY_NULL); // Esc must not quit mid-performance
    SetTargetFPS(60);

    midi_ui_init(&a->midi, &g_engine, smoke == NULL, GetApplicationDirectory());

    a->audio_ok = fw_audio_start(FW_SAMPLE_RATE, PERIOD_FRAMES, fw_engine_render, &g_engine) == 0;

    int frame = 0;
    double t10 = 0.0, worst = 0.0;

    while (!WindowShouldClose()) {
        ui_begin(&a->ui);
        fw_engine_pump(&g_engine); // publish edits, finish removals, free garbage
        if (g_engine.graph.version != a->graph_version) build_panels(a);
        ui_set_blocked(midi_ui_menu_input(&a->midi) || a->modal != MODAL_NONE);
        handle_note_keys(a);
        if (smoke) {
            if (frame == 10) toggle_record(a);
            a->key_down[12] = frame >= 10 && frame < 70; // C4
            a->key_down[19] = frame >= 20 && frame < 70; // G4 (last-note priority)
            if (frame == 12) kick_press(a, 127);
            if (frame == 14) kick_release(a);
            if (frame == 30) midi_ui_connect(&a->midi, a->midi.n_ports - 1); // the test player
            if (frame == 40 && fw_patch_save_file(&g_engine, "build/smoke-patch.fwp") == 0)
                load_patch(a, "build/smoke-patch.fwp"); // reload under the running audio
            if (frame == 50) { // live edit: remove the noise module (two-phase)
                FwNode* noise = fw_graph_find_type(&g_engine.graph, "NOISE");
                if (noise) fw_graph_remove(&g_engine.graph, noise->id);
            }
            if (frame == 92) a->show_graph = true;
        }
        if (IsKeyPressed(KEY_SPACE) && a->modal == MODAL_NONE) toggle_record(a);
        fw_recorder_pump(&g_engine.rec);
        update_meters(a);
        midi_ui_update(&a->midi);

        BeginDrawing();
        ClearBackground(UI_BG);
        draw_top_bar(a);
        for (int i = 0; i < a->n_panels; ++i) {
            draw_panel(a, &a->panels[i], i);
            if (a->panels[i].has_pad) draw_kick_pad(a, &a->panels[i]);
        }
        draw_piano(a, 20, a->piano_y);
        sync_notes(a); // after the piano so mouse notes count this frame
        for (int i = 0; i < a->n_panels; ++i) {
            const Panel* p = &a->panels[i];
            if (p->m == first_of("OUTPUT")) draw_meters(a, p->rect.x + 16, p->rect.y + 150, p->rect.height - 222);
        }
        midi_ui_draw_panel(&a->midi, a->midi_rect);

        const float tx = 20 + 15 * 42 + 24, ty = a->piano_y; // text to the right of the piano
        DrawText("PATCH", (int)tx, (int)ty, 10, UI_TEXT);
        DrawText(TextFormat("%s: %d modules, %d cables.  LOAD / SAVE / SAVE AS: .fwp text files in %s/",
                            GetFileName(a->patch_path), a->n_panels, g_engine.graph.n_cables, a->patch_dir),
                 (int)tx, (int)ty + 16, 10, UI_TEXT_DIM);
        DrawText("GRAPH lists the modules (in processing order) and every cable.  Patching with the mouse: "
                 "milestone 4b.",
                 (int)tx, (int)ty + 30, 10, UI_TEXT_DIM);
        DrawText("PLAY", (int)tx, (int)ty + 52, 10, UI_TEXT);
        DrawText("Z..M = C3..B3,  Q..I = C4..C5,  UP/DOWN octave,  1 = kick,  SPACE = record,  or any MIDI input",
                 (int)tx, (int)ty + 68, 10, UI_TEXT_DIM);
        DrawText("knobs: drag (Shift = fine), wheel, double-click = default, right-click = MIDI learn menu", (int)tx,
                 (int)ty + 82, 10, UI_TEXT_DIM);
        if (!a->audio_ok) DrawText("No audio device: running silent.", (int)tx, (int)ty + 100, 20, UI_REC);
        if (a->show_graph) draw_graph_debug(a);
        midi_ui_menu_draw(&a->midi);
        draw_modal(a);
        EndDrawing();
        if (smoke && ++frame == 10) t10 = GetTime();
        if (smoke && frame > 10 && GetFrameTime() > worst) worst = GetFrameTime();
        if (smoke && frame == 90) TakeScreenshot(smoke);
        if (smoke && frame == 95) {
            char shot[512];
            snprintf(shot, sizeof shot, "%s", smoke);
            char* dot = strrchr(shot, '.');
            if (dot) *dot = '\0';
            TakeScreenshot(TextFormat("%s-graph.png", shot));
        }
        if (smoke && frame == 89)
            printf("smoke: frames 10..89 averaged %.2f ms (worst %.2f ms)\n", (GetTime() - t10) * 1000.0 / 79.0,
                   worst * 1000.0);
        if (smoke && frame == 100) {
            toggle_record(a);
            FwClock* clock = (FwClock*)first_of("CLOCK");
            FwKick* kick = (FwKick*)first_of("KICK");
            printf("smoke: audio=%s | %s\n", a->audio_ok ? "ok" : "FAILED", fw_audio_description());
            printf("smoke: %s\n", a->status);
            printf("smoke: midi inputs %d, test player sent %u messages, clock %.1f bpm, kick hits %u\n",
                   a->midi.n_ports, fw_midi_in_received(), clock ? fw_clock_ext_bpm(clock) : 0.0f,
                   kick ? fw_kick_hits(kick) : 0u);
            printf("smoke: patch %s: %d modules, %d cables, plan #%llu, %d dead modules waiting; "
                   "allocations on the audio thread: %ld\n",
                   GetFileName(a->patch_path), a->n_panels, g_engine.graph.n_cables,
                   (unsigned long long)g_engine.graph.seq, g_engine.graph.n_dead, fw_alloc_audio_violations());
            break;
        }
    }

    midi_ui_shutdown(&a->midi); // saves the device, closes it
    fw_audio_stop();
    if (fw_recorder_is_recording(&g_engine.rec)) fw_recorder_stop(&g_engine.rec);
    fw_plan_free(a->debug_plan);
    fw_engine_free(&g_engine);
    CloseWindow();
    return 0;
}
