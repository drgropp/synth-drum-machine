#ifndef FW_TUNING_H
#define FW_TUNING_H
// Tuning (milestone 8): which pitch each MIDI key plays.
//
// A tuning is a scale (dsp/scale.h, from a Scala .scl file: degrees in
// cents and a period) laid on the keyboard by a keyboard mapping (a Scala
// .kbm file, optional), at a reference pitch:
//
//   - no mapping: every key is the next degree, the ROOT key (C4 + root
//     semitones) plays degree 0 at its usual pitch at concert A = a_hz (so a
//     12-note scale keeps C4 where it was; a 19-note one has 19 keys per
//     octave from there);
//   - a mapping (FwKbm, the .kbm fields): a pattern of `size` keys, each a
//     degree or unmapped ('x': the key plays nothing), repeating every
//     `size` keys by `octave_degree` degrees; keys outside first..last play
//     nothing; `middle` (+ root) plays degree 0; `ref_key` sounds `ref_hz`
//     (times a_hz / 440, so concert A still moves everything).
//
// The built table (FwTuning) holds every key's pitch in volts (1 V/oct,
// 0 V = C4 at 261.626 Hz, the VCO's), its degree, and the mapped keys
// sorted by pitch (for snapping to the tuning: QUANTIZER, FREE PITCH).
//
// 12-TET at A = 440 with no mapping is "standard": its volts are exactly
// (key - 60) / 12, the formula used before tuning existed, so every patch
// made before milestone 8 renders bit for bit as it did.
//
// The global tuning (the top bar's TUNING) is one per process, like the
// quality setting: the UI thread sets it (fw_tuning_set_global), the audio
// thread reads it (fw_tuning_global). A TUNING module patched into a
// module's tuning input overrides it for that module (dsp/tuning_mod.h).
//
// Adaptive just intonation (fw_ji_offsets): for the notes of a held chord,
// how far (cents) to move each so its intervals become pure ratios.

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/scale.h"

#define FW_TUNING_KEYS 128
#define FW_KBM_MAX 128
#define FW_TUNING_A_MIN 380.0f // the reference pitch range (Hz)
#define FW_TUNING_A_MAX 500.0f

typedef struct {
    int size;                // keys in the repeating pattern; 0 = linear (every key the next degree)
    int first, last;         // the keys that play at all
    int middle;              // the key of degree 0
    int ref_key;             // this key sounds ref_hz
    float ref_hz;
    int octave_degree;       // degrees one repeat of the pattern moves by (0 = the scale's size)
    int8_t map[FW_KBM_MAX];  // degree of each pattern key, -1 = unmapped
    char name[FW_SCALE_NAME];
} FwKbm;

typedef struct {
    FwScale scale;
    int has_kbm;
    FwKbm kbm;
    float a_hz;   // concert A, Hz
    int root;     // 0..11: the key of degree 0 is C4 + root (with a mapping: its middle + root)
    int adaptive; // adaptive just intonation
} FwTuningSpec;

typedef struct {
    float volts[FW_TUNING_KEYS];         // each key's pitch, 1 V/oct
    signed char degree[FW_TUNING_KEYS];  // its degree 0..n-1, -1 = unmapped
    int standard;                        // 12-TET, A = 440, no mapping: volts = (key - 60) / 12 exactly
    int adaptive;                        // adaptive JI on
    int n_sorted;                        // mapped keys ...
    float sorted_v[FW_TUNING_KEYS];      // ... their pitches, ascending
    unsigned char sorted_key[FW_TUNING_KEYS];
    int middle;                          // the key of degree 0
    float a_hz;                          // concert A it was built at
    FwScale scale;
    unsigned version;                    // unique per build (process-wide): tells copies they are stale
} FwTuning;

