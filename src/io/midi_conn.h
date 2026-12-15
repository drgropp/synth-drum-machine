#ifndef FW_MIDI_CONN_H
#define FW_MIDI_CONN_H
// The MIDI input connection: which device the user wants, whether it is
// really open, and keeping it open. Plain C, UI thread, no OS calls: it
// drives the ports through a table of functions (platform/midi_in.c in the
// app, a fake device in the tests).
//
// Devices are tracked by NAME, never by list index (Windows renumbers its
// ports when a device is plugged in or out). The wanted device is what the
// settings file remembers:
//   - connect(name): want it, open it now
//   - disconnect(): want nothing, close
//   - poll(now), once a frame: every FW_MIDI_CONN_POLL_S it lists the ports
//     again; an open device that is gone is closed (unplugged), and a wanted
//     device that isn't open is opened when it can be (plugged back in, or
//     released by the program that had it).
// The label always comes from the real state, never from what was asked.

#define FW_MIDI_CONN_MAX_PORTS 32
#define FW_MIDI_CONN_NAME 128
#define FW_MIDI_CONN_POLL_S 1.0

// What opening a port can say (platform/midi_in.h returns these too).
#define FW_MIDI_OPEN_OK 0
#define FW_MIDI_OPEN_NO_PORT (-1) // no such port (unplugged, bad index)
#define FW_MIDI_OPEN_BUSY (-2)    // present, but another program has it (or its driver is stuck)
#define FW_MIDI_OPEN_FAILED (-3)  // any other driver error

typedef struct {
    void* ctx;
    int (*count)(void* ctx);
    int (*name)(void* ctx, int index, char* buf, int len); // 0, or -1
    int (*open)(void* ctx, int index);                       // FW_MIDI_OPEN_*
    void (*close)(void* ctx);
    int (*lost)(void* ctx); // 1 if the open device reported it went away (may be NULL)
} FwMidiPortApi;

typedef enum {
    FW_MIDI_CONN_NONE,      // nothing wanted, nothing open
    FW_MIDI_CONN_CONNECTED, // the wanted device is open
    FW_MIDI_CONN_MISSING,   // wanted, not plugged in: waiting for it
    FW_MIDI_CONN_BUSY,      // wanted, plugged in, but can't be opened (in use): retrying
    FW_MIDI_CONN_FAILED,    // wanted, plugged in, the driver refused: retrying
} FwMidiConnState;

typedef struct {
    FwMidiPortApi api;
    int n_ports;
    char ports[FW_MIDI_CONN_MAX_PORTS][FW_MIDI_CONN_NAME];
    char want[FW_MIDI_CONN_NAME];   // device to keep connected ("" = none)
    char open[FW_MIDI_CONN_NAME];   // device actually open ("" = none)
    FwMidiConnState state;
    int last_error;                 // FW_MIDI_OPEN_* of the last failed open
    double next_poll;
    unsigned changes;               // bumped whenever want changes (the app saves the settings)
} FwMidiConn;

// List the ports and open `saved` (the remembered device) if it is there.
void fw_midi_conn_init(FwMidiConn* c, FwMidiPortApi api, const char* saved);
void fw_midi_conn_rescan(FwMidiConn* c);
// Want `name` and open it now. Returns FW_MIDI_OPEN_OK or the error (the
// device stays wanted and is retried by poll).
int fw_midi_conn_connect(FwMidiConn* c, const char* name);
void fw_midi_conn_disconnect(FwMidiConn* c);
// Call every frame. Returns 1 if the state changed.
int fw_midi_conn_poll(FwMidiConn* c, double now);
// Close the device (app exit) but keep wanting it.
void fw_midi_conn_shutdown(FwMidiConn* c);

int fw_midi_conn_is_open(const FwMidiConn* c);
// The top-bar label: "AKM320", "AKM320: in use by another program",
// "AKM320: not plugged in", "no MIDI input".
void fw_midi_conn_label(const FwMidiConn* c, char* buf, int len);
// Index of a port by name in the current list, -1 if absent.
int fw_midi_conn_find(const FwMidiConn* c, const char* name);

#endif
