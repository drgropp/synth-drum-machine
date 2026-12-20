// Fernwire app: the window, the top bar (patch files, record, CPU,
// latency, MIDI device), the rack (app/rack_ui.c), the on-screen piano
// strip and the debug list of the patch graph (F12). The UI thread talks to
// the audio thread only through lock-free paths: the engine's plan
// hand-off (patch edits), param atomics, the MIDI inbox (computer keys,
// piano and pad send MIDI messages, the same path as a MIDI device), the
// recorder ring and the meter / light atomics.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/fastdraw.h"
#include "app/gamepad_ui.h"
#include "app/midi_ui.h"
#include "app/rack_ui.h"
#include "app/ui.h"
#include "dsp/clock.h"
#include "dsp/drum_seq.h"
#include "dsp/epiano.h"
#include "dsp/kick.h"
#include "dsp/quality.h"
#include "engine/alloc.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "engine/registry.h"
#include "io/patch_list.h"
#include "midi/gamepad.h"
#include "midi/midi_cv.h"
#include "dsp/poly_utils.h"
#include "midi/midi_learn.h"
#include "midi/pads.h"
#include "platform/audio_out.h"
#include "platform/clock.h"
#include "platform/midi_in.h"
#include "platform/paths.h"
#include "rack/layout.h"
#include "rack/pads.h"
#include "rack/steps.h"
#include "rack/theme.h"
#include "app/analog.h"
#include "rack/window.h"
#include "dsp/tuning.h"
#include "dsp/pitch_readout.h"
#include "dsp/free_time.h"
#include "io/midi_settings.h"
#include "raylib.h"

#define WIN_W 1560 // the first-run size: fits a 1600x900 screen with the title bar and taskbar
#define WIN_H 800  // (then resizable down to RK_WIN_MIN_W x RK_WIN_MIN_H; the size is remembered)
#define TOP_H 44
#define STATUS_H 18
#define PIANO_H 100
#define MAX_FILES 256 // .fwp files the LOAD dialog lists (patches/ and its subfolders)
#define LOAD_ROWS 22  // rows the LOAD dialog shows at once (the wheel scrolls the rest)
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

typedef enum { MODAL_NONE, MODAL_LOAD, MODAL_SAVE_AS } Modal;

typedef struct {
    UiState ui;
    RackUi rack;
    MidiUi midi;
    GamepadUi gamepad;
    bool show_piano;
    bool key_down[FW_KB_NOTES]; // held on the computer keyboard
    int mouse_note;             // held with the mouse on the piano, -1 = none
    int mouse_vel;
    bool sounding[FW_KB_NOTES]; // what we've told the engine is held
    int sent_channel;
    int pad_note;               // kick note held with the 1 key, -1 = none
    char status[600];
    bool audio_ok;
    float cpu_avg, cpu_peak;
    double cpu_peak_until;

    // Patch file.
    char patch_dir[512];
    char patch_path[600];
    uint64_t saved_hash; // rk_patch_hash() when last loaded / saved
    bool persist;        // false in smoke mode
    Modal modal;
    FwPatchEntry files[MAX_FILES]; // the LOAD list, in sections (io/patch_list.h)
    int n_files;
    int load_scroll;
    char save_name[48];

    // Window (resizable): top bar "..." menu, always on top, the geometry
    // remembered in the settings file.
    bool more_open;
    Rectangle more_rect, more_button;
    // The TUNING menu (top bar): the global tuning, saved with the patch.
    bool tuning_open;
    Rectangle tuning_rect, tuning_button;
    int tuning_scroll;
    char bar_name[600]; // this frame's patch name for the top bar (the patch hashed once a frame)
    bool bar_modified;
    bool on_top;
    RkWinGeom win_normal;  // the last size / position not maximized or minimized
    char win_saved[64];    // the "window" settings value last written
    double win_changed_at; // when the geometry last changed (saved once it settles)
    int last_w, last_h;
    double resized_at;     // the size last changed (a fitted view is fitted again once it settles)
    bool refit_pending;

    // Debug list of the graph (F12).
    bool show_graph;
    FwPlan* debug_plan; // compiled here for display (the audio thread has its own)
    unsigned debug_version;
} App;

static Vector2 v2_from_rk(RkVec p) { return (Vector2){p.x, p.y}; }

static FwMidiCv* first_midi_cv(void) {
    FwNode* n = fw_graph_find_type(&g_engine.graph, "MIDI-CV");
    return n ? (FwMidiCv*)n->m : NULL;
}

// The model of the newest voice sounding on an EPIANO (smoke run).
static const char* smoke_last_model(const FwNode* n) {
    if (!n) return "-";
    const FwEpiano* e = (const FwEpiano*)n->m;
    const FwEpSlot* best = NULL;
    for (int i = 0; i < FW_EP_SLOTS; ++i)
        if (e->slot[i].active && (!best || e->slot[i].age > best->age)) best = &e->slot[i];
    return best && best->model ? best->model->name : "none";
}

static uint64_t patch_hash(void) {
    const int play = fw_instrument_index(fw_midi_router_play(&g_engine.router));
    return rk_patch_hash(&g_engine.graph, &g_engine.router.learn) ^ (uint64_t)(play + 1) * 0x9E3779B97F4A7C15ull;
}

// ---------------------------------------------------------------- PLAY

// Step the top bar's PLAY to the next (+) / previous (-) instrument. The
// router releases what the old one was playing at the next block.
static void step_play(App* a, int dir) {
    const int n = fw_instrument_count();
    if (n <= 0 || dir == 0) return;
    int i = fw_instrument_index(fw_midi_router_play(&g_engine.router));
    i = ((i < 0 ? 0 : i) + dir % n + n) % n;
    const FwModuleType* t = fw_instrument_at(i);
    fw_midi_router_set_play(&g_engine.router, t->cls);
    if (fw_graph_find_type(&g_engine.graph, t->name))
        snprintf(a->rack.status, sizeof a->rack.status, "PLAY: %s  (the keyboard and MIDI notes play it)", t->cls->instrument);
    else
        snprintf(a->rack.status, sizeof a->rack.status,
                 "PLAY: %s - there is no %s in the patch yet (double-click the rack to add one)", t->cls->instrument, t->name);
    a->rack.status_time = GetTime();
}

static void play_button(App* a, Rectangle r, const char* text, int which) {
    const Color fill = {44, 48, 46, 255};
    if (ui_button_small(r, text, fill, UI_TEXT)) step_play(a, which == FW_LEARN_PLAY_NEXT ? 1 : -1);
    if (CheckCollisionPointRec(GetMousePosition(), r) && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) && !ui_blocked())
        midi_ui_open_menu(&a->midi, FW_LEARN_ID_PLAY, which, NULL, which == FW_LEARN_PLAY_NEXT ? "PLAY / next" : "PLAY / previous",
                          GetMousePosition());
    midi_ui_knob_overlay(&a->midi, FW_LEARN_ID_PLAY, which, (Vector2){r.x + r.width / 2, r.y + r.height / 2}, r.width / 2);
}

static float scr_w(void) { return (float)GetScreenWidth(); }
static float scr_h(void) { return (float)GetScreenHeight(); }

// The piano strip's help text: the full lines and the short ones (narrow windows).
static const char* const k_help_full[] = {
    "Z..M = C3..B3   Q..I = C4..C5   UP/DOWN octave   1 = kick   numpad = PADS (Ctrl accent)   or any MIDI input",
    "drag jacks to patch (Ctrl = another cable)   drag panels to move   right-click / double-click empty rack = add module",
    "Ctrl+wheel zoom   middle-drag or Space+drag pan   Ctrl+0 fit   Del delete   Ctrl+D duplicate   Ctrl+Z / Ctrl+Y undo / redo",
    "Ctrl+S save   Ctrl+O load   Ctrl+R record   F2 keys   F12 graph",
};
static const char* const k_help_brief[] = {
    "Z..M  Q..I play   UP/DOWN octave   1 kick",
    "drag jacks to patch   right-click rack = add",
    "Ctrl+wheel zoom   Ctrl+0 fit   Ctrl+Z undo",
    "Ctrl+S save   Ctrl+O load   Ctrl+R record",
};

static float widest(const char* const* lines, int n) {
    float w = 0;
    for (int i = 0; i < n; ++i) w = fmaxf(w, (float)MeasureText(lines[i], 10));
    return w;
}

static RkBottom bottom_layout(const App* a) {
    static float full = 0, brief = 0;
    if (full == 0) full = widest(k_help_full, 4), brief = widest(k_help_brief, 4);
    return rk_bottom_layout(scr_w(), scr_h(), TOP_H + STATUS_H, PIANO_H, a->show_piano, full, brief);
}

