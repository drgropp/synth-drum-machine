#ifndef FW_PLATFORM_MIDI_IN_H
#define FW_PLATFORM_MIDI_IN_H
// MIDI device ports. This header is platform-neutral; midi_in.c holds the
// backends (Windows: WinMM midiIn*, no extra libraries; others: none yet -
// an ALSA backend slots in behind the same functions).
//
// Port listing takes a direction so MIDI out (milestone 7) can share it;
// for now only inputs exist (out lists 0 ports).
//
// One input is open at a time. Its messages are parsed (running status,
// sysex skipped - see midi/midi_parser.h), stamped with fw_time_now() time
// and handed to the callback on the driver's thread. The callback must be
// lock-free (it pushes into the engine's SPSC inbox).
//
// The last input port is always the built-in "Fernwire test player": a
// 4-bar loop at 118 BPM (clock, Start, bass, mod wheel, bend, kick notes,
// sysex) streamed as raw bytes through the same parser, so the MIDI path
// can be tested without any MIDI hardware.

#include "io/midi_conn.h" // FW_MIDI_OPEN_* results
#include "midi/midi.h"

typedef enum { FW_MIDI_DIR_IN, FW_MIDI_DIR_OUT } FwMidiDir;

#define FW_MIDI_TEST_PLAYER_NAME "Fernwire test player (built-in)"

typedef void (*FwMidiInFn)(void* user, double time, FwMidiMsg msg);

// Ports are listed fresh on every call (rescan = call again).
int fw_midi_port_count(FwMidiDir dir);
// Port name into buf. Returns 0, or -1 for a bad index.
int fw_midi_port_name(FwMidiDir dir, int index, char* buf, int len);

// Open input port `index` (closing any open one). Returns FW_MIDI_OPEN_OK,
// or why not: FW_MIDI_OPEN_NO_PORT, FW_MIDI_OPEN_BUSY (another program has
// it - WinMM inputs are exclusive - or its driver is stuck: replugging
// clears that), FW_MIDI_OPEN_FAILED. fw_midi_in_error() is the raw code.
int fw_midi_in_open(int index, FwMidiInFn fn, void* user);
int fw_midi_in_error(void);
// 1 once the open device reported that it went away (unplugged).
int fw_midi_in_lost(void);
void fw_midi_in_close(void);
int fw_midi_in_is_open(void);
const char* fw_midi_in_name(void);  // "" when closed
unsigned fw_midi_in_received(void); // messages since open (activity light)

#endif
