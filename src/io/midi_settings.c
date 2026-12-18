#include "io/midi_settings.h"

#include <stdio.h>
#include <string.h>

static char* trim(char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = '\0';
    return s;
}

#define KEEP_MAX 8

static int key_is(const char* s, const char* key) {
    const size_t k = strlen(key);
    return strncmp(s, key, k) == 0 && (s[k] == ' ' || s[k] == '\t' || s[k] == '\0');
}

// The key lines of the file other than device / quality / `skip`.
static int other_lines(const char* path, const char* skip, char keep[KEEP_MAX][512]) {
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    int n = 0;
    char line[512];
    while (fgets(line, sizeof line, f) && n < KEEP_MAX) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* s = trim(line);
        if (!*s || key_is(s, "device") || key_is(s, "quality") || (skip && key_is(s, skip))) continue;
        snprintf(keep[n++], 512, "%s", s);
    }
    fclose(f);
    return n;
}

static int write_all(const char* path, const char* device, const char* quality, char keep[KEEP_MAX][512], int n_keep) {
    FILE* f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# Fernwire settings of this computer (plain text; edit freely, '#' = comment)\n");
    fprintf(f, "# Channels, notes and MIDI-learn mappings are saved in the patch.\n");
    fprintf(f, "device %s\n", device ? device : "");
    if (quality && quality[0])
        fprintf(f, "# quality: ECO (2x oversampling, lighter) or HIGH (4x, less aliasing)\nquality %s\n", quality);
    for (int i = 0; i < n_keep; ++i) fprintf(f, "%s\n", keep[i]);
    return fclose(f) == 0 ? 0 : -1;
}

int fw_midi_settings_save(const char* path, const char* device, const char* quality) {
    char keep[KEEP_MAX][512];
    const int n = other_lines(path, NULL, keep);
    return write_all(path, device, quality, keep, n);
}

int fw_settings_get(const char* path, const char* key, char* buf, int len) {
    if (len > 0) buf[0] = '\0';
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    int found = -1;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* s = trim(line);
        if (key_is(s, key)) {
            snprintf(buf, (size_t)len, "%s", trim(s + strlen(key)));
            found = 0;
        }
    }
    fclose(f);
    return found;
}

int fw_settings_set(const char* path, const char* key, const char* value) {
    char device[256] = "", quality[32] = "";
    fw_midi_settings_load(path, device, sizeof device, quality, sizeof quality);
    char keep[KEEP_MAX][512];
    int n = other_lines(path, key, keep);
    if (n < KEEP_MAX) snprintf(keep[n++], 512, "%s %s", key, value ? value : "");
    return write_all(path, device, quality, keep, n);
}

int fw_midi_settings_load(const char* path, char* device, int device_len, char* quality, int quality_len) {
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    if (device && device_len > 0) device[0] = '\0';
    if (quality && quality_len > 0) quality[0] = '\0';
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* s = trim(line);
        if (strncmp(s, "device", 6) == 0 && (s[6] == ' ' || s[6] == '\t' || s[6] == '\0') && device && device_len > 0)
            snprintf(device, (size_t)device_len, "%s", trim(s + 6));
        else if (strncmp(s, "quality", 7) == 0 && (s[7] == ' ' || s[7] == '\t') && quality && quality_len > 0)
            snprintf(quality, (size_t)quality_len, "%s", trim(s + 7));
    }
    fclose(f);
    return 0;
}
