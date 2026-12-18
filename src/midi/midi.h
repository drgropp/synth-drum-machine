#ifndef FW_MIDI_H
#define FW_MIDI_H
// MIDI messages: the shared types, decoding, constructors and a text
// description for the monitor. Pure C17: no I/O, no allocation, no locks.
//
// Conventions: channels are 1..16 in the API (0 = omni where a setting
// allows it), note 60 = C4 = 0 V on the keyboard.

#include <stdint.h>

// One complete message. len = total bytes (1..3); status >= 0x80.
typedef struct FwMidiMsg {
    uint8_t status, d1, d2, len;
} FwMidiMsg;

// Where an event came from (each source has its own lock-free queue). The
// game controller (midi/gamepad.h) rides the same timed path as MIDI, in
// its own queue, so it can move to a thread of its own later.
enum { FW_MIDI_SRC_DEVICE = 0, FW_MIDI_SRC_UI = 1, FW_MIDI_SRC_GAMEPAD = 2, FW_MIDI_NUM_SRC };

// Game-controller button events travel as this status byte (0xF4 is
// undefined in MIDI, so no device sends it); see midi/gamepad.h.
#define FW_GAMEPAD_STATUS 0xF4

typedef enum {
    FW_MIDI_EV_OTHER,     // anything we don't act on (program change, song position...)
    FW_MIDI_EV_NOTE_ON,   // velocity 1..127
    FW_MIDI_EV_NOTE_OFF,  // includes note-on with velocity 0
    FW_MIDI_EV_CC,
    FW_MIDI_EV_BEND,
    FW_MIDI_EV_CLOCK,     // 0xF8, 24 per quarter note
    FW_MIDI_EV_START,     // 0xFA
    FW_MIDI_EV_CONTINUE,  // 0xFB
    FW_MIDI_EV_STOP,      // 0xFC
} FwMidiEvType;

typedef struct {
    FwMidiEvType type;
    int channel; // 1..16, 0 for system messages
    int a;       // note or controller number
    int b;       // velocity or controller value
    float bend;  // pitch bend, -1..+1 (0 = centre)
} FwMidiEvent;

// Data bytes that follow a status byte: 0, 1 or 2. -1 for 0xF0 (sysex).
int fw_midi_data_len(uint8_t status);

FwMidiEvent fw_midi_decode(FwMidiMsg m);

// Constructors (channel 1..16, values clamped to 7 bits).
FwMidiMsg fw_midi_note_on(int channel, int note, int velocity);
FwMidiMsg fw_midi_note_off(int channel, int note);
FwMidiMsg fw_midi_cc(int channel, int cc, int value);
FwMidiMsg fw_midi_bend(int channel, float amount); // -1..+1
FwMidiMsg fw_midi_system(uint8_t status);          // 0xF8, 0xFA, 0xFB, 0xFC...

// "C4", "F#2" (60 = C4).
void fw_midi_note_name(int note, char* buf, int len);
// One line for the MIDI monitor, e.g. "ch1  Note On  C4  100".
void fw_midi_describe(FwMidiMsg m, char* buf, int len);

#endif
