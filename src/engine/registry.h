#ifndef FW_REGISTRY_H
#define FW_REGISTRY_H
// Module registry: every module type the patch engine can create, by name
// (the name in patch files, e.g. "VCO"). A type knows how to create and
// destroy an instance, its ports and params (through its class), and how to
// show it (category, colour, default label). Creation allocates, so it runs
// on the UI thread only.

#include <stdint.h>

#include "dsp/module.h"
#include "engine/panel.h"

typedef enum {
    FW_CAT_MIDI,
    FW_CAT_SOURCE,
    FW_CAT_SHAPE, // filters, amps, mixers
    FW_CAT_MOD,   // envelopes, clocks, LFOs
    FW_CAT_SEQ,   // sequencers
    FW_CAT_DRUM,
    FW_CAT_INSTRUMENT, // playable instruments (EPIANO ...)
    FW_CAT_FX,         // effects: DELAY, CHORUS, REVERB, DRIVE
    FW_CAT_POLY,       // polyphony utilities: MERGE, SPLIT, POLY SUM
    FW_CAT_OUT,
} FwCategory;

typedef struct {
    const char* name;         // type name, = cls->name
    const FwModuleClass* cls;
    int size;                 // bytes of the module struct
    void (*init)(FwModule* m, const char* label, float sample_rate, uint32_t seed);
    uint32_t default_seed;    // 0 = the type uses no randomness
    FwCategory category;
    uint32_t color;           // 0xRRGGBB panel accent
    const char* default_label;
    const char* blurb;        // one line, for the UI
    const FwPanelLayout* panel; // how it looks in the rack (engine/panels.c)
} FwModuleType;

int fw_registry_count(void);
const FwModuleType* fw_registry_at(int i);
const FwModuleType* fw_registry_find(const char* name); // NULL if unknown

// Instruments: the module types the top bar's PLAY chooses between, in
// registry order (SYNTH = MIDI-CV first). A type is one if its class has an
// instrument name, so a new instrument module joins the list by itself.
int fw_instrument_count(void);
const FwModuleType* fw_instrument_at(int i);
int fw_instrument_index(const FwModuleClass* cls); // -1 if not an instrument
const FwModuleType* fw_instrument_find(const char* name); // by instrument name ("EPIANO"), NULL if none

// UI thread. label must outlive the module (it is not copied).
FwModule* fw_module_create(const FwModuleType* t, const char* label, float sample_rate, uint32_t seed);
void fw_module_destroy(FwModule* m);

#endif
