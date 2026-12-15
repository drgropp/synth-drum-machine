#ifndef FW_MIDI_SETTINGS_H
#define FW_MIDI_SETTINGS_H
// MIDI settings of this computer, as a plain text file ('#' = comment):
//
//   device Some MIDI Keyboard     # input to reconnect at start ("" = none)
//
// Everything about the sound - channels, the kick note, the clock source and
// MIDI-learn mappings - lives in the patch file now (engine/patch_file.h).
// Lines left over from milestone 3 (synth_channel, map ...) are ignored.

#define FW_MIDI_SETTINGS_FILE "fernwire-midi.txt"

// Returns 0 on success, -1 if the file can't be written.
int fw_midi_settings_save(const char* path, const char* device);

// Returns 0, or -1 if the file can't be read (device then left as it is).
// device receives the saved device name ("" if none).
int fw_midi_settings_load(const char* path, char* device, int device_len);

#endif
