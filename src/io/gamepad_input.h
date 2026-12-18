#ifndef FW_GAMEPAD_INPUT_H
#define FW_GAMEPAD_INPUT_H
// Reading a game controller, on the UI thread: which one, hot-plugging,
// button edges and what OPTIONS / SHARE do. Plain C, no OS calls: it reads
// the controller through a table of functions (the windowing library in the app,
// app/gamepad_ui.c; a fake controller in the tests).
//
// Which controller: by NAME, like the MIDI device (io/midi_conn.h), never
// by slot alone (slots move when controllers come and go). want "" = auto:
// the first connected controller. Unplugged: the state says so, the held
// buttons are released (no stuck notes), the axes centre; plugged back in
// (into any slot) it is found again on the next poll. Buttons already held
// when a controller (re)appears are not hits: only a new press is.
//
// Edges (fw_gp_input_poll, once a frame): the buttons are compared with the
// previous poll, one event per change, timestamped with the poll's time:
// no double hits (a held button is one press), and every tap that lasts
// one poll or longer is seen. A tap shorter than a frame can fall between
// two polls: that is the limit of reading once a frame (see README).
//
// Triggers: L2 / R2 come in as -1 (released) .. 1 (full), out as 0..1. Some
// drivers report exactly 0 for a trigger never touched since it connected
// (which would read as half pressed); a trigger counts as released until it
// has reported anything other than exactly 0.

#include "midi/gamepad.h"

#define FW_GP_SLOTS 4
#define FW_GP_NAME 128
#define FW_GP_POLL_LOG 512 // poll intervals kept for the timing stats

typedef struct {
    void* ctx;
    int (*available)(void* ctx, int slot);
    int (*name)(void* ctx, int slot, char* buf, int len); // 0, or -1
    int (*button)(void* ctx, int slot, int button);       // FwGpButton: 1 = down
    float (*axis)(void* ctx, int slot, int axis);         // FW_GP_AXIS_*: sticks -1..1 (y down +), triggers -1..1
} FwGamepadApi;

typedef enum {
    FW_GP_STATE_NONE,      // auto, and no controller connected
    FW_GP_STATE_CONNECTED, // reading one
    FW_GP_STATE_MISSING,   // a named one is wanted and isn't connected
} FwGpState;

typedef struct {
    int button; // FwGpButton
    int pressed;
    double time;
} FwGpEdge;

typedef struct {
    FwGamepadApi api;
    char want[FW_GP_NAME]; // "" = auto
    int slot;              // the one being read, -1 = none
    char name[FW_GP_NAME]; // its name
    FwGpState state;
    unsigned held;          // buttons down at the last poll
    float axes[FW_GP_NUM_AXES]; // last poll: sticks raw -1..1, triggers 0..1
    int trigger_live[2];
    unsigned changes;       // bumped when `want` changes (the app saves it)
    unsigned plugs;         // bumped on every connect / disconnect
    // poll timing
    double last_poll;
    float interval_ms[FW_GP_POLL_LOG];
    int n_intervals, next_interval;
} FwGamepadInput;

void fw_gp_input_init(FwGamepadInput* gi, FwGamepadApi api, const char* saved_want);
// Want this controller ("" = auto); takes effect at once.
void fw_gp_input_select(FwGamepadInput* gi, const char* name);
// Read the controller: returns the number of edges written to out (up to max).
int fw_gp_input_poll(FwGamepadInput* gi, double now, FwGpEdge* out, int max);
// The connected controllers' names (for the picker); returns how many.
int fw_gp_input_list(const FwGamepadInput* gi, char names[][FW_GP_NAME], int max);
// "Wireless Controller", "Wireless Controller: not connected", "no controller".
void fw_gp_input_label(const FwGamepadInput* gi, char* buf, int len);

// What OPTIONS / SHARE presses in these edges ask for (releases and held
// buttons do nothing; each switch can be off).
typedef struct {
    int transport; // toggles of the transport
    int record;    // toggles of PADS RECORD
} FwGpActions;
FwGpActions fw_gp_actions(const FwGpEdge* edges, int n, int options_on, int share_on);

// Poll timing over the last FW_GP_POLL_LOG polls, ms: mean, 99th
// percentile, worst. Returns how many intervals that covers.
int fw_gp_input_poll_stats(const FwGamepadInput* gi, float* mean, float* p99, float* worst);

// Press-to-detection delay a button press waits for the next poll, over the
// logged poll times: presses at uniformly random moments (deterministic),
// ms: mean, 99th percentile, worst; returns the spread (worst - best, the
// jitter it adds: the rest of the path - inbox, audio period - is a fixed
// delay). 0 with fewer than two intervals.
float fw_gp_input_press_delay(const FwGamepadInput* gi, float* mean, float* p99, float* worst);

#endif
