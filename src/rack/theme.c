#include "rack/theme.h"

#include <ctype.h>
#include <string.h>

#include "io/midi_settings.h"

static const char* const k_names[RK_THEME_COUNT] = {"ANALOG", "FLAT"};

const char* rk_theme_name(RkTheme t) { return t >= 0 && t < RK_THEME_COUNT ? k_names[t] : k_names[RK_THEME_DEFAULT]; }

RkTheme rk_theme_parse(const char* s) {
    if (!s) return RK_THEME_DEFAULT;
    while (*s == ' ' || *s == '\t') ++s;
    for (int t = 0; t < RK_THEME_COUNT; ++t) {
        const char* n = k_names[t];
        size_t i = 0;
        while (n[i] && toupper((unsigned char)s[i]) == n[i]) ++i;
        if (!n[i] && (s[i] == '\0' || s[i] == ' ' || s[i] == '\r' || s[i] == '\n' || s[i] == '\t')) return (RkTheme)t;
    }
    return RK_THEME_DEFAULT;
}

RkTheme rk_theme_next(RkTheme t) { return (RkTheme)(((int)t + 1) % RK_THEME_COUNT); }

RkTheme rk_theme_load(const char* path) {
    char buf[32];
    if (!path || fw_settings_get(path, RK_THEME_KEY, buf, sizeof buf) != 0) return RK_THEME_DEFAULT;
    return rk_theme_parse(buf);
}

int rk_theme_save(const char* path, RkTheme t) { return path ? fw_settings_set(path, RK_THEME_KEY, rk_theme_name(t)) : -1; }

// Painted-panel accents: warm for sound sources, green for filters, amber
// for modulation, rose for drums, blue for effects, steel for utilities,
// brass for instruments.
static const uint32_t k_family_color[FW_FAM_COUNT] = {
    [FW_FAM_AUTO] = 0xA9AFB6,       [FW_FAM_OSC] = 0xE2734E,     [FW_FAM_FILTER] = 0x6DBE8C,
    [FW_FAM_ENV] = 0xE6B44C,        [FW_FAM_DRUM] = 0xD9577F,    [FW_FAM_FX] = 0x5FA4DA,
    [FW_FAM_UTILITY] = 0xA9AFB6,    [FW_FAM_INSTRUMENT] = 0xC89B5A,
};
static const char* const k_family_name[FW_FAM_COUNT] = {
    [FW_FAM_AUTO] = "UTILITY",  [FW_FAM_OSC] = "OSCILLATOR", [FW_FAM_FILTER] = "FILTER", [FW_FAM_ENV] = "MODULATION",
    [FW_FAM_DRUM] = "DRUM",     [FW_FAM_FX] = "EFFECT",      [FW_FAM_UTILITY] = "UTILITY", [FW_FAM_INSTRUMENT] = "INSTRUMENT",
};

uint32_t rk_family_color(FwFamily f) { return f >= 0 && f < FW_FAM_COUNT ? k_family_color[f] : k_family_color[FW_FAM_UTILITY]; }
const char* rk_family_name(FwFamily f) { return f >= 0 && f < FW_FAM_COUNT ? k_family_name[f] : k_family_name[FW_FAM_UTILITY]; }

uint32_t rk_theme_accent(RkTheme th, const FwModuleType* t) {
    return th == RK_THEME_FLAT ? t->color : rk_family_color(fw_family_of(t));
}
