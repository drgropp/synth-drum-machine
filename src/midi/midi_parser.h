#ifndef FW_MIDI_PARSER_H
#define FW_MIDI_PARSER_H
// MIDI byte-stream parser. Pure C17, one instance per input stream.
//
//   - Running status: data bytes after a channel message reuse its status.
//   - Realtime bytes (0xF8..0xFF) may appear anywhere, even inside another
//     message or a sysex; they are emitted at once and disturb nothing.
//     Active sensing (0xFE), reset (0xFF) and the undefined 0xF9/0xFD are
//     dropped.
//   - Sysex (0xF0 ... 0xF7) is skipped whole, however long. Any status byte
//     other than realtime also ends it (as the spec allows).
//   - System common (0xF1..0xF6) cancels running status.
//   - Stray data bytes with no status are ignored.

#include <stdint.h>

#include "midi/midi.h"

typedef struct {
    uint8_t status;  // status of the message being collected (or running status)
    uint8_t data[2];
    int need, have;
    int in_sysex;
} FwMidiParser;

void fw_midi_parser_reset(FwMidiParser* p);

// Feed one byte. Returns 1 and fills *out when it completes a message.
int fw_midi_parse_byte(FwMidiParser* p, uint8_t byte, FwMidiMsg* out);

// Feed a Windows-style packed short message (status in the low byte, then
// data 1, data 2). Handles packed running status too. Returns the number
// of messages written to out (0..2).
int fw_midi_parse_packed(FwMidiParser* p, uint32_t packed, FwMidiMsg out[2]);

#endif