// The 12-TET, A = 440, root C spec (named "12-TET").
void fw_tuning_spec_default(FwTuningSpec* s);
// 1 if it builds a standard tuning with JI off (what a patch needn't save).
int fw_tuning_spec_is_default(const FwTuningSpec* s);
// 1 if the scale is 12 equal steps of 100 cents in 1200.
int fw_scale_is_12tet(const FwScale* s);
// The identity mapping (.kbm with nothing in it): linear, keys 0..127,
// middle 60, A4 = 440 Hz.
void fw_kbm_default(FwKbm* k);

// Build the table (any thread: plain arithmetic, no allocation).
void fw_tuning_build(const FwTuningSpec* s, FwTuning* t);

static inline int fw_tuning_mapped(const FwTuning* t, int key) {
    return key >= 0 && key < FW_TUNING_KEYS && t->degree[key] >= 0;
}
// The mapped key whose pitch is nearest `volts`; its pitch (and the key in
// *key if given). With nothing mapped: volts itself, key -1.
float fw_tuning_nearest(const FwTuning* t, float volts, int* key);
// Cents (1200 / octave) of a pitch in volts above a key's pitch.
static inline float fw_tuning_cents_from(const FwTuning* t, int key, float volts) {
    return (volts - t->volts[key]) * 1200.0f;
}

// The scale and mapping as data words (the TUNING module's, and the patch
// file's tuning lines): words 0..FW_SCALE_WORDS-1 are the scale exactly as
// QUANTIZER keeps it (dsp/scale.h), then the mapping:
//   word 42      : has_kbm | size << 8 | octave_degree << 16
//   word 43      : first | last << 8 | middle << 16 | ref_key << 24
//   word 44      : ref_hz, float bits
//   words 45..76 : the pattern, one byte per key (0xFF = unmapped), 4 per word
//   words 77..84 : the mapping's name, 32 bytes
#define FW_TUNING_WORDS (FW_SCALE_WORDS + 3 + FW_KBM_MAX / 4 + FW_SCALE_NAME / 4)
void fw_tuning_to_words(const FwScale* s, const FwKbm* kbm, uint32_t* w); // kbm NULL: none
// 0, or -1 if the words don't make a scale (a bad mapping is dropped: *has_kbm 0).
int fw_tuning_from_words(const uint32_t* w, FwScale* s, int* has_kbm, FwKbm* kbm);

// --- the global tuning ---
// UI thread: set it (built here and handed to the audio thread).
void fw_tuning_set_global(const FwTuningSpec* s);
// UI thread: what was set last (the default until then), and its table.
const FwTuningSpec* fw_tuning_global_spec(void);
const FwTuning* fw_tuning_global_ui(void);
// Audio thread (and single-threaded tests): the table, taking a new one
// the UI set (a seqlock copy, only when it changed).
const FwTuning* fw_tuning_global(void);

// --- a module's own copy of the key pitches (MIDI note -> volts) ---
// Notes arrive between blocks, so the instruments keep the few things
// they need from their tuning in a copy refreshed in process().
typedef struct {
    float volts[FW_TUNING_KEYS];
    signed char degree[FW_TUNING_KEYS];
    int standard, adaptive;
    unsigned version;
} FwTuningKeys;
void fw_tuning_keys_init(FwTuningKeys* k); // standard
// Copy from t if it changed; 1 if it did.
int fw_tuning_keys_take(FwTuningKeys* k, const FwTuning* t);

// --- adaptive just intonation ---
#define FW_JI_TOL_CENTS 25.0f // an interval further than this from every pure ratio is left alone
#define FW_JI_GLIDE_MS 60.0f  // held notes glide to their new place (no jumps)
// Pitches (cents) of the n notes of a chord -> each note's correction
// (cents): the intervals from the chord's root (the note that makes the
// simplest ratios with the others) become pure 5-limit ratios (1/1, 16/15,
// 9/8, 6/5, 5/4, 4/3, 45/32, 3/2, 8/5, 5/3, 9/5, 15/8, 2/1), corrections
// centred so the chord as a whole doesn't drift.
void fw_ji_offsets(const float* cents, int n, float* out);

#endif
