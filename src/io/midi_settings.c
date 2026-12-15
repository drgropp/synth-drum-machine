#include "io/midi_settings.h"

#include <stdio.h>
#include <string.h>

static char* trim(char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = '\0';
    return s;
}

int fw_midi_settings_save(const char* path, const char* device) {
    FILE* f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# Fernwire MIDI settings (plain text; edit freely, '#' = comment)\n");
    fprintf(f, "# Channels, notes and MIDI-learn mappings are saved in the patch.\n");
    fprintf(f, "device %s\n", device ? device : "");
    return fclose(f) == 0 ? 0 : -1;
}

int fw_midi_settings_load(const char* path, char* device, int device_len) {
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    if (device && device_len > 0) device[0] = '\0';
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* s = trim(line);
        if (strncmp(s, "device", 6) == 0 && (s[6] == ' ' || s[6] == '\t' || s[6] == '\0') && device && device_len > 0)
            snprintf(device, (size_t)device_len, "%s", trim(s + 6));
    }
    fclose(f);
    return 0;
}
