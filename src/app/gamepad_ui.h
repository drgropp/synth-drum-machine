#ifndef FW_GAMEPAD_UI_H
#define FW_GAMEPAD_UI_H
// The game controller in the app: raylib reads it (once a frame, in
// gamepad_ui_frame), io/gamepad_input.h finds the edges and follows
// hot-plugging, and this sends the button edges into the engine
// (timestamped, FW_MIDI_SRC_GAMEPAD), hands the sticks and triggers to every
// GAMEPAD module, runs OPTIONS (transport: every CLOCK's RUN) and SHARE
// (every PADS's RECORD), and remembers the chosen controller in this
// computer's settings file (a `gamepad` line).

#include <stdbool.h>

#include "app/rack_ui.h"
#include "engine/engine.h"
#include "io/gamepad_input.h"

typedef struct {
    FwGamepadInput in;
    FwEngine* engine;
    RackUi* rack;
    bool persist;
    char path[512];
    unsigned saved_changes;
    unsigned presses; // button presses sent (all time)
} GamepadUi;

void gamepad_ui_init(GamepadUi* g, FwEngine* e, RackUi* rack, bool persist, const char* settings_path);
// Once a frame. Writes a status line into status (and returns true) when
// OPTIONS / SHARE did something or the controller came or went.
// now: when this frame's input was read (the top of the frame: raylib polls
// the controller at the end of the previous one).
bool gamepad_ui_frame(GamepadUi* g, double now, char* status, int status_len);

#endif
