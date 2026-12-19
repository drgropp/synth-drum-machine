#ifndef FW_MIDI_SETTINGS_H
#define FW_MIDI_SETTINGS_H
// Settings of this computer, as a plain text file ('#' = comment):
//
//   device Some MIDI Keyboard     # MIDI input to reconnect at start ("" = none)
//   quality HIGH                  # ECO or HIGH (dsp/quality.h); none: HIGH
//   gamepad Wireless Controller   # the game controller GAMEPAD reads ("" = auto)
//   window 208 151 1184 681 0     # the app window: x y width height maximized
//   on_top 1                      # ON TOP: above other windows
//
// Everything about the sound - channels, the kick note, the clock source and
// MIDI-learn mappings - lives in the patch file now (engine/patch_file.h).
// Lines left over from milestone 3 (synth_channel, map ...) are ignored.

#define FW_MIDI_SETTINGS_FILE "fernwire-midi.txt"

// Returns 0 on success, -1 if the file can't be written. quality: "ECO" /
// "HIGH", or NULL for no quality line. Lines of other keys (gamepad) are
// kept as they were.
int fw_midi_settings_save(const char* path, const char* device, const char* quality);

// One `key value` line: read it (0, or -1 if the file or the line is
// missing: buf ""), or set it (the other lines kept; 0, or -1).
int fw_settings_get(const char* path, const char* key, char* buf, int len);
int fw_settings_set(const char* path, const char* key, const char* value);

// Returns 0, or -1 if the file can't be read (device / quality then left as
// they are). device receives the saved device name ("" if none); quality
// (may be NULL) the quality word, or "" if the file has none.
int fw_midi_settings_load(const char* path, char* device, int device_len, char* quality, int quality_len);

#endif
