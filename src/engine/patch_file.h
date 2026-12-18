#ifndef FW_PATCH_FILE_H
#define FW_PATCH_FILE_H
// Patch files (.fwp): plain text, one item per line, '#' starts a comment,
// "double quotes" around names with spaces.
//
//   fernwire-patch 2
//   module <id> <TYPE> <x> <y> "<label>" [seed=<hex>]   # x = HP column, y = rack row
//   param  <id> "<PARAM>" <value>
//   cable  <from id> <output> <to id> <input>
//   map    <channel> <cc> <id> "<PARAM>"          # MIDI learn
//   data   <id> <first> <hex word> ...             # module data (steps, scales), 8 words a line
//
// Values are in the param's own units (Hz, s, ...), as shown on the knob.
// Loading is forgiving: unknown or broken lines are skipped and counted,
// params out of range are clamped, cables to unknown modules or ports are
// dropped, and a missing header is tolerated. Only text with nothing
// recognisable in it is refused (the current patch then stays).
//
// Loading replaces the whole patch (modules, cables, MIDI mappings) and the
// engine crossfades from the old sound to the new one. UI thread only.

#include "engine/engine.h"

#define FW_PATCH_VERSION 3 // 3: ANALOG knobs (6a); 2: x / y are the rack position (HP column, row); 1: 4a pixel positions
// A patch older than 3 has no ANALOG lines: it loads with every ANALOG at 0
// (exact, as it was made), not at the knob's default.
#define FW_PATCH_DIR "patches"
#define FW_PATCH_DEFAULT_FILE "patches/default.fwp"

typedef struct {
    int version;   // from the header, 0 if it was missing
    int modules, params, cables, maps; // applied
    int skipped;   // lines not understood or not applicable
    int first_bad; // line number of the first skipped line, 0 = none
    char problem[160]; // what was wrong with it
} FwPatchLoadInfo;

// 0 on success, -1 if the text is not a patch at all (nothing changes).
int fw_patch_load_text(FwEngine* e, const char* text, FwPatchLoadInfo* info);
// -1 also if the file can't be read.
int fw_patch_load_file(FwEngine* e, const char* path, FwPatchLoadInfo* info);

// The current patch as text (fw_alloc'd: release with fw_free). NULL if out of memory.
char* fw_patch_save_text(const FwEngine* e);
// Writes path (through a temporary file, so a failed save never leaves a
// half-written patch). 0, or -1.
int fw_patch_save_file(const FwEngine* e, const char* path);

// The built-in default patch (the milestone 5 beat), used when
// patches/default.fwp is missing or unreadable.
extern const char* const fw_default_patch_text;
int fw_patch_load_default(FwEngine* e);
// The milestone 1-3 patch (MIDI keyboard -> saw voice, MIDI kick): the
// reference the null tests and the MIDI tests play.
extern const char* const fw_classic_patch_text;
int fw_patch_load_classic(FwEngine* e);
// patches/keys-and-drums.fwp built in: the beat's drums, the bass voice
// played by a MIDI keyboard.
extern const char* const fw_keys_drums_patch_text;
#define FW_PATCH_KEYS_DRUMS_FILE "patches/keys-and-drums.fwp"
// Milestone 6a's demo: a hard-sync lead (VCO -> VCO sync swept by an LFO ->
// LADDER -> VCA), played from MIDI.
extern const char* const fw_sync_lead_patch_text;
extern const char* const fw_poly_pad_patch_text;
extern const char* const fw_unison_lead_patch_text;
// The built-in patches, for the LOAD dialog: 0 = default, 1 = keys and
// drums, 2 = sync lead.
int fw_patch_builtin_count(void);
const char* fw_patch_builtin_name(int i); // NULL if out of range
const char* fw_patch_builtin_text(int i);

#endif
