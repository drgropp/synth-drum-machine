#ifndef FW_TUNING_MOD_H
#define FW_TUNING_MOD_H
// TUNING: a tuning of its own for the modules it is patched into.
//
// Its "tuning" output, patched into a module's "tuning" input (MIDI-CV,
// EPIANO, STEP SEQ, QUANTIZER, FREE PITCH, PITCH READOUT), makes that module
// play in this tuning instead of the global one (the top bar's TUNING).
// The cable itself carries 0 V: the module reads the tuning from the TUNING
// module (fw_tuning_of), so it works over any cable, feedback or not.
//
//   params : A (concert pitch, Hz), ROOT (C .. B: the key of degree 0),
//            JI (adaptive just intonation)
//   data   : the scale and the keyboard mapping (dsp/tuning.h words),
//            saved in the patch and undone like any edit
//
// The table is built on the audio thread when the words or the knobs
// change; the modules it is patched into read it on the same thread.

#include "dsp/module.h"
#include "dsp/tuning.h"

enum { FW_TUN_NUM_IN = 0 };
enum { FW_TUN_OUT, FW_TUN_NUM_OUT };
enum { FW_TUN_P_A, FW_TUN_P_ROOT, FW_TUN_P_JI, FW_TUN_NUM_PARAMS };

typedef struct {
    FwModule m;
    atomic_uint data[FW_TUNING_WORDS];
    FwTuning table;     // audio thread
    unsigned seen_seq;  // data_seq of the words it was built from
    float seen_a;
    int seen_root, seen_ji;
    FwScale scale;      // (audio thread: the words, decoded)
    FwKbm kbm;
    int has_kbm;
} FwTuningMod;

extern const FwModuleClass fw_tuning_class;

void fw_tuning_mod_init(FwTuningMod* t, const char* label, float sample_rate);

// UI thread: set the scale / mapping (kbm NULL: none), one data write each.
void fw_tuning_mod_set(FwTuningMod* t, const FwScale* s, const FwKbm* kbm);
// Any thread: the spec the words and knobs (their targets) describe.
void fw_tuning_mod_spec(const FwTuningMod* t, FwTuningSpec* s);

// Audio thread, in process(): the tuning for a module's tuning input: the
// TUNING module patched into it, else the global tuning.
const FwTuning* fw_tuning_of(const FwModule* m, int input);

#endif
