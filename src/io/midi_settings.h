#ifndef FW_MIDI_SETTINGS_H
#define FW_MIDI_SETTINGS_H
// MIDI settings and MIDI-learn mappings as a plain text file, one setting
// per line, '#' starts a comment:
//
//   device Some MIDI Keyboard     # input to reconnect at start ("" = none)
//   synth_channel 1               # 0 = omni
//   kick_channel 10
//   kick_note 36
//   clock_source midi             # midi | internal
//   map 1 74 VCF / CUTOFF         # map <channel> <cc> <module> / <param>
//
// Mappings name the module and param, not slot numbers, so the file keeps
// working when panels are added. Unknown lines and unknown knobs are
// skipped; out-of-range numbers are clamped.

#include "dsp/rack.h"
#include "midi/midi_router.h"

#define FW_MIDI_SETTINGS_FILE "fernwire-midi.txt"

// Returns 0 on success, -1 if the file can't be written.
int fw_midi_settings_save(const char* path, const FwMidiRouter* r, const FwRack* rack, const char* device);

// Returns the number of mappings loaded, or -1 if the file can't be read
// (settings then stay as they are). Loading replaces all mappings.
// device receives the saved device name ("" if none).
int fw_midi_settings_load(const char* path, FwMidiRouter* r, const FwRack* rack, char* device, int device_len);

#endif
