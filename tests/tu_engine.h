#ifndef FW_TU_ENGINE_H
#define FW_TU_ENGINE_H
// Test helpers for whole-engine tests: an engine running the built-in
// default patch, modules looked up by label, MIDI routed directly.

#include "engine/engine.h"
#include "engine/patch_file.h"

// (Re)initialise e with the built-in default patch and adopt its plan.
// (Re)initialise e with the milestone 1-3 patch (fw_classic_patch_text):
// MIDI keyboard -> saw voice, MIDI kick. Most engine tests play this one.
void tu_engine_classic(FwEngine* e, int sample_rate);
// ... with the built-in default patch (the milestone 5 beat).
void tu_engine_default(FwEngine* e, int sample_rate);
// (Re)initialise e with an empty patch.
void tu_engine_empty(FwEngine* e, int sample_rate);
// Render 0 frames: the audio side adopts a pending plan.
void tu_adopt(FwEngine* e);
// Module / id by label (first match); NULL / -1 if none.
FwModule* tu_mod(FwEngine* e, const char* label);
int tu_id(FwEngine* e, const char* label);
// Route one message as the engine would between blocks.
void tu_route(FwEngine* e, FwMidiMsg msg);
// Set a param by name, snapped (no glide). Returns 0 or -1.
int tu_set(FwModule* m, const char* param, float value);

#endif