static Rectangle rack_area(const App* a) {
    const float top = TOP_H + STATUS_H;
    return (Rectangle){0, top, scr_w(), scr_h() - top - (bottom_layout(a).piano ? PIANO_H : 0)};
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

// Note keys play unless a text field has the keyboard or Ctrl is held
// (Ctrl+Z, Ctrl+D ... are editing shortcuts, not notes).
static void handle_note_keys(App* a, bool typing) {
    if (!IsWindowFocused() || typing) {
        // Keys released while unfocused never arrive: drop everything.
        memset(a->key_down, 0, sizeof a->key_down);
        a->mouse_note = -1;
        kick_release(a);
        return;
    }
    const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    for (int n = 0; n < FW_KB_NOTES; ++n) {
        if (IsKeyPressed(k_note_keys[n]) && !ctrl) a->key_down[n] = true;
        if (IsKeyReleased(k_note_keys[n])) a->key_down[n] = false;
    }
    FwMidiCv* kb = first_midi_cv();
    if (kb && !ctrl) {
        FwParam* oct = &kb->m.params[FW_MCV_P_OCTAVE];
        const float step = 1.0f / 6.0f; // the octave knob spans -3..+3
        if (IsKeyPressed(KEY_UP)) fw_param_set_norm(oct, fw_param_get_norm(oct) + step);
        if (IsKeyPressed(KEY_DOWN)) fw_param_set_norm(oct, fw_param_get_norm(oct) - step);
    }
    if (IsKeyPressed(KEY_ONE) && !ctrl) kick_press(a, 127);
    if (IsKeyReleased(KEY_ONE)) kick_release(a);
}

// ---------------------------------------------------------------- numpad pads

// The numeric keypad plays the first PADS module, laid out like the pads
// (rack/pads.h). GLFW reports these by scancode, so they work with NumLock on
// or off, and none of them is a note key or a rack shortcut. Ctrl = accent:
// Shift isn't reliable with the numpad on Windows (with NumLock on it reads as
// the navigation key and Windows sends a false Shift release).
static const int k_numpad_keys[RK_NUM_KEYS] = {
    KEY_KP_7, KEY_KP_8, KEY_KP_9, KEY_KP_SUBTRACT, KEY_KP_4, KEY_KP_5,       KEY_KP_6,      KEY_KP_ADD,
    KEY_KP_1, KEY_KP_2, KEY_KP_3, KEY_KP_ENTER,    KEY_KP_0, KEY_KP_DECIMAL, KEY_KP_DIVIDE, KEY_KP_MULTIPLY,
};

static uint32_t smoke_dseq_before[2]; // smoke run: DRUM SEQ kick / snare words before the PADS hits

static void handle_numpad(App* a, bool off) {
    if (off || !IsWindowFocused()) {
        rack_ui_pads_keys_release(&a->rack);
        return;
    }
    const bool accent = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    for (int k = 0; k < RK_NUM_KEYS; ++k) {
        const int pad = rk_pads_key_pad((RkNumKey)k);
        if (IsKeyPressed(k_numpad_keys[k])) rack_ui_pads_key(&a->rack, pad, true, accent);
        if (IsKeyReleased(k_numpad_keys[k])) rack_ui_pads_key(&a->rack, pad, false, false);
    }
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

static void after_load(App* a, int version) {
    rack_ui_patch_loaded(&a->rack, version);
    a->saved_hash = patch_hash(); // (held notes carry over to the new patch's MIDI-CV)
}

static void load_patch(App* a, const char* path) {
    FwPatchLoadInfo info;
    if (fw_patch_load_file(&g_engine, path, &info) != 0) {
        snprintf(a->status, sizeof a->status, "Could not load %.400s: %s", path, info.problem);
        return;
    }
    snprintf(a->patch_path, sizeof a->patch_path, "%s", path);
    after_load(a, info.version);
    if (info.skipped)
        snprintf(a->status, sizeof a->status, "Loaded %s (%d modules, %d cables) - %d lines skipped, first: %s",
                 GetFileName(path), info.modules, info.cables, info.skipped, info.problem);
    else
        snprintf(a->status, sizeof a->status, "Loaded %s: %d modules, %d cables%s%s", GetFileName(path),
                 info.modules, info.cables, info.version < 2 ? " (an older patch: modules laid out in rows)" : "",
                 info.problem[0] ? " - " : "");
}

// A built-in patch (the LOAD dialog's last rows). SAVE then writes it to
// its file in the patch folder.
// Smoke run: the milestone 6b chain, a RUMBLE kick (COLOUR, WIDTH) through
// every effect, the delay synced to the clock.
// Smoke: GAMEPAD's cross playing a KICK (trig + accent), TO PADS on, a PADS,
// a stopped CLOCK for OPTIONS to start.
static const char* const k_smoke_gp_patch =
    "fernwire-patch 3\n"
    "module 1 CLOCK 0 0 \"CLOCK\"\n"
    "module 2 GAMEPAD 8 0 \"GAMEPAD\"\n"
    "module 3 KICK 34 0 \"KICK\" seed=0xB00D\n"
    "module 4 OUTPUT 54 0 \"OUTPUT\"\n"
    "module 5 PADS 0 1 \"PADS\"\n"
    "param 1 RUN 0\n"
    "param 1 \"MIDI SYNC\" 0\n"
    "param 2 \"TO PADS\" 1\n"
    "param 2 \"L QUANT\" 1\n"
    "param 2 \"L RANGE\" 2\n"
    "cable 2 x 3 trig\n"
    "cable 2 x.a 3 accent\n"
    "cable 3 out 4 l\n";

// Smoke (milestone 8): a TUNING module, FREE PITCH into a PITCH READOUT, an
// EPIANO played by MIDI-CV through the TUNING module.
static const char* const k_smoke_tuning_patch =
    "fernwire-patch 3\n"
    "module 1 TUNING 0 0 \"TUNING\"\n"
    "module 2 \"FREE PITCH\" 8 0 \"FREE PITCH\"\n"
    "module 3 \"PITCH READOUT\" 18 0 \"READOUT\"\n"
    "module 4 MIDI-CV 26 0 \"MIDI-CV\"\n"
    "module 5 OUTPUT 54 0 \"OUTPUT\"\n"
    "param 2 PITCH 9\n"
    "param 2 FINE 7\n"
    "param 2 SNAP 0.5\n"
    "cable 2 pitch 3 pitch\n"
    "cable 1 tuning 4 tuning\n";

// Smoke (milestone 9): DRUM SEQ with nudged steps through FREE TIME into
// KICK; PADS recording FREE.
static const char* const k_smoke_groove_patch =
    "fernwire-patch 3\n"
    "module 1 CLOCK 0 0 \"CLOCK\"\n"
    "module 2 \"DRUM SEQ\" 8 0 \"DRUMS\"\n"
    "module 3 \"FREE TIME\" 34 0 \"FEEL\"\n"
    "module 4 KICK 0 1 \"KICK\"\n"
    "module 5 OUTPUT 20 1 \"OUTPUT\"\n"
    "module 6 PADS 26 1 \"PADS\"\n"
    "param 1 RUN 1\nparam 1 BPM 120\nparam 1 \"MIDI SYNC\" 0\n"
    "param 3 \"JITTER 1\" 6\nparam 3 \"DRIFT 1\" 8\nparam 3 \"NUDGE 1\" -5\nparam 3 VELOCITY 0.5\nparam 3 GHOST 0.3\n"
    "param 6 RECORD 1\nparam 6 FREE 1\n"
    "data 2 0 00005555\n"
    "data 2 30 00D82800\n"
    "cable 1 16th 2 clock\ncable 1 reset 2 reset\ncable 1 reset 3 reset\ncable 1 16th 6 clock\ncable 1 reset 6 reset\n"
    "cable 2 trig1 3 in1\ncable 2 acc1 3 acc1\ncable 3 out1 4 trig\ncable 3 vel1 4 accent\ncable 4 out 5 l\n";

// Smoke: a scripted controller (frames 300-360) instead of raylib's.
typedef struct {
    int frame, present;
} SmokePad;
static SmokePad g_smoke_pad;
static int sp_available(void* c, int s) { return s == 1 && ((SmokePad*)c)->present; }
static int sp_name(void* c, int s, char* buf, int len) {
    (void)c, (void)s;
    snprintf(buf, (size_t)len, "Smoke Test Controller");
    return 0;
}
static int sp_button(void* c, int s, int b) {
    (void)s;
    const int f = ((SmokePad*)c)->frame;
    switch (b) {
    case FW_GP_CROSS: return (f >= 300 && f < 303) || (f >= 304 && f < 305) || (f >= 348 && f < 356); // a hold, a one-frame tap, held across the replug
    case FW_GP_SQUARE: return f >= 306 && f < 308;
    case FW_GP_OPTIONS: return f >= 310 && f < 320;  // held 10 frames: one toggle
    case FW_GP_SHARE: return f >= 322 && f < 324;
    default: return 0;
    }
}
static float sp_axis(void* c, int s, int a) {
    (void)s;
    const int f = ((SmokePad*)c)->frame;
    if (a == FW_GP_AXIS_LX) return f >= 300 ? 0.62f : 0.0f;  // L QUANT X, RANGE 2: a semitone
    if (a == FW_GP_AXIS_LY) return f >= 300 ? -0.35f : 0.0f; // pushed up a little
    if (a == FW_GP_AXIS_RX) return f >= 300 ? -0.8f : 0.0f;
    if (a == FW_GP_AXIS_R2) return f >= 300 && f < 303 ? 0.6f : -1.0f; // the first hit accented
    if (a == FW_GP_AXIS_L2) return f >= 300 ? 0.0f : -1.0f;           // half
    return 0.0f;
}

static const char* const k_smoke_fx_patch =
    "fernwire-patch 3\n"
    "module 1 CLOCK 0 0 \"CLOCK\"\n"
    "module 2 KICK 8 0 \"KICK\" seed=0xB00D\n"
    "module 3 DRIVE 28 0 \"DRIVE\"\n"
    "module 4 CHORUS 36 0 \"CHORUS\" seed=0xC405\n"
    "module 5 DELAY 44 0 \"DELAY\" seed=0xDE1A\n"
    "module 6 REVERB 56 0 \"REVERB\"\n"
    "module 7 OUTPUT 68 0 \"OUTPUT\"\n"
    "param 1 RUN 1\n"
    "param 1 BPM 132\n"
    "param 1 \"MIDI SYNC\" 0\n"
    "param 2 MODEL 4\n"
    "param 2 COLOUR 0.7\n"
    "param 2 WIDTH 0.8\n"
    "param 3 DRIVE 0.3\n"
    "param 3 CURVE 3\n"
    "param 5 SYNC 1\n"
    "param 5 PING 1\n"
    "param 5 MIX 0.25\n"
    "param 6 MIX 0.2\n"
    "cable 1 clock 2 trig\n"
    "cable 1 accent 2 accent\n"
    "cable 2 out 3 l\n"
    "cable 2 r 3 r\n"
    "cable 3 l 4 l\n"
    "cable 3 r 4 r\n"
    "cable 4 l 5 l\n"
    "cable 4 r 5 r\n"
    "cable 1 clock 5 clock\n"
    "cable 5 l 6 l\n"
    "cable 5 r 6 r\n"
    "cable 6 l 7 l\n"
    "cable 6 r 7 r\n";

static void load_builtin(App* a, int i) {
    static const char* const files[] = {"default.fwp", "keys-and-drums.fwp", "sync-lead.fwp"};
    FwPatchLoadInfo info;
    if (fw_patch_load_text(&g_engine, fw_patch_builtin_text(i), &info) != 0) {
        snprintf(a->status, sizeof a->status, "Could not load the built-in patch: %s", info.problem);
        return;
    }
    snprintf(a->patch_path, sizeof a->patch_path, "%.400s/%s", a->patch_dir, i < 3 ? files[i] : "builtin.fwp");
    after_load(a, info.version);
    snprintf(a->status, sizeof a->status, "Loaded the built-in \"%s\": %d modules, %d cables", fw_patch_builtin_name(i),
             info.modules, info.cables);
}

static void save_patch(App* a, const char* path) {
    if (!a->persist) return;
    const char* dir = GetDirectoryPath(path);
    if (dir[0] && !DirectoryExists(dir)) MakeDirectory(dir); // patches/mine/ on the first save
    if (fw_patch_save_file(&g_engine, path) != 0) {
        snprintf(a->status, sizeof a->status, "Could not save %.500s", path);
        return;
    }
    snprintf(a->patch_path, sizeof a->patch_path, "%s", path);
    a->saved_hash = patch_hash();
    snprintf(a->status, sizeof a->status, "Saved %.500s", path);
}

// SAVE / Ctrl+S: in place for a patch from a subfolder of patches/, else
// into patches/mine/ under its name (io/patch_list.h): the shipped patches
// are never overwritten, the user's land in the backed-up folder.
static void save_current(App* a) {
    char path[600];
    fw_patch_save_target(a->patch_dir, a->patch_path, path, sizeof path);
    save_patch(a, path);
}

static void open_load(App* a) {
    a->n_files = 0;
    a->load_scroll = 0;
    if (DirectoryExists(a->patch_dir)) {
        FilePathList list = LoadDirectoryFilesEx(a->patch_dir, ".fwp", true); // subfolders too
        static const char* paths[MAX_FILES];
        const int n = list.count < MAX_FILES ? (int)list.count : MAX_FILES;
        for (int i = 0; i < n; ++i) paths[i] = list.paths[i];
        a->n_files = fw_patch_list_build(a->patch_dir, paths, n, a->files, MAX_FILES);
        UnloadDirectoryFiles(list);
    }
    a->modal = MODAL_LOAD;
}

static void open_save_as(App* a) {
    if (!a->persist) return;
    snprintf(a->save_name, sizeof a->save_name, "%s", GetFileNameWithoutExt(a->patch_path));
    a->modal = MODAL_SAVE_AS;
}

// The LOAD list as rows: a header per section (patches/, mine/, other
// subfolders, built-in), then its patches.
typedef struct {
    int file;    // index into a->files, or -1
    int builtin; // built-in patch index, or -1 (both -1: a section header)
    char header[300];
} LoadRow;

static int load_rows(const App* a, LoadRow* rows, int max) {
    int n = 0;
    for (int i = 0; i < a->n_files && n < max; ++i) {
        const char* sec = a->files[i].section;
        if (i == 0 || strcmp(sec, a->files[i - 1].section) != 0) {
            LoadRow* h = &rows[n++];
            h->file = h->builtin = -1;
            if (!sec[0]) snprintf(h->header, sizeof h->header, "patches/");
            else if (strcmp(sec, FW_PATCH_MINE_DIR) == 0)
                snprintf(h->header, sizeof h->header, "mine/   (your patches: SAVE puts them here)");
            else snprintf(h->header, sizeof h->header, "%.250s/", sec);
            if (n >= max) break;
        }
        rows[n].file = i, rows[n].builtin = -1, rows[n].header[0] = 0;
        ++n;
    }
    if (n < max) {
        rows[n].file = rows[n].builtin = -1;
        snprintf(rows[n++].header, sizeof rows[0].header, "built-in");
    }
    for (int i = 0; i < fw_patch_builtin_count() && n < max; ++i) {
        rows[n].file = -1, rows[n].builtin = i, rows[n].header[0] = 0;
        ++n;
    }
    return n;
}

// Modal dialogs: a list of patches to load, or a name to save as.
static void draw_modal(App* a) {
    if (a->modal == MODAL_NONE) return;
    ui_set_blocked(false);
    DrawRectangle(0, 0, (int)scr_w(), (int)scr_h(), Fade(BLACK, 0.55f));
    const bool loading = a->modal == MODAL_LOAD;
    static LoadRow rows[MAX_FILES + 64];
    const int n_rows = loading ? load_rows(a, rows, MAX_FILES + 64) : 0;
    // As many rows as the window has room for (up to LOAD_ROWS).
    const int fit_rows = (int)((scr_h() - TOP_H - 16 - 90) / 22);
    const int max_rows = fit_rows < 4 ? 4 : (fit_rows < LOAD_ROWS ? fit_rows : LOAD_ROWS);
    const int visible = n_rows < max_rows ? n_rows : max_rows;
    const float h = loading ? 90.0f + (float)visible * 22.0f : 130.0f;
    const float top = fminf(120.0f, fmaxf(TOP_H + 8.0f, (scr_h() - h) / 2));
    const Rectangle r = {scr_w() / 2.0f - 220, top, 440, h};
    DrawRectangleRounded(r, 0.04f, 6, UI_PANEL);
    DrawRectangleRoundedLinesEx(r, 0.04f, 6, 1.0f, UI_PANEL_EDGE);
    DrawText(loading ? "LOAD PATCH" : "SAVE PATCH AS", (int)r.x + 16, (int)r.y + 14, 10, UI_TEXT);
    DrawText(TextFormat(loading ? "from %s/" : "into %s/" FW_PATCH_MINE_DIR "/", a->patch_dir), (int)r.x + 120,
             (int)r.y + 14, 10, UI_TEXT_DIM);
    const Rectangle cancel = {r.x + r.width - 96, r.y + r.height - 34, 80, 22};
    if (ui_button_small(cancel, "CANCEL", (Color){44, 48, 46, 255}, UI_TEXT) || IsKeyPressed(KEY_ESCAPE)) {
        a->modal = MODAL_NONE;
        return;
    }
    if (loading) {
        // Scrolling: the wheel (the rack is blocked while the dialog is open).
        const int max_scroll = n_rows - visible;
        const float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) a->load_scroll += wheel > 0 ? -3 : 3;
        if (a->load_scroll > max_scroll) a->load_scroll = max_scroll;
        if (a->load_scroll < 0) a->load_scroll = 0;
        if (a->n_files == 0)
            DrawText("no .fwp files in the patch folder", (int)r.x + 200, (int)r.y + 40, 10, UI_TEXT_DIM);
        if (patch_hash() != a->saved_hash)
            DrawText("unsaved changes to the current patch will be lost", (int)r.x + 16, (int)(r.y + r.height - 28), 10,
                     UI_WARN);
        if (max_scroll > 0)
            DrawText(TextFormat("%d-%d of %d (wheel)", a->load_scroll + 1, a->load_scroll + visible, n_rows),
                     (int)(r.x + r.width - 120), (int)r.y + 14, 10, UI_TEXT_DIM);
        for (int k = 0; k < visible; ++k) {
            const LoadRow* row = &rows[a->load_scroll + k];
            const Rectangle rr = {r.x + 12, r.y + 36 + k * 22.0f, r.width - 24, 20};
            if (row->file < 0 && row->builtin < 0) { // a section header
                DrawText(row->header, (int)rr.x + 2, (int)rr.y + 7, 10, UI_FERN);
                continue;
            }
            const bool over = CheckCollisionPointRec(GetMousePosition(), rr);
            const bool builtin = row->builtin >= 0;
            DrawRectangleRec(rr, over      ? (Color){48, 52, 70, 255}
                                 : builtin ? (Color){30, 34, 44, 255}
                                           : (Color){24, 27, 25, 255});
            const char* text = builtin ? fw_patch_builtin_name(row->builtin) : a->files[row->file].name;
            DrawText(text, (int)rr.x + 16, (int)rr.y + 5, 10, builtin ? UI_TEXT_DIM : UI_TEXT);
            if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                a->modal = MODAL_NONE;
                if (builtin) {
                    load_builtin(a, row->builtin);
                } else {
                    char path[FW_PATCH_LIST_PATH];
                    snprintf(path, sizeof path, "%s", a->files[row->file].path);
                    load_patch(a, path);
                }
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
    if ((ui_button_small(ok, "SAVE", (Color){48, 52, 76, 255}, UI_TEXT) || IsKeyPressed(KEY_ENTER)) && a->save_name[0]) {
        char path[600];
        fw_patch_save_as_target(a->patch_dir, a->save_name, path, sizeof path);
        a->modal = MODAL_NONE;
        save_patch(a, path);
    }
}

// The debug list (F12): modules in execution order, every cable, feedback marked.
static void draw_graph_debug(App* a) {
    FwGraph* g = &g_engine.graph;
    if (!a->debug_plan || a->debug_version != g->version) {
        fw_plan_free(a->debug_plan);
        a->debug_plan = fw_graph_compile(g);
        a->debug_version = g->version;
    }
    const FwPlan* p = a->debug_plan;
    if (!p) return;
    const Rectangle area = rack_area(a);
    const Rectangle r = {area.x + 16, area.y + 12, 1000, area.height - 24};
    DrawRectangleRec(r, Fade((Color){14, 16, 15, 255}, 0.95f));
    DrawRectangleLinesEx(r, 1.0f, UI_PANEL_EDGE);
    const int sub = atomic_load(&g_engine.sub_block);
    DrawText(TextFormat("PATCH GRAPH (F12)   %d modules, %d cables (%d feedback: %d samples late)   sub-block %d   plan #%llu",
                        p->n, g->n_cables, p->n_fb, sub, sub, (unsigned long long)g->seq),
             (int)r.x + 12, (int)r.y + 10, 10, UI_TEXT);
    DrawText("ORDER  ID  TYPE        LABEL           SLOT", (int)r.x + 12, (int)r.y + 32, 10, UI_TEXT_DIM);
    const int max_lines = (int)((r.height - 58) / 13);
    for (int k = 0; k < p->n && k < max_lines; ++k) {
        const FwNode* n = p->entry[k].node;
        DrawText(TextFormat("%5d %3d  %-10s  %-14.14s  %d,%d%s", k + 1, n->id, n->type->name, n->label, (int)n->x, (int)n->y,
                            n->state == FW_NODE_LIVE ? "" : "  (removing)"),
                 (int)r.x + 12, (int)r.y + 48 + k * 13, 10, n->state == FW_NODE_LIVE ? UI_TEXT : UI_TEXT_DIM);
    }
    DrawText("CABLES  (from > to)", (int)r.x + 340, (int)r.y + 32, 10, UI_TEXT_DIM);
    int row = 0;
    for (int k = 0; k < p->n; ++k) {
        const FwNode* d = p->entry[k].node;
        for (int i = 0; i < d->m->cls->n_in; ++i) {
            const FwCable* c = fw_graph_cable_into(g, d->id, i);
            const FwNode* s = c ? fw_graph_node(g, c->src_id) : NULL;
            if (!s) continue;
            const int col = row / max_lines, line = row % max_lines;
            if (col < 2)
                DrawText(TextFormat("%s.%s > %s.%s%s", s->label, s->m->cls->outputs[c->src_port].name, d->label,
                                    d->m->cls->inputs[i].name, p->entry[k].bind[i].fb ? "  [feedback]" : ""),
                         (int)r.x + 340 + col * 330, (int)r.y + 48 + line * 13, 10,
                         p->entry[k].bind[i].fb ? UI_WARN : UI_TEXT);
            ++row;
        }
    }
}

// ---------------------------------------------------------------- piano strip

static bool is_black(int note) {
    const int k = note % 12;
    return k == 1 || k == 3 || k == 6 || k == 8 || k == 10;
}

static void draw_piano(App* a, float x0, float y0, float ww, bool blocked) {
    const float wh = PIANO_H - 14, bw = ww * 0.6f, bh = 54;
    const FwTuning* tun = fw_tuning_global_ui(); // (the keys play it: their degrees on the keys)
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
    if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && !blocked && a->rack.mode == RACK_IDLE) {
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
            const int deg = tun->degree[KB_BASE_NOTE + n];
            if (!tun->standard && deg < 0) { // a key the tuning leaves unmapped: plays nothing
                DrawRectangleRounded(rects[n], 0.08f, 4, Fade((Color){10, 11, 10, 255}, 0.6f));
                ui_text_centered("x", rects[n].x + rects[n].width / 2, rects[n].y + 6, 10, UI_TEXT_DIM);
            }
            if (ww >= 30 || !is_black(n))
                ui_text_centered(k_note_key_names[n], rects[n].x + rects[n].width / 2, rects[n].y + rects[n].height - 18, 10,
                                 label);
            if (!tun->standard) { // the scale's notes: each key's degree, degree 0 marked
                if (deg < 0) continue;
                const Color dc = deg == 0 ? (Color){183, 156, 224, 255} : is_black(n) ? UI_TEXT_DIM : (Color){120, 126, 116, 255};
                if (ww >= 30 || !is_black(n) || deg == 0)
                    ui_text_centered(TextFormat("%d", deg), rects[n].x + rects[n].width / 2, rects[n].y + rects[n].height - 32,
                                     10, dc);
                continue;
            }
            if (n % 12 == 0) {
                char name[16];
                snprintf(name, sizeof name, "C%d", 3 + n / 12 + octave);
                ui_text_centered(name, rects[n].x + rects[n].width / 2, rects[n].y + rects[n].height - 32, 10,
                                 (Color){120, 126, 116, 255});
            }
        }
    }
}

static void draw_piano_strip(App* a, bool blocked) {
    const RkBottom b = bottom_layout(a);
    if (!b.piano) return;
    const float y = scr_h() - PIANO_H;
    DrawRectangle(0, (int)y, (int)scr_w(), PIANO_H, (Color){22, 25, 23, 255});
    DrawRectangle(0, (int)y, (int)scr_w(), 1, UI_PANEL_EDGE);
    draw_piano(a, 16, y + 7, b.key_w, blocked);
    if (!b.help) return;
    const char* const* lines = b.help == 2 ? k_help_full : k_help_brief;
    const int tx = (int)b.help_x, ty = (int)y + 10;
    DrawText("PLAY", tx, ty, 10, UI_TEXT);
    DrawText(lines[0], tx, ty + 15, 10, UI_TEXT_DIM);
    DrawText("RACK", tx, ty + 36, 10, UI_TEXT);
    DrawText(lines[1], tx, ty + 51, 10, UI_TEXT_DIM);
    DrawText(lines[2], tx, ty + 65, 10, UI_TEXT_DIM);
    DrawText(lines[3], tx, ty + 79, 10, UI_TEXT_DIM);
}

// ---------------------------------------------------------------- top bar

// Items left to right. At narrow widths the least important take a shorter
// form, then move into a "..." menu (rack/window.h). Each draws itself at
// (x, y): y is the top of a TOP_H-high row (the bar, or a row of the menu).
enum { BI_LOGO, BI_FILE, BI_SAVEAS, BI_REC, BI_CPU, BI_QUAL, BI_LAT, BI_MIDI, BI_PLAY, BI_TUNING, BI_KEYS, BI_CABLES,
       BI_ZOOM, BI_THEME, BI_ONTOP, BI_NAME, BI_COUNT };
#define MORE_W 30.0f

// Once a frame, before the bar is laid out.
static void update_bar_name(App* a) {
    a->bar_modified = patch_hash() != a->saved_hash;
    snprintf(a->bar_name, sizeof a->bar_name, "%s%s", GetFileName(a->patch_path), a->bar_modified ? "  (modified)" : "");
}

static void bar_items(App* a, RkBarItem* it) {
    it[BI_LOGO] = (RkBarItem){160, 56, 90};
    it[BI_FILE] = (RkBarItem){120, 0, RK_BAR_KEEP};
    it[BI_SAVEAS] = (RkBarItem){74, 0, 40};
    it[BI_REC] = (RkBarItem){134, 68, RK_BAR_KEEP};
    it[BI_CPU] = (RkBarItem){120, 76, 60};
    it[BI_QUAL] = (RkBarItem){54, 0, 50};
    it[BI_LAT] = (RkBarItem){102, 52, 10};
    it[BI_MIDI] = (RkBarItem){184, 124, 70};
    it[BI_PLAY] = (RkBarItem){150, 124, RK_BAR_KEEP};
    it[BI_TUNING] = (RkBarItem){156, 104, 65};
    it[BI_KEYS] = (RkBarItem){60, 0, 30};
    it[BI_CABLES] = (RkBarItem){134, 108, 20};
    it[BI_ZOOM] = (RkBarItem){168, 130, 55};
    it[BI_THEME] = (RkBarItem){62, 0, 12};
    it[BI_ONTOP] = (RkBarItem){62, 0, 15};
    const float nw = (float)MeasureText(a->bar_name, 10) + 12;
    it[BI_NAME] = (RkBarItem){nw, nw > 92 ? 92 : 0, 5};
}

// How many top-bar items are in the "..." menu now (smoke run).
static int bar_hidden(App* a) {
    RkBarItem it[BI_COUNT];
    RkBarSlot slot[BI_COUNT];
    bar_items(a, it);
    float more_x;
    return rk_bar_layout(it, BI_COUNT, 0, scr_w() - 8, MORE_W + 8, slot, &more_x);
}

// The rack's look (milestone 10): ANALOG or FLAT, saved in the settings.
static void set_theme(App* a, RkTheme t) {
    a->rack.theme = t;
    if (a->persist) rk_theme_save(a->midi.path, t);
}

// Every panel's labels and choice names at 100%, both themes (smoke,
// FERNWIRE_LABEL_CHECK): prints the overlaps, returns how many.
static int label_check(void) {
    static char rep[16384];
    int total = 0;
    for (int flat = 0; flat < 2; ++flat) {
        const int n = an_check_labels(flat, rep, sizeof rep);
        printf("smoke: label check %s at 100%%: %d overlaps in %d panel types%s\n", flat ? "FLAT" : "ANALOG", n, fw_registry_count(),
               n ? ":" : "");
        if (n) fputs(rep, stdout);
        total += n;
    }
    return total;
}

static void set_on_top(App* a, bool on) {
    a->on_top = on;
    if (on) SetWindowState(FLAG_WINDOW_TOPMOST);
    else ClearWindowState(FLAG_WINDOW_TOPMOST);
    if (a->persist) fw_settings_set(a->midi.path, "on_top", on ? "1" : "0");
}

static void bar_item(App* a, int id, float x, float y, bool brief) {
    const Color fill = {44, 48, 46, 255}, on = {52, 66, 52, 255};
    const float by = y + 9, bh = 26;
    const int ty = (int)y + 17; // 10 px text, centred on the buttons
    switch (id) {
    case BI_LOGO:
        DrawText(brief ? "FW" : "FERNWIRE", (int)x + 14, (int)y + 10, 24, UI_FERN);
        break;
    case BI_FILE:
        if (ui_button_small((Rectangle){x, by, 54, bh}, "LOAD", fill, UI_TEXT)) open_load(a);
        if (ui_button_small((Rectangle){x + 60, by, 54, bh}, "SAVE", fill, a->persist ? UI_TEXT : UI_TEXT_DIM))
            save_current(a);
        break;
    case BI_SAVEAS:
        if (ui_button_small((Rectangle){x, by, 66, bh}, "SAVE AS", fill, a->persist ? UI_TEXT : UI_TEXT_DIM)) {
            a->more_open = false;
            open_save_as(a);
        }
        break;
    case BI_REC: {
        FwRecorder* rec = &g_engine.rec;
        const bool recording = fw_recorder_is_recording(rec);
        const double sec = fw_recorder_seconds(rec);
        const char* label = recording ? (brief ? TextFormat("%02d:%04.1f", (int)(sec / 60), fmod(sec, 60.0)) : "STOP") : "REC";
        if (ui_button_small((Rectangle){x, by, 60, bh}, label, recording ? (Color){90, 30, 28, 255} : fill,
                            recording ? UI_TEXT : UI_REC))
            toggle_record(a);
        if (brief) break;
        const float ix = x + 68;
        if (recording) {
            const bool blink = fmod(GetTime(), 1.0) < 0.6;
            DrawCircle((int)ix + 6, (int)y + 22, 6, blink ? UI_REC : Fade(UI_REC, 0.25f));
            DrawText(TextFormat("%02d:%04.1f", (int)(sec / 60), fmod(sec, 60.0)), (int)ix + 18, (int)y + 17, 10, UI_REC);
            if (fw_recorder_dropped(rec) > 0) DrawText("drops!", (int)ix + 18, (int)y + 29, 10, UI_WARN);
        } else {
            DrawCircle((int)ix + 6, (int)y + 22, 6, (Color){60, 40, 38, 255});
        }
        break;
    }
    case BI_CPU: { // the audio thread's render time / period time
        const float avg = a->cpu_avg;
        const float bx = brief ? x : x + 28, bw = brief ? 40 : 60;
        if (!brief) DrawText("CPU", (int)x, (int)y + 16, 10, UI_TEXT_DIM);
        const Rectangle bar = {bx, y + 15, bw, 12};
        DrawRectangleRec(bar, (Color){12, 14, 13, 255});
        const Color cc = avg > 0.8f ? UI_REC : avg > 0.5f ? UI_WARN : UI_FERN;
        DrawRectangle((int)bar.x, (int)bar.y, (int)(bar.width * fminf(avg, 1.0f)), (int)bar.height, cc);
        DrawRectangle((int)(bar.x + bar.width * fminf(a->cpu_peak, 1.0f)) - 1, (int)bar.y, 2, (int)bar.height, UI_TEXT);
        DrawText(TextFormat("%2.0f%%", avg * 100.0f), (int)(bar.x + bar.width + 6), (int)y + 16, 10, UI_TEXT);
        break;
    }
    case BI_QUAL: { // ECO (2x oversampling) / HIGH (4x), this computer's setting
        const bool high = fw_quality() == FW_QUALITY_HIGH;
        if (ui_button_small((Rectangle){x, by, 46, bh}, high ? "HIGH" : "ECO", high ? on : fill, high ? UI_FERN : UI_TEXT)) {
            fw_quality_set(high ? FW_QUALITY_ECO : FW_QUALITY_HIGH);
            midi_ui_save_settings(&a->midi);
            snprintf(a->status, sizeof a->status, "%s",
                     fw_quality() == FW_QUALITY_HIGH
                         ? "Quality HIGH: 4x oversampling, the VCO's wider anti-aliasing (more CPU)"
                         : "Quality ECO: 2x oversampling, the VCO's light anti-aliasing (less CPU)");
        }
        break;
    }
    case BI_LAT: { // the device buffer (and MIDI is played one period later)
        const int period = fw_audio_period_frames();
        if (!period) DrawText("no audio", (int)x, (int)y + 16, 10, UI_REC);
        else if (brief) DrawText(TextFormat("%.1f ms", fw_audio_latency_ms()), (int)x, (int)y + 16, 10, UI_TEXT_DIM);
        else
            DrawText(TextFormat("latency %.1f ms\n%d-frame period", fw_audio_latency_ms(), period), (int)x, (int)y + 11, 10,
                     UI_TEXT_DIM);
        break;
    }
    case BI_MIDI:
        midi_ui_picker_button(&a->midi, (Rectangle){x, by, brief ? 116 : 176, bh});
        break;
    case BI_PLAY: { // the instrument the keyboard and MIDI notes play (right-click < or > to MIDI-learn them)
        const FwModuleClass* play = fw_midi_router_play(&g_engine.router);
        const FwModuleType* pt = fw_instrument_at(fw_instrument_index(play));
        const bool present = pt && fw_graph_find_type(&g_engine.graph, pt->name) != NULL;
        const float px = brief ? x : x + 30;
        if (!brief) DrawText("PLAY", (int)x, ty, 10, UI_TEXT_DIM);
        play_button(a, (Rectangle){px, by, 20, bh}, "<", FW_LEARN_PLAY_PREV);
        const Rectangle box = {px + 22, by, 70, bh};
        DrawRectangleRec(box, (Color){14, 16, 15, 255});
        const char* name = play && play->instrument ? play->instrument : "?";
        DrawText(name, (int)(box.x + box.width / 2 - MeasureText(name, 10) / 2.0f), ty, 10, present ? UI_FERN : UI_WARN);
        play_button(a, (Rectangle){px + 94, by, 20, bh}, ">", FW_LEARN_PLAY_NEXT);
        break;
    }
    case BI_TUNING: { // the global tuning: its name; click for the TUNING menu
        const FwTuningSpec* ts = fw_tuning_global_spec();
        const float bx = brief ? x : x + 52;
        if (!brief) DrawText("TUNING", (int)x, ty, 10, UI_TEXT_DIM);
        char name[80];
        snprintf(name, sizeof name, "%s%s%s", ts->scale.name, ts->a_hz != 440.0f ? TextFormat(" %.4g", ts->a_hz) : "",
                 ts->adaptive ? " JI" : "");
        for (size_t n = strlen(name); n > 3 && MeasureText(name, 10) > 96 - 12; --n)
            name[n - 4] = '.', name[n - 3] = '.', name[n - 2] = '.', name[n - 1] = '\0';
        const Rectangle box = {bx, by, 96, bh};
        const bool standard = fw_tuning_global_ui()->standard && !ts->adaptive;
        if (ui_button_small(box, name, a->tuning_open ? on : fill, standard ? UI_TEXT : (Color){183, 156, 224, 255})) {
            a->tuning_open = !a->tuning_open;
            a->more_open = false;
            a->tuning_scroll = -1; // (scroll to the current tuning)
        }
        a->tuning_button = box;
        break;
    }
    case BI_KEYS:
        if (ui_button_small((Rectangle){x, by, 52, bh}, "KEYS", a->show_piano ? on : fill, a->show_piano ? UI_FERN : UI_TEXT_DIM))
            a->show_piano = !a->show_piano;
        break;
    case BI_CABLES: {
        const float w = brief ? 52 : 78; // the label's room
        if (ui_button_small((Rectangle){x, by, 22, bh}, "-", fill, UI_TEXT))
            a->rack.cable_opacity = fmaxf(0.2f, a->rack.cable_opacity - 0.1f);
        DrawText(TextFormat(brief ? "CAB %3.0f%%" : "CABLES %3.0f%%", a->rack.cable_opacity * 100.0f), (int)x + 28, ty, 10,
                 UI_TEXT_DIM);
        if (ui_button_small((Rectangle){x + 28 + w, by, 22, bh}, "+", fill, UI_TEXT))
            a->rack.cable_opacity = fminf(1.0f, a->rack.cable_opacity + 0.1f);
        break;
    }
    case BI_ZOOM: { // - 100% + FIT (the same as Ctrl -, Ctrl +, Ctrl 0; Ctrl+wheel zooms at the mouse)
        const float w = brief ? 34 : 72;
        if (ui_button_small((Rectangle){x, by, 22, bh}, "-", fill, UI_TEXT)) rack_ui_zoom_step(&a->rack, -1);
        DrawText(TextFormat(brief ? "%3.0f%%" : "ZOOM %3.0f%%", a->rack.view.zoom * 100.0f), (int)x + 28, ty, 10, UI_TEXT_DIM);
        if (ui_button_small((Rectangle){x + 28 + w, by, 22, bh}, "+", fill, UI_TEXT)) rack_ui_zoom_step(&a->rack, +1);
        if (ui_button_small((Rectangle){x + 54 + w, by, 34, bh}, "FIT", fill, UI_TEXT)) rack_ui_fit(&a->rack);
        break;
    }
    case BI_THEME: // ANALOG / FLAT: one click to the other look, saved in the settings
        if (ui_button_small((Rectangle){x, by, 54, bh}, rk_theme_name(a->rack.theme), fill,
                            a->rack.theme == RK_THEME_ANALOG ? UI_WARN : UI_TEXT_DIM))
            set_theme(a, rk_theme_next(a->rack.theme));
        break;
    case BI_ONTOP: // always on top (over a DAW): saved with the window
        if (ui_button_small((Rectangle){x, by, 54, bh}, "ON TOP", a->on_top ? on : fill, a->on_top ? UI_FERN : UI_TEXT_DIM))
            set_on_top(a, !a->on_top);
        break;
    case BI_NAME: {
        char buf[600];
        snprintf(buf, sizeof buf, "%s", a->bar_name);
        if (brief) { // cut to fit, "..." at the end
            const int room = 92 - 12;
            for (size_t n = strlen(buf); n > 3 && MeasureText(buf, 10) > room; --n) {
                buf[n - 4] = '.', buf[n - 3] = '.', buf[n - 2] = '.', buf[n - 1] = '\0';
            }
        }
        DrawText(buf, (int)x, ty, 10, a->bar_modified ? UI_WARN : UI_TEXT_DIM);
        break;
    }
    }
}

static void draw_top_bar(App* a, bool others_open) {
    // CPU bookkeeping every frame (the CPU item may be in the menu).
    float avg, peak;
    fw_audio_load(&avg, &peak);
    a->cpu_avg = avg;
    const double now = GetTime();
    if (peak >= a->cpu_peak || now > a->cpu_peak_until) {
        a->cpu_peak = peak;
        a->cpu_peak_until = now + 1.0;
    }

    DrawRectangle(0, 0, (int)scr_w(), TOP_H, (Color){24, 27, 25, 255});
    update_bar_name(a);
    RkBarItem it[BI_COUNT];
    RkBarSlot slot[BI_COUNT];
    bar_items(a, it);
    float more_x = 0;
    const int hidden = rk_bar_layout(it, BI_COUNT, 0, scr_w() - 8, MORE_W + 8, slot, &more_x);
    for (int i = 0; i < BI_COUNT; ++i) {
        if (!slot[i].show) continue;
        // (the logo item's 14 px margin is inside it; the first button sits where it always did)
        bar_item(a, i, slot[i].x, 0, slot[i].brief);
    }
    a->more_button = (Rectangle){0, 0, 0, 0};
    if (!hidden) {
        a->more_open = false;
        return;
    }
    a->more_button = (Rectangle){more_x, 9, MORE_W, 26};
    const bool was = ui_blocked();
    ui_set_blocked(others_open); // (the menu's own button works while the menu is open)
    if (ui_button_small(a->more_button, "...", a->more_open ? (Color){52, 66, 52, 255} : (Color){44, 48, 46, 255}, UI_TEXT))
        a->more_open = !a->more_open;
    ui_set_blocked(was);
}

// The "..." menu: the items that didn't fit, one per row, in full.
static void draw_more_menu(App* a, bool others_open) {
    if (!a->more_open || others_open) return;
    RkBarItem it[BI_COUNT];
    RkBarSlot slot[BI_COUNT];
    bar_items(a, it);
    float more_x;
    rk_bar_layout(it, BI_COUNT, 0, scr_w() - 8, MORE_W + 8, slot, &more_x);
    float w = 0;
    int n = 0;
    for (int i = 0; i < BI_COUNT; ++i)
        if (!slot[i].show) w = fmaxf(w, it[i].full), ++n;
    const float row = 38;
    Rectangle m = {fminf(a->more_button.x + MORE_W - (w + 24), scr_w() - (w + 24) - 4), TOP_H, w + 24, row * n + 8};
    if (m.x < 4) m.x = 4;
    a->more_rect = m;
    ui_set_blocked(false);
    DrawRectangleRec(m, (Color){28, 31, 29, 255});
    DrawRectangleLinesEx(m, 1, UI_PANEL_EDGE);
    float y = m.y + 4;
    for (int i = 0; i < BI_COUNT; ++i) {
        if (slot[i].show) continue;
        bar_item(a, i, m.x + 12, y - 4, false);
        y += row;
    }
    // A click outside closes it (the rack ignored it: the menu was open).
    const Vector2 mp = GetMousePosition();
    if ((IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !CheckCollisionPointRec(mp, m) &&
         !CheckCollisionPointRec(mp, a->more_button)) ||
        IsKeyPressed(KEY_ESCAPE))
        a->more_open = false;
}

// ---------------------------------------------------------------- TUNING menu

static void set_tuning(App* a, const FwTuningSpec* s, const char* what) {
    fw_tuning_set_global(s);
    snprintf(a->status, sizeof a->status, "Tuning: %s%s  (saved with the patch)", what,
             fw_tuning_global_ui()->standard && !s->adaptive ? " (the standard: 12-TET, A = 440)" : "");
}

// The global tuning: the scale (12-TET, then scales/*.scl), concert A, the
// root, the key mapping (scales/*.kbm), adaptive JI.
static void draw_tuning_menu(App* a, bool others_open) {
    if (!a->tuning_open || others_open) return;
    int nt, nk;
    const FwScale* tl = rack_ui_tunings(&a->rack, &nt);
    const FwKbm* kl = rack_ui_kbms(&a->rack, &nk);
    FwTuningSpec s = *fw_tuning_global_spec();
    const float w = 330, row = 20;
    const int visible = (int)fmaxf(4.0f, fminf((float)nt, (scr_h() - TOP_H - 200) / row));
    const float h = 34 + visible * row + 8 + 4 * 32 + 8;
    Rectangle m = {fminf(a->tuning_button.x, scr_w() - w - 4), TOP_H, w, h};
    if (m.x < 4) m.x = 4;
    a->tuning_rect = m;
    ui_set_blocked(false);
    DrawRectangleRec(m, (Color){28, 31, 29, 255});
    DrawRectangleLinesEx(m, 1, UI_PANEL_EDGE);
    DrawText("TUNING   (saved with the patch)", (int)m.x + 10,
             (int)m.y + 8, 10, UI_TEXT_DIM);
    // The list.
    int cur = -1;
    for (int i = 0; i < nt; ++i)
        if (strcmp(tl[i].name, s.scale.name) == 0) cur = i;
    const int max_scroll = nt > visible ? nt - visible : 0;
    if (a->tuning_scroll < 0) a->tuning_scroll = cur < 0 ? 0 : cur - visible / 2;
    const Rectangle list = {m.x + 6, m.y + 26, w - 12, visible * row};
    if (CheckCollisionPointRec(GetMousePosition(), list)) a->tuning_scroll -= (int)GetMouseWheelMove();
    a->tuning_scroll = a->tuning_scroll < 0 ? 0 : a->tuning_scroll > max_scroll ? max_scroll : a->tuning_scroll;
    DrawRectangleRec(list, (Color){14, 16, 15, 255});
    for (int k = 0; k < visible && a->tuning_scroll + k < nt; ++k) {
        const int i = a->tuning_scroll + k;
        const Rectangle r = {list.x, list.y + k * row, list.width, row};
        const bool hot = CheckCollisionPointRec(GetMousePosition(), r);
        if (i == cur) DrawRectangleRec(r, (Color){52, 66, 52, 255});
        else if (hot) DrawRectangleRec(r, (Color){36, 40, 38, 255});
        DrawText(TextFormat("%s   (%d notes%s)", tl[i].name, tl[i].n,
                            tl[i].period != 1200.0f ? TextFormat(", period %.1f ct", tl[i].period) : ""),
                 (int)r.x + 8, (int)r.y + 5, 10, i == cur ? UI_FERN : UI_TEXT);
        if (hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && i != cur) {
            s.scale = tl[i];
            set_tuning(a, &s, tl[i].name);
        }
    }
    if (max_scroll) DrawText(TextFormat("%d-%d of %d (wheel)", a->tuning_scroll + 1, a->tuning_scroll + visible, nt),
                             (int)(list.x + list.width - 110), (int)m.y + 8, 10, UI_TEXT_DIM);
    // The settings.
    const Color fill = {44, 48, 46, 255}, on = {52, 66, 52, 255};
    float y = list.y + list.height + 8;
    const int lx = (int)m.x + 12, cx = (int)m.x + 110;
    const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    DrawText("A4 =", lx, (int)y + 8, 10, UI_TEXT_DIM);
    const float step = shift ? 0.1f : 1.0f;
    if (ui_button_small((Rectangle){(float)cx, y, 24, 24}, "-", fill, UI_TEXT) && s.a_hz - step >= FW_TUNING_A_MIN - 1e-3f) {
        s.a_hz = roundf((s.a_hz - step) * 10.0f) / 10.0f;
        set_tuning(a, &s, TextFormat("A = %.1f Hz", s.a_hz));
    }
    DrawText(TextFormat("%.1f Hz", s.a_hz), cx + 32, (int)y + 8, 10, s.a_hz == 440.0f ? UI_TEXT : (Color){183, 156, 224, 255});
    if (ui_button_small((Rectangle){(float)cx + 100, y, 24, 24}, "+", fill, UI_TEXT) && s.a_hz + step <= FW_TUNING_A_MAX + 1e-3f) {
        s.a_hz = roundf((s.a_hz + step) * 10.0f) / 10.0f;
        set_tuning(a, &s, TextFormat("A = %.1f Hz", s.a_hz));
    }
    if (ui_button_small((Rectangle){(float)cx + 130, y, 40, 24}, "432", fill, UI_TEXT_DIM)) {
        s.a_hz = 432.0f;
        set_tuning(a, &s, "A = 432 Hz");
    }
    if (ui_button_small((Rectangle){(float)cx + 176, y, 40, 24}, "440", fill, UI_TEXT_DIM)) {
        s.a_hz = 440.0f;
        set_tuning(a, &s, "A = 440 Hz");
    }
    DrawText("(Shift: 0.1)", cx + 222, (int)y + 8, 10, UI_TEXT_DIM);
    y += 32;
    static const char* const k_pc[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    DrawText("ROOT", lx, (int)y + 8, 10, UI_TEXT_DIM);
    if (ui_button_small((Rectangle){(float)cx, y, 24, 24}, "<", fill, UI_TEXT)) {
        s.root = (s.root + 11) % 12;
        set_tuning(a, &s, TextFormat("root %s", k_pc[s.root]));
    }
    DrawText(k_pc[s.root % 12], cx + 44, (int)y + 8, 10, UI_TEXT);
    if (ui_button_small((Rectangle){(float)cx + 100, y, 24, 24}, ">", fill, UI_TEXT)) {
        s.root = (s.root + 1) % 12;
        set_tuning(a, &s, TextFormat("root %s", k_pc[s.root]));
    }
    DrawText("(the key of degree 0)", cx + 132, (int)y + 8, 10, UI_TEXT_DIM);
    y += 32;
    DrawText("KEY MAPPING", lx, (int)y + 8, 10, UI_TEXT_DIM);
    int kc = 0;
    for (int i = 1; s.has_kbm && i < nk; ++i)
        if (strcmp(kl[i].name, s.kbm.name) == 0) kc = i;
    int kn = kc;
    if (ui_button_small((Rectangle){(float)cx, y, 24, 24}, "<", fill, UI_TEXT)) kn = (kc + nk - 1) % nk;
    DrawText(s.has_kbm ? s.kbm.name : "none (every key the next note)", cx + 32, (int)y + 8, 10, UI_TEXT);
    if (ui_button_small((Rectangle){m.x + w - 36, y, 24, 24}, ">", fill, UI_TEXT)) kn = (kc + 1) % nk;
    if (kn != kc) {
        s.has_kbm = kn > 0;
        if (kn > 0) s.kbm = kl[kn];
        set_tuning(a, &s, kn > 0 ? TextFormat("key mapping %s", kl[kn].name) : "no key mapping");
    }
    y += 32;
    if (ui_button_small((Rectangle){(float)lx, y, 120, 24}, "ADAPTIVE JI", s.adaptive ? on : fill,
                        s.adaptive ? UI_FERN : UI_TEXT_DIM)) {
        s.adaptive = !s.adaptive;
        set_tuning(a, &s, s.adaptive ? "adaptive just intonation on" : "adaptive just intonation off");
    }
    DrawText("held chords glide to pure intervals", lx + 130, (int)y + 8, 10, UI_TEXT_DIM);
    // A click outside closes it.
    const Vector2 mp = GetMousePosition();
    if ((IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !CheckCollisionPointRec(mp, m) &&
         !CheckCollisionPointRec(mp, a->tuning_button)) ||
        IsKeyPressed(KEY_ESCAPE))
        a->tuning_open = false;
}

static void draw_status_line(App* a) {
    DrawRectangle(0, TOP_H, (int)scr_w(), STATUS_H, (Color){20, 23, 21, 255});
    const char* learn = midi_ui_learn_status(&a->midi);
    const RackUi* r = &a->rack;
    const char* text = a->status;
    Color col = UI_TEXT_DIM;
    if (learn) {
        text = learn;
        col = UI_WARN;
    } else if (r->hover_text[0]) {
        text = r->hover_text;
        col = UI_TEXT;
    } else if (GetTime() - r->status_time < 4.0 && r->status[0]) {
        text = r->status;
        col = UI_TEXT;
    }
    // The audio device on the right; the message left of it, cut off where
    // they would meet (a narrow window).
    // (Cut by hand, not with a scissor: that would flush the draw batch.)
    const char* dev = fw_audio_description();
    const int dw = MeasureText(dev, 10), dx = (int)scr_w() - 12 - dw;
    const bool dev_fits = dx > 12 + 200;
    const int room = (dev_fits ? dx - 16 : (int)scr_w() - 12) - 12;
    if (MeasureText(text, 10) > room) {
        static char cut[sizeof a->status + 8];
        snprintf(cut, sizeof cut, "%s", text);
        for (size_t n = strlen(cut); n > 3 && MeasureText(cut, 10) > room; n -= n > 40 ? 8 : 1)
            cut[n - 3] = '.', cut[n - 2] = '.', cut[n - 1] = '.', cut[n] = '\0';
        text = cut;
    }
    DrawText(text, 12, TOP_H + 4, 10, col);
    if (dev_fits) DrawText(dev, dx, TOP_H + 4, 10, a->audio_ok ? UI_TEXT_DIM : UI_REC);
}

// ---------------------------------------------------------------- benchmark patches

// A patch of n modules for the frame-time report: the default patch plus
// voices (VCO -> VCF -> VCA with an ADSR, all played by the keyboard) and a
// mixer per four voices; below 13, the default patch minus some modules.
static void build_bench_patch(int n) {
    FwGraph* g = &g_engine.graph;
    fw_patch_load_default(&g_engine);
    const int drop[] = {3, 9, 10, 5, 12, 6, 4, 2};
    for (int i = 0; i < 8 && 13 - i > n; ++i) fw_graph_remove(g, drop[i]);
    int count = n < 13 ? n : 13, voice = 0, mixer = 0;
    while (count < n) {
        if (voice % 4 == 0) {
            mixer = fw_graph_add(g, "MIXER", "VOICES", 0, 0, 0, 0);
            if (++count >= n) break;
        }
        if (n - count < 4) { // pad with noise sources
            const int nz = fw_graph_add(g, "NOISE", NULL, 0, 0, 0, 0);
            fw_graph_connect_named(g, nz, "white", mixer, "in4");
            ++count;
            continue;
        }
        const int vco = fw_graph_add(g, "VCO", NULL, 0, 0, 0, 0);
        const int vcf = fw_graph_add(g, "VCF", NULL, 0, 0, 0, 0);
        const int env = fw_graph_add(g, "ADSR", NULL, 0, 0, 0, 0);
        const int vca = fw_graph_add(g, "VCA", NULL, 0, 0, 0, 0);
        fw_graph_connect_named(g, 1, "pitch", vco, "pitch");
        fw_graph_connect_named(g, vco, "saw", vcf, "in");
        fw_graph_connect_named(g, 1, "gate", env, "gate");
        fw_graph_connect_named(g, env, "env", vcf, "cv");
        fw_graph_connect_named(g, env, "env", vca, "cv");
        fw_graph_connect_named(g, vcf, "lp", vca, "in");
        fw_graph_connect(g, vca, 0, mixer, voice % 4);
        ++voice;
        count += 4;
    }
    rk_layout_pack(g, 100);
}

static int cmp_double(const void* x, const void* y) {
    const double a = *(const double*)x, b = *(const double*)y;
    return a < b ? -1 : a > b;
}

// ---------------------------------------------------------------- main

// ---------------------------------------------------------------- window

// Open where it was last time: size, position, maximized, on top (the
// settings file). A position no monitor shows any more (one unplugged)
// falls back to centred.
static void window_restore(App* a) {
    RkMonitor mon[8];
    int n = GetMonitorCount();
    n = n > 8 ? 8 : n;
    for (int i = 0; i < n; ++i) {
        const Vector2 p = GetMonitorPosition(i);
        mon[i] = (RkMonitor){(int)p.x, (int)p.y, GetMonitorWidth(i), GetMonitorHeight(i)};
    }
    RkWinGeom saved = {0, 0, 0, 0, 0};
    char buf[64];
    const bool have = a->persist && fw_settings_get(a->midi.path, "window", buf, sizeof buf) == 0 &&
                      rk_win_parse(buf, &saved) == 0;
    const RkWinGeom g = rk_win_place(have ? &saved : NULL, mon, n, GetCurrentMonitor(), WIN_W, WIN_H);
    SetWindowSize(g.w, g.h);
    SetWindowPosition(g.x, g.y); // (no saved one: centred on this monitor)
    ClearWindowState(FLAG_WINDOW_HIDDEN);
    if (have && saved.maximized) MaximizeWindow();
    if (a->persist && fw_settings_get(a->midi.path, "on_top", buf, sizeof buf) == 0 && atoi(buf)) {
        a->on_top = true;
        SetWindowState(FLAG_WINDOW_TOPMOST);
    }
    a->win_normal = g;
    a->win_normal.maximized = 0;
    rk_win_format(&g, a->win_saved, sizeof a->win_saved);
    a->last_w = GetScreenWidth(), a->last_h = GetScreenHeight();
    rack_ui_set_area(&a->rack, rack_area(a));
    rack_ui_fit(&a->rack);
}

// Write the geometry once it has settled for a second (or now, at exit).
static void window_save(App* a, bool now) {
    if (!a->persist) return;
    RkWinGeom g = a->win_normal;
    g.maximized = IsWindowMaximized();
    char buf[64];
    rk_win_format(&g, buf, sizeof buf);
    if (strcmp(buf, a->win_saved) == 0) return;
    if (!now && GetTime() - a->win_changed_at < 1.0) return;
    if (fw_settings_set(a->midi.path, "window", buf) == 0) snprintf(a->win_saved, sizeof a->win_saved, "%s", buf);
}

// Every frame: follow the window's size and position.
static void window_frame(App* a) {
    const int w = GetScreenWidth(), h = GetScreenHeight();
    if (!IsWindowMaximized() && !IsWindowMinimized() && w > 0 && h > 0) {
        const Vector2 p = GetWindowPosition();
        const RkWinGeom g = {(int)p.x, (int)p.y, w, h, 0};
        if (memcmp(&g, &a->win_normal, sizeof g) != 0) a->win_changed_at = GetTime();
        a->win_normal = g;
    }
    if (w != a->last_w || h != a->last_h) {
        // A view fitted to the window is fitted again - once the size
        // settles, so a drag of the window's edge doesn't re-render every
        // panel at a new zoom each frame.
        if (rack_ui_is_fitted(&a->rack)) a->refit_pending = true;
        a->resized_at = GetTime();
        a->win_changed_at = GetTime();
        a->last_w = w, a->last_h = h;
    }
    rack_ui_set_area(&a->rack, rack_area(a));
    if (a->refit_pending && GetTime() - a->resized_at > 0.15) {
        a->refit_pending = false;
        rack_ui_fit(&a->rack);
    }
    window_save(a, false);
}

int main(void) {
    static App app;
    App* a = &app;
    memset(a, 0, sizeof *a);
    a->mouse_note = -1;
    a->pad_note = -1;
    a->show_piano = true;
    snprintf(a->status, sizeof a->status, "Right-click or double-click the rack to add a module. Ctrl+R records a WAV.");

    // Smoke-test mode (FERNWIRE_SMOKE=shot.png): plays notes and the kick,
    // connects the built-in MIDI test player, edits the rack (adds, cables,
    // moves, undo), saves and reloads the patch (to build/), drags a cable,
    // opens the browser and the graph list, records, saves three screenshots
    // and exits. It never writes the user's patches or MIDI settings.
    // FERNWIRE_SMOKE_MODULES=n instead times frames with an n-module patch.
    const char* smoke = getenv("FERNWIRE_SMOKE");
    const char* bench_env = getenv("FERNWIRE_SMOKE_MODULES");
    const int bench = bench_env ? atoi(bench_env) : 0;
    a->persist = smoke == NULL && bench == 0;

    fw_engine_init(&g_engine, FW_SAMPLE_RATE);
    g_engine.now = fw_time_now; // one clock for MIDI, UI events and audio

    // No VSYNC hint: on some drivers it fights SetTargetFPS and halves the
    // frame rate (measured 45 ms frames vs a steady 16.7 ms without it).
    // No MSAA either: it cost ~4 ms of GPU time per frame on this laptop's
    // integrated GPU, and the rack's panels and cables are supersampled
    // textures anyway (rack_ui.c).
    // Resizable; hidden until it is placed where it was last time (below).
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIDDEN);
    InitWindow(WIN_W, WIN_H, "Fernwire");
    SetWindowMinSize(RK_WIN_MIN_W, RK_WIN_MIN_H);
    fd_init(); // a bigger, multi-buffered render batch (see app/fastdraw.h)
    SetExitKey(KEY_NULL); // Esc must not quit mid-performance
    SetTargetFPS(60);

    rack_ui_init(&a->rack, &g_engine, &a->midi, rack_area(a));
    // Patches live in ./patches (run from the project folder), else next to the exe's folder.
    snprintf(a->patch_dir, sizeof a->patch_dir, "%s", FW_PATCH_DIR);
    if (!DirectoryExists(a->patch_dir)) {
        const char* alt = TextFormat("%s../%s", GetApplicationDirectory(), FW_PATCH_DIR);
        if (DirectoryExists(alt)) snprintf(a->patch_dir, sizeof a->patch_dir, "%s", alt);
    }
    // The user's own default (saved from the default patch) wins over the shipped one.
    snprintf(a->patch_path, sizeof a->patch_path, "%.480s/" FW_PATCH_MINE_DIR "/default.fwp", a->patch_dir);
    if (!FileExists(a->patch_path)) snprintf(a->patch_path, sizeof a->patch_path, "%.500s/default.fwp", a->patch_dir);
    FwPatchLoadInfo info;
    int version = FW_PATCH_VERSION;
    if (bench) {
        build_bench_patch(bench);
        // FERNWIRE_BENCH_PATCH: measure (and photograph) that patch instead.
        if (getenv("FERNWIRE_BENCH_PATCH")) fw_patch_load_file(&g_engine, getenv("FERNWIRE_BENCH_PATCH"), NULL);
    } else if (fw_patch_load_file(&g_engine, a->patch_path, &info) != 0) {
        fw_patch_load_default(&g_engine);
        snprintf(a->status, sizeof a->status, "%.400s not found: playing the built-in default (SAVE writes it to mine/)",
                 a->patch_path);
    } else {
        version = info.version;
        if (info.skipped)
            snprintf(a->status, sizeof a->status, "default.fwp: %d lines skipped, first: %s", info.skipped, info.problem);
    }
    after_load(a, version);

    {
        char config[512], here[512], up[512];
        if (fw_user_config_dir(config, sizeof config) != 0) snprintf(config, sizeof config, "%s", GetApplicationDirectory());
        snprintf(here, sizeof here, "%s", GetApplicationDirectory());
        snprintf(up, sizeof up, "%s../", GetApplicationDirectory());
        const char* const legacy[] = {here, up, NULL};
        midi_ui_init(&a->midi, &g_engine, a->persist, config, legacy);
        gamepad_ui_init(&a->gamepad, &g_engine, &a->rack, a->persist, a->midi.path);
    }
    window_restore(a);
    if (getenv("FERNWIRE_LABEL_CHECK")) { // just the label check, then exit
        const int bad = label_check();
        CloseWindow();
        return bad ? 1 : 0;
    }
    // The look: the settings' (default ANALOG); FERNWIRE_THEME for a run (smoke, bench), not saved.
    a->rack.theme = a->persist ? rk_theme_load(a->midi.path) : RK_THEME_DEFAULT;
    if (getenv("FERNWIRE_THEME")) a->rack.theme = rk_theme_parse(getenv("FERNWIRE_THEME"));
    a->audio_ok = fw_audio_start(FW_SAMPLE_RATE, PERIOD_FRAMES, fw_engine_render, &g_engine) == 0;

    int frame = 0;
    enum { BENCH_FROM = 60, BENCH_TO = 360 };
    static double frame_ms[BENCH_TO], work_ms[BENCH_TO];
    int cache_renders_before = 0, cable_renders_before = 0;
    char shot_base[512] = "";
    if (smoke) {
        snprintf(shot_base, sizeof shot_base, "%s", smoke);
        char* dot = strrchr(shot_base, '.');
        if (dot) *dot = '\0';
    }

    while (!WindowShouldClose()) {
        const double t_frame = fw_time_now();
        ui_begin(&a->ui);
        fw_engine_pump(&g_engine); // publish edits, finish removals, free garbage
        window_frame(a);
        const bool picker = midi_ui_picker_input(&a->midi);
        const bool menu = midi_ui_menu_input(&a->midi);
        const bool modal = a->modal != MODAL_NONE;
        const bool others_open = picker || menu || modal || rack_ui_popup_open(&a->rack);
        if (others_open) a->more_open = a->tuning_open = false;
        const bool blocked = others_open || a->more_open || a->tuning_open;
        ui_set_blocked(blocked);
        const bool typing = modal || rack_ui_typing(&a->rack);
        handle_note_keys(a, typing);
        handle_numpad(a, typing || picker || menu);
        const int nudge = fw_midi_router_take_play_nudge(&g_engine.router); // learned PLAY buttons
        if (nudge) step_play(a, nudge);
        int reset_id, reset_index;
        if (midi_ui_take_reset(&a->midi, &reset_id, &reset_index)) {
            FwNode* n = fw_graph_node(&g_engine.graph, reset_id);
            if (n) {
                const FwParamDesc* d = n->m->params[reset_index].desc;
                rk_edit_param_set(&a->rack.edit, reset_id, reset_index, fw_param_unmap(d, d->def));
            }
        }

        // App shortcuts (Ctrl or function keys: never note keys).
        if (!typing && !picker && !menu) {
            const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
            const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
            if (ctrl && IsKeyPressed(KEY_S)) shift ? open_save_as(a) : save_current(a);
            if (ctrl && IsKeyPressed(KEY_O)) open_load(a);
            if (ctrl && IsKeyPressed(KEY_R)) toggle_record(a);
            if (IsKeyPressed(KEY_F2)) a->show_piano = !a->show_piano;
            if (IsKeyPressed(KEY_F12)) a->show_graph = !a->show_graph;
        }

        if (smoke) {
            RackUi* r = &a->rack;
            FwGraph* g = &g_engine.graph;
            if (frame == 10) toggle_record(a);
            a->key_down[12] = frame >= 10 && frame < 140; // C4
            a->key_down[19] = frame >= 20 && frame < 140; // G4 (last-note priority)
            if (frame == 12) kick_press(a, 127);
            if (frame == 14) kick_release(a);
            if (frame == 30) midi_ui_connect_name(&a->midi, FW_MIDI_TEST_PLAYER_NAME);
            if (frame == 40 && fw_patch_save_file(&g_engine, "build/smoke-patch.fwp") == 0)
                load_patch(a, "build/smoke-patch.fwp"); // save and reload under the running audio
            if (frame == 50) { // rack edits: add, cable, move, undo
                const int lfo = rk_edit_add(&r->edit, "LFO", 0, 2);
                FwNode* vcf = fw_graph_find_type(g, "VCF");
                if (vcf) {
                    rk_cable_begin(&r->edit, lfo, 1, 0, 0); // LFO out into the VCF's mod input
                    rk_cable_end(&r->edit, 1, vcf->id, 0, 3);
                }
                const int extra = rk_edit_add(&r->edit, "NOISE", 8, 2);
                rack_ui_undo(r); // the NOISE again
                r->selected = lfo;
                printf("smoke: added LFO %d, cabled it, undo removed module %d: %s\n", lfo, extra,
                       fw_graph_node(g, extra) ? "NO" : "yes");
            }
            if (frame == 60) { // step grids: paint open hats on track 4, a ratchet on the bass line
                FwNode* ds = fw_graph_find_type(g, "DRUM SEQ");
                FwNode* ss = fw_graph_find_type(g, "STEP SEQ");
                const FwPanelLayout* dp = ds ? rk_panel(ds->type) : NULL;
                for (int k = 0; dp && k < dp->n; ++k)
                    if (dp->w[k].kind == FW_W_GRID) {
                        const int paint = rk_grid_press(&r->edit, ds->id, &dp->w[k], 3, 6, 0);
                        rk_grid_drag(&r->edit, ds->id, &dp->w[k], 3, 7, 0, paint);
                        rk_grid_release(&r->edit);
                    }
                if (ss) {
                    RkMenuItem items[RK_MENU_MAX];
                    const int n = rk_grid_menu(ss->m, FW_GRID_STEP_SEQ, 1, 7, items, RK_MENU_MAX);
                    for (int i = 0; i < n; ++i)
                        if (items[i].action == RK_ACT_RATCHET && items[i].value == 2)
                            rk_grid_menu_apply(&r->edit, ss->id, FW_GRID_STEP_SEQ, 1, 7, &items[i]);
                }
                printf("smoke: drum grid painted, bass step 8 ratcheted (%d undo steps)\n", r->edit.undo.n_undo);
            }
            if (frame == 150) { // PADS as it gets patched: no clock cable; RECORD armed
                const int pid = rk_edit_add(&r->edit, "PADS", 20, 2);
                FwNode* pn = fw_graph_node(g, pid);
                if (pn) rk_edit_param_set(&r->edit, pid, FW_PADS_P_RECORD, 1.0f); // as a click on the switch
                FwNode* ds = fw_graph_find_type(g, "DRUM SEQ");
                if (ds) {
                    const int pat = rk_seq_pattern(ds->m);
                    smoke_dseq_before[0] = fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 0);
                    smoke_dseq_before[1] = fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 1);
                }
            }
            if (frame == 155) { // numpad: 0 (pad 1), Ctrl+. (pad 2, accent), 7 held (pad 13)
                rack_ui_pads_key(r, rk_pads_key_pad(RK_NUM_0), true, false);
                rack_ui_pads_key(r, rk_pads_key_pad(RK_NUM_DOT), true, true);
                rack_ui_pads_key(r, rk_pads_key_pad(RK_NUM_7), true, false);
                rack_ui_pads_key(r, rk_pads_key_pad(RK_NUM_0), false, false);
                rack_ui_pads_key(r, rk_pads_key_pad(RK_NUM_DOT), false, false);
                FwNode* pn = fw_graph_find_type(g, "PADS");
                if (pn) rk_view_fit(&r->view, rk_node_rect(pn), 1.6f);
            }
            if (frame == 160) { // EPIANO: add it, into the drum mixer, PLAY -> EPIANO
                const int eid = rk_edit_add(&r->edit, "EPIANO", 40, 2);
                FwNode* mix = fw_graph_find_type(g, "MIXER");
                if (mix && eid > 0) fw_graph_connect_named(g, eid, "l", mix->id, "in4");
                step_play(a, +1);
                FwNode* en = fw_graph_node(g, eid);
                if (en) rk_view_fit(&r->view, rk_node_rect(en), 1.6f);
            }
            for (int k = 0; k < 3; ++k) a->key_down[k == 0 ? 0 : k == 1 ? 4 : 7] = (frame >= 161 && frame < 165) || (frame >= 166 && frame < 172); // C3 E3 G3, again after the MODEL flip
            if (frame == 172) step_play(a, -1); // back to SYNTH
            if (frame == 80) { // drag a new cable from the VCF's lp output (scripted pointer)
                FwNode* vcf = fw_graph_find_type(g, "VCF");
                RkVec j;
                if (vcf && rk_jack_world(vcf, 1, 0, &j) == 0) {
                    r->use_fake_mouse = true;
                    r->fake_left = true;
                    r->fake_mouse = v2_from_rk(rk_to_screen(&r->view, j));
                    if (rk_cable_begin(&r->edit, vcf->id, 1, 0, 1)) r->mode = RACK_CABLE;
                }
            }
            if (frame > 80 && frame <= 100 && r->use_fake_mouse) { // towards the AMP ENV's gate input
                FwNode* env = fw_graph_node(g, 6); // AMP ENV
                RkVec j;
                if (env && rk_jack_world(env, 0, 0, &j) == 0) {
                    const Vector2 to = v2_from_rk(rk_to_screen(&r->view, j));
                    r->fake_mouse.x += (to.x + 30 - r->fake_mouse.x) * 0.25f;
                    r->fake_mouse.y += (to.y - 20 - r->fake_mouse.y) * 0.25f;
                }
            }
            if (frame == 104) { // drop it on empty space: discarded
                r->fake_left = false;
                r->fake_mouse = (Vector2){scr_w() - 40, rack_area(a).y + rack_area(a).height - 20};
            }
            if (frame == 106) r->use_fake_mouse = false;
            if (frame == 110) {
                rack_ui_open_browser(r, (Vector2){700, 300});
                rack_ui_set_query(r, "seq");
            }
            if (frame == 124) r->browser_open = false;
            if (frame == 126) a->show_graph = true;
            if (frame == 134) a->show_graph = false;
            if (frame == 136) { // close-up of the sequencers, with a step menu open
                FwNode* ds = fw_graph_find_type(g, "DRUM SEQ");
                if (ds) {
                    r->view.zoom = 1.15f;
                    r->view.x = 0;
                    r->view.y = FW_PANEL_H * 0.15f;
                    const FwPanelLayout* dp = rk_panel(ds->type);
                    for (int k = 0; k < dp->n; ++k)
                        if (dp->w[k].kind == FW_W_GRID) {
                            r->n_step_items = rk_grid_menu(ds->m, FW_GRID_DRUM_SEQ, 2, 10, r->step_items, RK_MENU_MAX);
                            r->step_menu_id = ds->id, r->step_menu_kind = FW_GRID_DRUM_SEQ;
                            r->step_menu_row = 2, r->step_menu_col = 10;
                            const RkRect nr = rk_node_rect(ds);
                            r->step_menu_pos = v2_from_rk(rk_to_screen(&r->view, (RkVec){nr.x + 330, nr.y + 100}));
                            r->step_menu_open = true;
                        }
                }
            }
            if (frame == 146) {
                r->step_menu_open = false;
                rack_ui_zoom_step(r, +1); // the top bar's zoom + button
                a->midi.picker_open = true; // the MIDI device picker (label, ports)
            }
            if (frame == 149) { // hover the CLOCK's 16th output: the jack tooltip
                a->midi.picker_open = false;
                rack_ui_fit(r);
            }
            if (frame == 150) {
                FwNode* cn = fw_graph_find_type(g, "CLOCK");
                const FwModuleClass* cc = cn ? cn->m->cls : NULL;
                for (int p = 0; cc && p < cc->n_out; ++p) {
                    RkVec w;
                    if (strcmp(cc->outputs[p].name, "16th") == 0 && rk_jack_world(cn, 1, p, &w) == 0) {
                        r->fake_mouse = v2_from_rk(rk_to_screen(&r->view, w));
                        r->use_fake_mouse = true;
                    }
                }
            }
            if (frame == 152) r->tip_since = 0; // past the hover delay, whatever the frame rate
        }
        if (bench) {
            // FERNWIRE_BENCH_VIEW="zoom x y": look at the rack there (x, y in world pixels), for close-up shots.
            const char* bv = getenv("FERNWIRE_BENCH_VIEW");
            float bz, bx, by;
            if (bv && frame >= 20 && sscanf(bv, "%f %f %f", &bz, &bx, &by) == 3) {
                a->rack.view.zoom = bz, a->rack.view.x = bx, a->rack.view.y = by;
            }
            a->key_down[12] = frame >= 10;
            if (frame == 30) midi_ui_connect_name(&a->midi, FW_MIDI_TEST_PLAYER_NAME);
            if (frame == BENCH_FROM) {
                cache_renders_before = a->rack.caches_rendered;
                cable_renders_before = a->rack.cable_renders;
            }
        }

        fw_recorder_pump(&g_engine.rec);
        midi_ui_update(&a->midi);
        gamepad_ui_frame(&a->gamepad, t_frame, a->status, sizeof a->status);
        rack_ui_update(&a->rack, picker || menu || modal || a->more_open || a->tuning_open, typing);

        BeginDrawing();
        ClearBackground(UI_BG);
        rack_ui_draw(&a->rack);
        if (a->show_graph) draw_graph_debug(a);
        if (a->show_piano) draw_piano_strip(a, blocked);
        sync_notes(a); // after the piano so mouse notes count this frame
        ui_set_blocked(blocked);
        draw_top_bar(a, others_open);
        draw_status_line(a);
        draw_more_menu(a, others_open);
        draw_tuning_menu(a, others_open);
        ui_set_blocked(blocked);
        rack_ui_draw_popups(&a->rack);
        midi_ui_menu_draw(&a->midi);
        midi_ui_picker_draw(&a->midi);
        draw_modal(a);
        const double t_work = fw_time_now();
        EndDrawing();

        if (smoke) {
            if (frame == 100) TakeScreenshot(smoke); // the default patch, ANALOG (the default theme)
            // Milestone 10: the same in FLAT (the THEME button's switch), then back.
            static int renders_before;
            if (frame == 101) {
                renders_before = a->rack.caches_rendered;
                set_theme(a, rk_theme_next(a->rack.theme)); // (smoke: not saved)
            }
            if (frame == 103) TakeScreenshot(TextFormat("%s-flat.png", shot_base));
            if (frame == 104) {
                const int flat_renders = a->rack.caches_rendered - renders_before;
                set_theme(a, rk_theme_next(a->rack.theme));
                printf("smoke: THEME %s -> FLAT (%d panels re-rendered) -> %s | panel font %s\n", rk_theme_name(RK_THEME_DEFAULT),
                       flat_renders, rk_theme_name(a->rack.theme), an_font_name());
                label_check();
            }
            if (frame == 107) { // the knob value tag: hover the VCO's COARSE (screenshot at 109)
                const FwNode* vn = fw_graph_find_type(&g_engine.graph, "VCO");
                const FwPanelLayout* vl = vn ? rk_panel(vn->type) : NULL;
                for (int k = 0; vl && k < vl->n; ++k)
                    if (vl->w[k].kind == FW_W_KNOB && vl->w[k].index == 0) {
                        const RkVec sc = rk_to_screen(&a->rack.view, rk_widget_world(vn, &vl->w[k]));
                        a->rack.use_fake_mouse = true;
                        a->rack.fake_mouse = (Vector2){sc.x, sc.y};
                    }
            }
            if (frame == 109) {
                TakeScreenshot(TextFormat("%s-knobtag.png", shot_base));
                a->rack.use_fake_mouse = false;
            }
            if (frame == 120) TakeScreenshot(TextFormat("%s-browser.png", shot_base));
            if (frame == 132) TakeScreenshot(TextFormat("%s-graph.png", shot_base));
            if (frame == 142) TakeScreenshot(TextFormat("%s-steps.png", shot_base));
            if (frame == 148) TakeScreenshot(TextFormat("%s-midi.png", shot_base));
            if (frame == 154) TakeScreenshot(TextFormat("%s-tip.png", shot_base));
            if (frame == 157) {
                TakeScreenshot(TextFormat("%s-pads.png", shot_base));
                FwNode* ds = fw_graph_find_type(&g_engine.graph, "DRUM SEQ");
                if (ds) { // the numpad hits went into the DRUM SEQ? (and undo takes them out)
                    const int pat = rk_seq_pattern(ds->m);
                    const uint32_t k1 = fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 0);
                    const uint32_t k2 = fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 1);
                    printf("smoke: PADS RECORD (no PADS clock): kick %08X -> %08X, snare %08X -> %08X | %s\n",
                           (unsigned)smoke_dseq_before[0], (unsigned)k1, (unsigned)smoke_dseq_before[1], (unsigned)k2,
                           a->rack.status);
                    rack_ui_undo(&a->rack);
                    printf("smoke: after Ctrl+Z: kick %08X, snare %08X (%s)\n", (unsigned)fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 0),
                           (unsigned)fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 1),
                           fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 0) == smoke_dseq_before[0] &&
                                   fw_data_get(ds->m, pat * FW_DSEQ_TRACKS + 1) == smoke_dseq_before[1]
                               ? "restored"
                               : "NOT restored");
                }
                FwNode* pn = fw_graph_find_type(&g_engine.graph, "PADS");
                if (pn)
                    printf("smoke: PADS hits pad1 %u (vel %d), pad2 %u (vel %d), pad13 %u, learning pad %d\n",
                           fw_pads_hits((FwPads*)pn->m, 0), fw_pads_last_velocity((FwPads*)pn->m, 0),
                           fw_pads_hits((FwPads*)pn->m, 1), fw_pads_last_velocity((FwPads*)pn->m, 1),
                           fw_pads_hits((FwPads*)pn->m, 12), fw_pads_learning((FwPads*)pn->m) + 1);
            }
            if (frame == 165) { // flip MODEL to REED the way the panel switch does (after its art was cached as TINE)
                FwNode* en = fw_graph_find_type(&g_engine.graph, "EPIANO");
                if (en) {
                    rk_edit_param_set(&a->rack.edit, en->id, FW_EP_P_MODEL, 0.0f);
                    rk_edit_param_end(&a->rack.edit);
                }
            }
            if (frame == 168) TakeScreenshot(TextFormat("%s-epiano.png", shot_base));
            if (frame == 169) {
                FwNode* en = fw_graph_find_type(&g_engine.graph, "EPIANO");
                FwMidiCv* kb = first_midi_cv();
                printf("smoke: EPIANO MODEL switch -> %s, header tag %s, last voice model %s\n",
                       en ? (fw_param_get_norm(&en->m->params[FW_EP_P_MODEL]) > 0.5f ? "TINE" : "REED") : "-",
                       en ? fw_epiano_model((FwEpiano*)en->m)->name : "-", smoke_last_model(en));
                printf("smoke: PLAY %s, chord on the keys: EPIANO %u note-ons, %d voices (the test player's notes too), "
                       "synth note %d (-1 silent, -2 none in the patch)\n",
                       fw_midi_router_play(&g_engine.router)->instrument,
                       en ? atomic_load(&((FwEpiano*)en->m)->ui_notes) : 0u, en ? fw_epiano_voices((FwEpiano*)en->m) : -1,
                       kb ? fw_midi_cv_sounding(kb) : -2);
            }
            if (frame == 180) {
                toggle_record(a);
                FwNode* cn = fw_graph_find_type(&g_engine.graph, "CLOCK");
                FwNode* kn = fw_graph_find_type(&g_engine.graph, "KICK");
                printf("smoke: audio=%s | %s | latency %.1f ms\n", a->audio_ok ? "ok" : "FAILED", fw_audio_description(),
                       fw_audio_latency_ms());
                printf("smoke: %s\n", a->status);
                char midi_label[64];
                midi_ui_label(&a->midi, midi_label, sizeof midi_label);
                printf("smoke: midi \"%s\" (open %d), zoom %.0f%%\n", midi_label, fw_midi_in_is_open(), a->rack.view.zoom * 100.0f);
                printf("smoke: midi inputs %d, test player sent %u messages, clock %.1f bpm, kick hits %u\n",
                       a->midi.conn.n_ports, fw_midi_in_received(), cn ? fw_clock_ext_bpm((FwClock*)cn->m) : 0.0f,
                       kn ? fw_kick_hits((FwKick*)kn->m) : 0u);
                printf("smoke: %d modules, %d cables, layout %s, %d undo steps, audio CPU %.0f%%, allocations on the "
                       "audio thread: %ld\n",
                       g_engine.graph.n_nodes, g_engine.graph.n_cables, rk_layout_ok(&g_engine.graph) ? "ok" : "OVERLAP",
                       a->rack.edit.undo.n_undo, a->cpu_avg * 100.0f, fw_alloc_audio_violations());
                // Last: the built-in sync lead, played from the MIDI path.
                load_builtin(a, 2);
                rack_ui_fit(&a->rack);
            }
            if (frame == 186) send_ui(fw_midi_note_on(midi_ui_synth_channel(&a->midi), 57, 110)); // once it's playing
            if (frame == 188) open_load(a); // the LOAD dialog's sections
            if (frame == 191) {
                TakeScreenshot(TextFormat("%s-load.png", shot_base));
                printf("smoke: LOAD lists %d patch files (patches/ and its subfolders)\n", a->n_files);
                a->modal = MODAL_NONE;
            }
            if (frame == 200) {
                TakeScreenshot(TextFormat("%s-synclead.png", shot_base));
                FwMidiCv* kb = first_midi_cv();
                printf("smoke: %s | quality %s | synth note %d | layout %s | audio CPU %.0f%% | allocations on the audio "
                       "thread: %ld\n",
                       a->status, fw_quality_name(fw_quality()), kb ? fw_midi_cv_sounding(kb) : -2,
                       rk_layout_ok(&g_engine.graph) ? "ok" : "OVERLAP", a->cpu_avg * 100.0f, fw_alloc_audio_violations());
                send_ui(fw_midi_note_off(midi_ui_synth_channel(&a->midi), 57));
            }
            if (frame == 204) { // the 6b chain
                FwPatchLoadInfo fx_info;
                const int rc = fw_patch_load_text(&g_engine, k_smoke_fx_patch, &fx_info);
                rack_ui_fit(&a->rack);
                printf("smoke: 6b chain loaded (%s): %d modules, %d cables, %d skipped\n", rc == 0 ? "ok" : fx_info.problem,
                       fx_info.modules, fx_info.cables, fx_info.skipped);
            }
            if (frame == 290) {
                TakeScreenshot(TextFormat("%s-fx.png", shot_base));
                FwNode* kn = fw_graph_find_type(&g_engine.graph, "KICK");
                printf("smoke: 6b chain: KICK model %s, %u hits | layout %s | audio CPU %.0f%% | "
                       "allocations on the audio thread: %ld\n",
                       kn ? fw_kick_model((FwKick*)kn->m)->name : "-", kn ? fw_kick_hits((FwKick*)kn->m) : 0u,
                       rk_layout_ok(&g_engine.graph) ? "ok" : "OVERLAP", a->cpu_avg * 100.0f, fw_alloc_audio_violations());
            }
            static FwGamepadApi real_pad;
            if (frame == 292) { // GAMEPAD, through the app's whole path, with a scripted controller
                char names[4][FW_GP_NAME];
                const int k = fw_gp_input_list(&a->gamepad.in, names, 4);
                printf("smoke: game controllers connected: %d%s%s%s%s\n", k, k ? " (" : "", k ? names[0] : "",
                       k > 1 ? ", ..." : "", k ? ")" : "");
                FwPatchLoadInfo gp_info;
                const int rc = fw_patch_load_text(&g_engine, k_smoke_gp_patch, &gp_info);
                rack_ui_fit(&a->rack);
                printf("smoke: GAMEPAD patch loaded (%s): %d modules, %d cables, %d skipped\n", rc == 0 ? "ok" : gp_info.problem,
                       gp_info.modules, gp_info.cables, gp_info.skipped);
                real_pad = a->gamepad.in.api;
                g_smoke_pad.present = 1;
                a->gamepad.in.api = (FwGamepadApi){&g_smoke_pad, sp_available, sp_name, sp_button, sp_axis};
            }
            g_smoke_pad.frame = frame;
            static unsigned pad_base[3], kick_at_unplug;
            if (frame == 299) {
                FwNode* pn = fw_graph_find_type(&g_engine.graph, "PADS");
                for (int k = 0; k < 3 && pn; ++k) pad_base[k] = atomic_load(&((FwPads*)pn->m)->hits[k]);
            }
            if (frame == 345) {
                FwNode* kn = fw_graph_find_type(&g_engine.graph, "KICK");
                kick_at_unplug = kn ? fw_kick_hits((FwKick*)kn->m) : 0u;
                printf("smoke: GAMEPAD unplugged: %s\n", a->gamepad.in.state == FW_GP_STATE_NONE ? "no controller" : "?");
            }
            if (frame == 340) g_smoke_pad.present = 0; // unplugged (cross goes down at 348 ... )
            if (frame == 352) g_smoke_pad.present = 1; // ... replugged with cross held: not a hit
            if (frame == 359) {
                FwNode* kn = fw_graph_find_type(&g_engine.graph, "KICK");
                printf("smoke: GAMEPAD replugged with cross held: %s | KICK hits since the unplug %u (cross held at connect: 0 expected)\n",
                       a->gamepad.in.state == FW_GP_STATE_CONNECTED ? a->gamepad.in.name : "?",
                       (kn ? fw_kick_hits((FwKick*)kn->m) : 0u) - kick_at_unplug);
            }
            if (frame == 336) {
                FwNode* gn = fw_graph_find_type(&g_engine.graph, "GAMEPAD");
                FwNode* kn = fw_graph_find_type(&g_engine.graph, "KICK");
                FwNode* pn = fw_graph_find_type(&g_engine.graph, "PADS");
                FwNode* cn = fw_graph_find_type(&g_engine.graph, "CLOCK");
                const FwGamepad* gp = gn ? (const FwGamepad*)gn->m : NULL;
                const FwPads* pads = pn ? (const FwPads*)pn->m : NULL;
                printf("smoke: GAMEPAD: %u presses sent, module %u hits, KICK %u hits, PADS (since) pad 1 %u hits (last vel %d) pad 3 %u | "
                       "OPTIONS -> CLOCK RUN %.0f, SHARE -> PADS RECORD %.0f | lx %.3f V (%.1f st) ly %.2f rx %.2f l2 %.2f V | %s\n",
                       a->gamepad.presses, gp ? atomic_load(&((FwGamepad*)gp)->hits) : 0u, kn ? fw_kick_hits((FwKick*)kn->m) : 0u,
                       pads ? atomic_load(&((FwPads*)pads)->hits[0]) - pad_base[0] : 0u,
                       pads ? atomic_load(&((FwPads*)pads)->last_vel[0]) : 0, pads ? atomic_load(&((FwPads*)pads)->hits[2]) - pad_base[2] : 0u,
                       cn ? fw_param_target_value(&cn->m->params[FW_CLOCK_P_RUN]) : -1.0f,
                       pn ? fw_param_target_value(&pn->m->params[FW_PADS_P_RECORD]) : -1.0f, gp ? fw_gamepad_out(gp, FW_GP_AXIS_LX) : 0.0f,
                       gp ? fw_gamepad_out(gp, FW_GP_AXIS_LX) * 12.0f : 0.0f, gp ? fw_gamepad_out(gp, FW_GP_AXIS_LY) : 0.0f,
                       gp ? fw_gamepad_out(gp, FW_GP_AXIS_RX) : 0.0f, gp ? fw_gamepad_out(gp, FW_GP_AXIS_L2) : 0.0f,
                       gp ? gp->status : "-");
                TakeScreenshot(TextFormat("%s-gamepad.png", shot_base));
            }
            if (frame == 360) a->gamepad.in.api = real_pad; // the real controller (if any) for the timing run
            if (frame == 900) {
                float pm, p99, pw, dm, d99, dw;
                const int n = fw_gp_input_poll_stats(&a->gamepad.in, &pm, &p99, &pw);
                const float jit = fw_gp_input_press_delay(&a->gamepad.in, &dm, &d99, &dw);
                printf("smoke: controller timing over %d polls (one a frame): poll interval %.2f ms avg, %.2f p99, %.2f worst | "
                       "press -> detected %.1f ms avg, %.1f p99, %.1f worst | jitter %.1f ms (+ a fixed one-period %.1f ms in the inbox) | "
                       "audio CPU %.0f%% | allocations on the audio thread: %ld\n",
                       n, pm, p99, pw, dm, d99, dw, jit, 1000.0f * (float)fw_audio_period_frames() / FW_SAMPLE_RATE, a->cpu_avg * 100.0f,
                       fw_alloc_audio_violations());
                // 7a: the built-in poly pad, a chord from the MIDI path (poly cables drawn thick, their channel counts).
                load_builtin(a, 3);
                rack_ui_fit(&a->rack);
            }
            if (frame == 904) {
                const int chord[4] = {57, 60, 64, 67};
                for (int i = 0; i < 4; ++i) send_ui(fw_midi_note_on(midi_ui_synth_channel(&a->midi), chord[i], 100));
            }
            if (frame == 930) {
                TakeScreenshot(TextFormat("%s-polypad.png", shot_base));
                FwNode* vn = fw_graph_find_type(&g_engine.graph, "VCA");
                FwNode* pn = fw_graph_find_type(&g_engine.graph, "POLY SUM");
                printf("smoke: poly pad (%s): VCA %d channels, POLY SUM %d channels | layout %s | audio CPU %.0f%% | "
                       "allocations on the audio thread: %ld\n",
                       a->status, vn ? fw_out_channels(vn->m, 0) : -1, pn ? fw_poly_sum_channels((FwPolySum*)pn->m) : -1,
                       rk_layout_ok(&g_engine.graph) ? "ok" : "OVERLAP", a->cpu_avg * 100.0f, fw_alloc_audio_violations());
            }
            // The resizable window: a few sizes (screenshots), the "..." menu,
            // maximized, and an edge drag (one size a frame) that must not
            // reallocate the cable layer or re-render panels every frame.
            static int drag_reallocs, drag_panels;
            static const struct {
                int frame, w, h;
                const char* name;
            } k_sizes[] = {{940, 640, 400, "640"}, {970, 1100, 650, "1100"}, {1000, 0, 0, "max"}, {1030, WIN_W, WIN_H, "1560"}};
            for (size_t k = 0; k < sizeof k_sizes / sizeof k_sizes[0]; ++k) {
                if (frame == k_sizes[k].frame) {
                    if (IsWindowMaximized()) RestoreWindow();
                    if (k_sizes[k].w) SetWindowSize(k_sizes[k].w, k_sizes[k].h);
                    else MaximizeWindow();
                }
                if (frame == k_sizes[k].frame + 20) {
                    TakeScreenshot(TextFormat("%s-win-%s.png", shot_base, k_sizes[k].name));
                    const Rectangle ra = rack_area(a);
                    const RkBottom b = bottom_layout(a);
                    printf("smoke: window %s: %dx%d%s | top bar: %d items in \"...\" | rack %.0fx%.0f, zoom %.2f%s | "
                           "piano %s, help %s\n",
                           k_sizes[k].name, GetScreenWidth(), GetScreenHeight(), IsWindowMaximized() ? " (maximized)" : "",
                           bar_hidden(a), ra.width, ra.height, a->rack.view.zoom, rack_ui_is_fitted(&a->rack) ? " (fitted)" : "",
                           b.piano ? TextFormat("%.0f px keys", b.key_w) : "hidden",
                           b.help == 2 ? "full" : b.help == 1 ? "short" : "hidden");
                }
            }
            if (frame == 962) a->more_open = true;
            if (frame == 966) {
                TakeScreenshot(TextFormat("%s-win-640-menu.png", shot_base));
                printf("smoke: \"...\" menu at 640 px: %s, %.0fx%.0f\n", a->more_open ? "open" : "CLOSED", a->more_rect.width,
                       a->more_rect.height);
                a->more_open = false;
            }
            if (frame == 1060) { // the drag: 1200 -> 1590 px wide, 10 px a frame
                drag_reallocs = a->rack.cable_reallocs;
                drag_panels = a->rack.caches_rendered;
            }
            if (frame >= 1060 && frame < 1100) SetWindowSize(1200 + 10 * (frame - 1060), 700 + 2 * (frame - 1060));
            if (frame == 1100) {
                printf("smoke: edge drag, 40 frames: cable layer reallocated %d times, panels re-rendered %d (before the "
                       "size settled)\n",
                       a->rack.cable_reallocs - drag_reallocs, a->rack.caches_rendered - drag_panels);
                drag_panels = a->rack.caches_rendered;
            }
            static int top_on, top_off;
            if (frame == 1110) set_on_top(a, true); // (smoke: not saved)
            if (frame == 1114) {
                top_on = IsWindowState(FLAG_WINDOW_TOPMOST);
                set_on_top(a, false);
            }
            if (frame == 1118) top_off = !IsWindowState(FLAG_WINDOW_TOPMOST);
            if (frame == 1130) {
                printf("smoke: after the drag settled: refitted (zoom %.2f%s), panels re-rendered %d | ON TOP on %s, off %s | "
                       "allocations on the audio thread: %ld\n",
                       a->rack.view.zoom, rack_ui_is_fitted(&a->rack) ? ", fitted" : "", a->rack.caches_rendered - drag_panels,
                       top_on ? "ok" : "FAILED", top_off ? "ok" : "FAILED", fw_alloc_audio_violations());
            }
            // Milestone 8: the global tuning (19-EDO from scales/), the TUNING menu, the modules.
            if (frame == 1135) {
                FwPatchLoadInfo ti;
                const int rc = fw_patch_load_text(&g_engine, k_smoke_tuning_patch, &ti);
                printf("smoke: tuning patch loaded (%s): %d modules, %d cables, %d skipped\n", rc == 0 ? "ok" : ti.problem,
                       g_engine.graph.n_nodes, g_engine.graph.n_cables, ti.skipped);
                int nt;
                const FwScale* tl = rack_ui_tunings(&a->rack, &nt);
                FwTuningSpec ts = *fw_tuning_global_spec();
                for (int i = 0; i < nt; ++i)
                    if (strstr(tl[i].name, "19")) ts.scale = tl[i];
                ts.adaptive = 1;
                set_tuning(a, &ts, ts.scale.name);
                a->tuning_open = true;
                a->tuning_scroll = -1;
                printf("smoke: %d tunings listed (12-TET + scales/*.scl), global now \"%s\", JI on\n", nt,
                       fw_tuning_global_spec()->scale.name);
            }
            if (frame == 1160) {
                TakeScreenshot(TextFormat("%s-tuning.png", shot_base));
                const FwNode* rn = fw_graph_find_type(&g_engine.graph, "PITCH READOUT");
                if (rn) {
                    const FwPitchReading r = fw_pitch_readout_get((const FwPitchReadout*)rn->m);
                    char nm[16];
                    float c;
                    fw_pitch_name(r.volts, r.a_hz, nm, sizeof nm, &c);
                    printf("smoke: PITCH READOUT: %s %+.1f ct, %.2f Hz, degree %d of %d (%+.1f ct off it) | TUNING menu %s, "
                           "%.0fx%.0f\n",
                           nm, c, fw_pitch_hz(r.volts), r.degree, r.n_degrees, r.deg_cents, a->tuning_open ? "open" : "CLOSED",
                           a->tuning_rect.width, a->tuning_rect.height);
                }
                a->tuning_open = false;
            }
            if (frame == 1170) {
                TakeScreenshot(TextFormat("%s-tuning-rack.png", shot_base));
                FwTuningSpec d;
                fw_tuning_spec_default(&d);
                fw_tuning_set_global(&d);
                printf("smoke: tuning back to the standard: %s | allocations on the audio thread: %ld\n",
                       fw_tuning_global_ui()->standard ? "ok" : "FAILED", fw_alloc_audio_violations());
            }
            // Milestone 9: FREE TIME, micro-timing, PADS FREE.
            if (frame == 1180) {
                FwPatchLoadInfo gi;
                const int rc = fw_patch_load_text(&g_engine, k_smoke_groove_patch, &gi);
                printf("smoke: groove patch loaded (%s): %d modules, %d cables, %d skipped\n", rc == 0 ? "ok" : gi.problem,
                       g_engine.graph.n_nodes, g_engine.graph.n_cables, gi.skipped);
            }
            if (frame == 1215) {
                const FwNode* pn = fw_graph_find_type(&g_engine.graph, "PADS");
                if (pn) fw_pads_press((FwPads*)pn->m, 1, 100);
            }
            if (frame == 1217) {
                const FwNode* pn = fw_graph_find_type(&g_engine.graph, "PADS");
                if (pn) fw_pads_release((FwPads*)pn->m, 1);
            }
            if (frame == 1240) {
                TakeScreenshot(TextFormat("%s-groove.png", shot_base));
                const FwNode* fn = fw_graph_find_type(&g_engine.graph, "FREE TIME");
                const FwNode* dn = fw_graph_find_type(&g_engine.graph, "DRUM SEQ");
                const FwNode* kn = fw_graph_find_type(&g_engine.graph, "KICK");
                if (fn && dn && kn) {
                    const FwDrumSeq* d = (const FwDrumSeq*)dn->m;
                    int nud = 0;
                    for (int t = 0; t < FW_DSEQ_TRACKS; ++t)
                        for (int k = 0; k < FW_SEQ_STEPS; ++k) nud += fw_drum_seq_nudge(dn->m, rk_seq_pattern(dn->m), t, k) != 0;
                    printf("smoke: FREE TIME latency %.1f ms, %u hits out | DRUM SEQ %u kick hits, %d nudged steps (PADS FREE "
                           "take included), track 2 word %08X nudges %d %d %d | %s | audio CPU %.0f%% | allocations on the audio thread: %ld\n",
                           fw_free_time_latency_ms((const FwFreeTime*)fn->m), fw_free_time_hits((const FwFreeTime*)fn->m),
                           fw_drum_seq_hits(d, 0), nud, (unsigned)fw_data_get(dn->m, rk_seq_pattern(dn->m) * FW_DSEQ_TRACKS + 1),
                           fw_drum_seq_nudge(dn->m, rk_seq_pattern(dn->m), 1, 0), fw_drum_seq_nudge(dn->m, rk_seq_pattern(dn->m), 1, 1),
                           fw_drum_seq_nudge(dn->m, rk_seq_pattern(dn->m), 1, 2),
                           a->status, a->cpu_avg * 100.0f, fw_alloc_audio_violations());
                    printf("smoke: DRUM SEQ transport: bar step %lld, period %lld samples, %lld samples since the patch | rack: %s\n",
                           (long long)d->tr.bar_step, (long long)d->tr.period, (long long)d->tr.now, a->rack.status);
                }
                break;
            }
        }
        if (bench && frame >= BENCH_FROM && frame < BENCH_TO) {
            frame_ms[frame] = GetFrameTime() * 1000.0;
            work_ms[frame] = (t_work - t_frame) * 1000.0;
        }
        if (bench && frame == BENCH_TO) {
            const int n = BENCH_TO - BENCH_FROM;
            double f[BENCH_TO], w[BENCH_TO], fs = 0, ws = 0;
            for (int i = 0; i < n; ++i) {
                f[i] = frame_ms[BENCH_FROM + i], w[i] = work_ms[BENCH_FROM + i];
                fs += f[i], ws += w[i];
            }
            qsort(f, (size_t)n, sizeof f[0], cmp_double);
            qsort(w, (size_t)n, sizeof w[0], cmp_double);
            printf("bench: %d modules, %d cables, zoom %.2f: frame %.2f ms avg, %.2f p99, %.2f worst | UI work %.2f ms avg, "
                   "%.2f p99, %.2f worst | %d panel textures and %d cable layers re-rendered | audio CPU %.0f%%\n",
                   g_engine.graph.n_nodes, g_engine.graph.n_cables, a->rack.view.zoom, fs / n, f[n * 99 / 100], f[n - 1],
                   ws / n, w[n * 99 / 100], w[n - 1], a->rack.caches_rendered - cache_renders_before,
                   a->rack.cable_renders - cable_renders_before, a->cpu_avg * 100.0f);
            if (smoke == NULL) {
                char shot[64];
                snprintf(shot, sizeof shot, "build/bench-%d.png", bench);
                TakeScreenshot(shot);
            }
            break;
        }
        ++frame;
    }

    window_save(a, true);
    midi_ui_shutdown(&a->midi); // saves the device, closes it
    fw_audio_stop();
    if (fw_recorder_is_recording(&g_engine.rec)) fw_recorder_stop(&g_engine.rec);
    fw_plan_free(a->debug_plan);
    rack_ui_free(&a->rack);
    fw_engine_free(&g_engine);
    fd_shutdown();
    CloseWindow();
    return 0;
}
