#ifndef FW_PATHS_H
#define FW_PATHS_H
// Per-user settings folder, the same for every copy of the exe (so a new
// build in another folder still finds the MIDI device): %APPDATA%/Fernwire/
// on Windows, ~/.config/fernwire/ elsewhere. Created if missing. Writes it
// with a trailing separator; returns 0, or -1 (buf then "").
int fw_user_config_dir(char* buf, int len);
#endif
