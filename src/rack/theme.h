#ifndef FW_RACK_THEME_H
#define FW_RACK_THEME_H
// The rack's look (milestone 10), drawing-free: which theme, its name in
// the settings file and the top bar, and the ANALOG theme's accent colour
// per panel family (engine/registry.h).
//
// ANALOG (the default): hardware faceplates, knobs with skirts, metal jacks,
// rails. FLAT: the look before milestone 10. The theme is the settings
// file's "theme" value; a missing or unknown value means the default.

#include <stdint.h>

#include "engine/registry.h"

typedef enum { RK_THEME_ANALOG, RK_THEME_FLAT, RK_THEME_COUNT } RkTheme;
#define RK_THEME_DEFAULT RK_THEME_ANALOG
#define RK_THEME_KEY "theme" // in the settings file

const char* rk_theme_name(RkTheme t);  // "ANALOG", "FLAT"
RkTheme rk_theme_parse(const char* s); // a name, any case; NULL / unknown = the default
RkTheme rk_theme_next(RkTheme t);      // the top bar's THEME button

// The settings file (io/midi_settings.h): read (the default if it isn't
// there) and write. Returns 0 on success.
RkTheme rk_theme_load(const char* settings_path);
int rk_theme_save(const char* settings_path, RkTheme t);

// ANALOG: the accent colour of a family (0xRRGGBB) and its name.
uint32_t rk_family_color(FwFamily f);
const char* rk_family_name(FwFamily f);
// The accent a panel of type t is drawn with in theme th (FLAT: the
// registry's own colour).
uint32_t rk_theme_accent(RkTheme th, const FwModuleType* t);

#endif
