#ifndef FW_MIDI_UI_H
#define FW_MIDI_UI_H
// The MIDI side of the app: device list and connection, quick controls for
// the patch's MIDI modules (the first MIDI-CV's channel, the first
// MIDI-TRIG's note and channel, the first CLOCK's MIDI sync), the MIDI
// monitor, and the MIDI-learn context menu for knobs. The device to
// reconnect is saved to a small text file in the app folder; everything
// else is part of the patch.
//
// Everything here runs on the UI thread and reaches the audio thread only
// through the engine's lock-free paths (inbox, param atomics, learn table).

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

    // Settings file (the device only).
    bool persist; // false in smoke mode: never touch the user's file
    char path[512];
    char device[128]; // device to reconnect at start
    bool dirty;

    // Learn context menu: a knob = (module id, param).
    bool menu_open;
    int menu_id, menu_index;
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

// Per frame, before drawing: drain the monitor, save a changed device.
void midi_ui_update(MidiUi* m);
void midi_ui_draw_panel(MidiUi* m, Rectangle r);

// Learn menu. Open it for a knob that was right-clicked.
void midi_ui_open_menu(MidiUi* m, int id, int index, FwParam* p, const char* title, Vector2 pos);
// Call at the start of a frame: true if the menu took the mouse this frame
// (then block the other widgets).
bool midi_ui_menu_input(MidiUi* m);
void midi_ui_menu_draw(MidiUi* m);
// Learn state on a knob: "CC74" badge when mapped, pulsing ring while learning.
void midi_ui_knob_overlay(MidiUi* m, int id, int index, Vector2 c, float radius);
// "MIDI learn: move a controller..." while armed, else NULL.
const char* midi_ui_learn_status(MidiUi* m);

// Channels / note for messages the UI itself sends, from the patch's first
// MIDI-CV and MIDI-TRIG (omni or missing -> 1 / 10, note 36).
int midi_ui_synth_channel(const MidiUi* m);
int midi_ui_kick_channel(const MidiUi* m);
int midi_ui_kick_note(const MidiUi* m);

#endif
