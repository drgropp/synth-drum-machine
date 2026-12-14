#include "io/midi_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char* trim(char* s) {
    while (*s == ' ' || *s == '\t') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = '\0';
    return s;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

int fw_midi_settings_save(const char* path, const FwMidiRouter* r, const FwRack* rack, const char* device) {
    FILE* f = fopen(path, "w");
    if (!f) return -1;
    FwMidiRouter* rr = (FwMidiRouter*)r;
    fprintf(f, "# Fernwire MIDI settings (plain text; edit freely, '#' = comment)\n");
    fprintf(f, "device %s\n", device ? device : "");
    fprintf(f, "synth_channel %d    # 0 = omni\n", atomic_load(&rr->cfg.synth_channel));
    fprintf(f, "kick_channel %d     # 0 = omni\n", atomic_load(&rr->cfg.kick_channel));
    fprintf(f, "kick_note %d\n", atomic_load(&rr->cfg.kick_note));
    fprintf(f, "clock_source %s\n", atomic_load(&rr->cfg.clock_source) == FW_CLOCK_SRC_MIDI ? "midi" : "internal");
    fprintf(f, "# MIDI learn: map <channel> <cc> <module> / <param>\n");
    for (int mi = 0; mi < rack->count; ++mi) {
        const FwModule* m = rack->modules[mi];
        for (int pi = 0; pi < m->cls->n_params; ++pi) {
            int ch, cc;
            if (fw_learn_get(&r->learn, fw_learn_slot(mi, pi), &ch, &cc))
                fprintf(f, "map %d %d %s / %s\n", ch, cc, m->label, m->params[pi].desc->name);
        }
    }
    return fclose(f) == 0 ? 0 : -1;
}

static int find_module(const FwRack* rack, const char* label) {
    for (int i = 0; i < rack->count; ++i)
        if (strcmp(rack->modules[i]->label, label) == 0) return i;
    return -1;
}

int fw_midi_settings_load(const char* path, FwMidiRouter* r, const FwRack* rack, char* device, int device_len) {
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    if (device && device_len > 0) device[0] = '\0';
    fw_learn_clear_all(&r->learn);
    int maps = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char* s = trim(line);
        if (!*s) continue;
        char* rest = s;
        while (*rest && *rest != ' ' && *rest != '\t') ++rest;
        if (*rest) *rest++ = '\0';
        rest = trim(rest);
        const int num = atoi(rest);
        if (strcmp(s, "device") == 0) {
            if (device && device_len > 0) snprintf(device, (size_t)device_len, "%s", rest);
        } else if (strcmp(s, "synth_channel") == 0) {
            atomic_store(&r->cfg.synth_channel, clampi(num, 0, 16));
        } else if (strcmp(s, "kick_channel") == 0) {
            atomic_store(&r->cfg.kick_channel, clampi(num, 0, 16));
        } else if (strcmp(s, "kick_note") == 0) {
            atomic_store(&r->cfg.kick_note, clampi(num, 0, 127));
        } else if (strcmp(s, "clock_source") == 0) {
            atomic_store(&r->cfg.clock_source, strcmp(rest, "internal") == 0 ? FW_CLOCK_SRC_INTERNAL : FW_CLOCK_SRC_MIDI);
        } else if (strcmp(s, "map") == 0) {
            int ch = 0, cc = -1, used = 0;
            if (sscanf(rest, "%d %d %n", &ch, &cc, &used) < 2 || used <= 0) continue;
            char* names = rest + used;
            char* slash = strstr(names, " / ");
            if (!slash) continue;
            *slash = '\0';
            const char* mod_name = trim(names);
            const char* param_name = trim(slash + 3);
            const int mi = find_module(rack, mod_name);
            if (mi < 0) continue;
            const int pi = fw_find_param(rack->modules[mi], param_name);
            if (pi < 0 || ch < 1 || ch > 16 || cc < 0 || cc > 127) continue;
            fw_learn_set(&r->learn, fw_learn_slot(mi, pi), ch, cc);
            ++maps;
        }
    }
    fclose(f);
    return maps;
}
