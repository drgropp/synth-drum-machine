#ifndef FW_MIDI_UI_H
#define FW_MIDI_UI_H
// The MIDI side of the app: the device picker in the top bar (port list,
// connect, the MIDI monitor and clock status in its dropdown), and the
// MIDI-learn context menu for knobs. Channels, kick note and clock source
// are knobs on the patch's MIDI modules. The device to
// reconnect is saved to a small text file in the app folder; everything
// else is part of the patch.
//
// Everything here runs on the UI thread and reaches the audio thread only
// through the engine's lock-free paths (inbox, param atomics, learn table).

#include <stdbool.h>

#include "app/ui.h"
#include "engine/engine.h"
#include "io/midi_conn.h"

#define MIDI_UI_MAX_PORTS 32
#define MIDI_UI_MONITOR_LINES 8

typedef struct {
    FwEngine* engine;

    // The connection: ports, the wanted device, the real state (io/midi_conn.h).
    FwMidiConn conn;
    int selected, scroll;
    unsigned last_received;
    double activity_until;

    // Monitor: newest last.
    char lines[MIDI_UI_MONITOR_LINES][64];
    int n_lines;

    // Settings file (the device only).
    bool persist; // false in smoke mode: never touch the user's file
    char path[512];
    unsigned saved_changes; // conn.changes when the file was last written

    // Learn context menu: a knob = (module id, param).
    bool menu_open;
    int menu_id, menu_index;
    FwParam* menu_param;
    Vector2 menu_pos;
    char menu_title[64];
    char learn_title[64]; // knob being learned, for the status line
    bool reset_pending;   // "Reset to default" chosen: the app applies it (undo)
    int reset_id, reset_index;

    // Device picker (top bar button + dropdown).
    bool picker_open, picker_opened_now;
    Rectangle picker_anchor;
} MidiUi;

// Load settings (if persist), list ports, reconnect the saved device. Every
// frame midi_ui_update keeps it connected (plugged back in, released by
// another program) and notices when it is unplugged.
// Settings are read from config_dir (per user); if that file doesn't exist
// yet, from the first file in legacy_dirs (NULL-terminated; the exe's folder
// and its parent, where milestone 3-5 kept it) that names a device. They are
// always saved to config_dir.
void midi_ui_init(MidiUi* m, FwEngine* e, bool persist, const char* config_dir, const char* const* legacy_dirs);
void midi_ui_shutdown(MidiUi* m);
// Write the settings file now (the MIDI device, the quality setting).
void midi_ui_save_settings(MidiUi* m);

void midi_ui_rescan(MidiUi* m);
int midi_ui_connect(MidiUi* m, int port);              // by list row: FW_MIDI_OPEN_*
int midi_ui_connect_name(MidiUi* m, const char* name); // FW_MIDI_OPEN_*
void midi_ui_disconnect(MidiUi* m);
// The device button's text, from the real state ("no MIDI input", "AKM320",
// "AKM320: in use elsewhere", "AKM320: not plugged in").
void midi_ui_label(const MidiUi* m, char* buf, int len);

// Per frame, before drawing: drain the monitor, save a changed device.
void midi_ui_update(MidiUi* m);
// Device picker: the button (draw it in the top bar), its input (call at
// the start of a frame: true while the dropdown owns the mouse - then block
// the other widgets) and the dropdown (draw it last, on top).
void midi_ui_picker_button(MidiUi* m, Rectangle r);
bool midi_ui_picker_input(MidiUi* m);
void midi_ui_picker_draw(MidiUi* m);

// Learn menu. Open it for a knob that was right-clicked.
void midi_ui_open_menu(MidiUi* m, int id, int index, FwParam* p, const char* title, Vector2 pos);
// Call at the start of a frame: true if the menu took the mouse this frame
// (then block the other widgets).
bool midi_ui_menu_input(MidiUi* m);
void midi_ui_menu_draw(MidiUi* m);
// Learn state on a knob: "CC74" badge when mapped, pulsing ring while learning.
void midi_ui_knob_overlay(MidiUi* m, int id, int index, Vector2 c, float radius);
// The menu's "Reset to default" was chosen for (id, index): true once.
bool midi_ui_take_reset(MidiUi* m, int* id, int* index);
// "MIDI learn: move a controller..." while armed, else NULL.
const char* midi_ui_learn_status(MidiUi* m);

// Channels / note for messages the UI itself sends, from the patch's first
// MIDI-CV and MIDI-TRIG (omni or missing -> 1 / 10, note 36).
int midi_ui_synth_channel(const MidiUi* m);
int midi_ui_kick_channel(const MidiUi* m);
int midi_ui_kick_note(const MidiUi* m);

#endif
