#ifndef FW_QUANTIZER_H
#define FW_QUANTIZER_H
// QUANTIZER: snaps a pitch CV (1 V/oct, 0 V = C4) to the nearest note of a
// scale (dsp/scale.h) on ROOT (C .. B), then adds TRANSPOSE in scale steps.
//
//   inputs : in (pitch), trig (optional: when patched, the output only
//            changes on its rising edges, like a sample & hold)
//   outputs: out (pitch), changed (2 ms trigger whenever the note changes)
//
// Tuning (milestone 8), the tuning input (the global tuning, or a TUNING
// module patched in) and NOTES:
//   SCALE  : the module's own scale, as before, its ROOT at concert A of
//            the tuning (12-TET at A = 440: exactly as before);
//   TUNING : the notes of the tuning itself (every key it maps); TRANSPOSE
//            moves by keys, ROOT is not used.
//
// A little hysteresis (FW_QUANT_HYST_CENTS) keeps a CV sitting between two
// notes from chattering. The scale is in the module's data words (saved in
// the patch); the audio thread takes a consistent copy of them whenever they
// change (seqlock, dsp/module.h), so loading a scale while it plays is safe.

#include <stdint.h>

#include "dsp/module.h"
#include "dsp/scale.h"

#define FW_QUANT_HYST_CENTS 12.0f

enum { FW_QUANT_IN, FW_QUANT_IN_TRIG, FW_QUANT_IN_TUNING, FW_QUANT_NUM_IN };
enum { FW_QUANT_OUT, FW_QUANT_OUT_CHANGED, FW_QUANT_NUM_OUT };
enum { FW_QUANT_P_ROOT, FW_QUANT_P_TRANSPOSE, FW_QUANT_P_NOTES, FW_QUANT_NUM_PARAMS };
enum { FW_QUANT_NOTES_SCALE, FW_QUANT_NOTES_TUNING };

typedef struct {
    FwModule m;
    atomic_uint data[FW_SCALE_WORDS]; // the scale (see dsp/scale.h)
    FwScale scale;                    // audio thread's copy
    unsigned seen_seq;                // data_seq of that copy
    // Poly (7a): one quantizer per channel of in / trig.
    struct FwQuantVoice {
        int have_note;
        int64_t note;     // current note index (fw_scale_quantize)
        float note_cents; // its pitch, before TRANSPOSE
        float out_v;
        int trig_high, changed_left;
    } v[FW_MAX_CHANNELS];
    int n_ch;
    int by_tuning;           // NOTES = TUNING (with a tuning that has notes)
    unsigned tuning_version; // ... of that tuning
    float poly[FW_QUANT_NUM_OUT][FW_MAX_CHANNELS - 1][FW_BLOCK];
} FwQuantizer;

extern const FwModuleClass fw_quantizer_class;

void fw_quantizer_init(FwQuantizer* q, const char* label, float sample_rate);

// UI thread: load a scale into the module (one data write).
void fw_quantizer_set_scale(FwQuantizer* q, const FwScale* s);
// Any thread: the scale in the data words (0, or -1 if invalid).
int fw_quantizer_get_scale(const FwQuantizer* q, FwScale* s);

#endif
