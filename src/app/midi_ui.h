#ifndef FW_MIDI_UI_H
#define FW_MIDI_UI_H
// The MIDI side of the app: device list and connection, MIDI settings
// (synth channel, kick note/channel, clock source), the MIDI monitor, the
// MIDI-learn context menu for knobs, and saving all of it to a text file in
// the app folder.
//
// Everything here runs on the UI thread and reaches the audio thread only
// through the engine's lock-free paths (inbox, router atomics, learn table).

#include <stdbool.h>

#include "app/ui.h"
#include "engine/engine.h"

#define MIDI_UI_MAX_PORTS 32
#define MIDI_UI_MONITOR_LINES 8

typedef struct {
    FwEngine* engine;

    // Ports (rescanned on demand).
    int n_ports;
    char ports[MIDI_UI_MAX_PORTS][128];
    int selected, scroll;
    unsigned last_received;
    double activity_until;

    // Monitor: newest last.
    char lines[MIDI_UI_MONITOR_LINES][64];
    int n_lines;

    // Settings file.
    bool persist; // false in smoke mode: never touch the user's file
    char path[512];
    char device[128]; // device to reconnect at start
    unsigned saved_version;
    bool dirty;

    // Learn context menu.
    bool menu_open;
    int menu_slot;
    FwParam* menu_param;
    Vector2 menu_pos;
    char menu_title[64];
    char learn_title[64]; // knob being learned, for the status line
} MidiUi;

// Load settings (if persist), list ports, reconnect the saved device.
void midi_ui_init(MidiUi* m, FwEngine* e, bool persist, const char* app_dir);
void midi_ui_shutdown(MidiUi* m);

void midi_ui_rescan(MidiUi* m);
int midi_ui_connect(MidiUi* m, int port); // 0 on success
void midi_ui_disconnect(MidiUi* m);

// Per frame, before drawing: drain the monitor, autosave changes.
void midi_ui_update(MidiUi* m);
void midi_ui_draw_panel(MidiUi* m, Rectangle r);

// Learn menu. Open it for a knob that was right-clicked.
void midi_ui_open_menu(MidiUi* m, int slot, FwParam* p, const char* title, Vector2 pos);
// Call at the start of a frame: true if the menu took the mouse this frame
// (then block the other widgets).
bool midi_ui_menu_input(MidiUi* m);
void midi_ui_menu_draw(MidiUi* m);
// Learn state on a knob: "CC74" badge when mapped, pulsing ring while learning.
void midi_ui_knob_overlay(MidiUi* m, int slot, Vector2 c, float radius);
// "MIDI learn: move a controller..." while armed, else NULL.
const char* midi_ui_learn_status(MidiUi* m);

// Channels / note for messages the UI itself sends (omni -> a default).
int midi_ui_synth_channel(const MidiUi* m);
int midi_ui_kick_channel(const MidiUi* m);
int midi_ui_kick_note(const MidiUi* m);

#endif
