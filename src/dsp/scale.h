#ifndef FW_SCALE_H
#define FW_SCALE_H
// Scales for the QUANTIZER: up to FW_SCALE_MAX degrees, in cents above the
// root, within a period (1200 cents = an octave; Scala files may use other
// periods). Degree 0 is always 0 (the root itself).
//
// A scale lives in the quantizer's data words (dsp/module.h), so it is saved
// in the patch and undone like any edit:
//   word 0        : number of degrees n (1..FW_SCALE_MAX)
//   word 1        : period, float bits (cents)
//   words 2..33   : degrees, float bits (cents)
//   words 34..41  : name, 32 bytes, NUL-padded, 4 per word (little end first)

#include <stdint.h>

#define FW_SCALE_MAX 32
#define FW_SCALE_NAME 32
#define FW_SCALE_WORDS (2 + FW_SCALE_MAX + FW_SCALE_NAME / 4)

typedef struct {
    int n;
    float period;            // cents
    float deg[FW_SCALE_MAX]; // ascending, deg[0] = 0, all < period
    char name[FW_SCALE_NAME];
} FwScale;

// Built-in scales: chromatic, major, minor, major pentatonic, minor pentatonic.
int fw_scale_builtin_count(void);
const FwScale* fw_scale_builtin(int i);

void fw_scale_to_words(const FwScale* s, uint32_t* w);   // FW_SCALE_WORDS words
int fw_scale_from_words(const uint32_t* w, FwScale* s);  // 0, or -1 if the words don't make a scale

// Nearest scale pitch to `cents` (above C4), with the scale's degree 0 on
// `root_cents`. *index (if given) gets a number that is the same for the
// same note and different for neighbours (period * n + degree).
float fw_scale_quantize(const FwScale* s, float root_cents, float cents, int64_t* index);
// The pitch (cents above C4) of note `index` (as above).
float fw_scale_pitch(const FwScale* s, float root_cents, int64_t index);

#endif
