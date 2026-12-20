#ifndef FW_SCALE_FILE_H
#define FW_SCALE_FILE_H
// Scale files: plain text in the Scala (.scl) format, the common format for
// tunings:
//
//   ! comment lines start with '!'
//   Dorian mode            <- description (the scale's name if it has one)
//   7                      <- number of pitches that follow
//   200.0                  <- a pitch in cents (has a '.') ...
//   300.
//   4/3                    <- ... or a ratio (a/b, or a whole number)
//   ...
//   2/1                    <- the last pitch is the period (usually 2/1)
//
// The root (0 cents) is implied. Text after a pitch on its line is ignored.

#include "dsp/scale.h"
#include "dsp/tuning.h"

// Parse scale text. 0 on success, else -1 with a reason in err.
// `fallback_name` names the scale if its description is empty (e.g. the file name).
int fw_scale_parse(const char* text, const char* fallback_name, FwScale* out, char* err, int errlen);
// Read and parse a file.
int fw_scale_load_file(const char* path, FwScale* out, char* err, int errlen);

// Keyboard mappings: the Scala .kbm format (dsp/tuning.h, FwKbm):
//
//   ! comment lines start with '!'
//   12        <- size of the pattern (0 = linear: every key the next degree)
//   0         <- first key that plays
//   127       <- last key that plays
//   60        <- middle key: degree 0
//   69        <- reference key ...
//   440.0     <- ... and the frequency it sounds
//   12        <- the degree one repeat of the pattern moves by (the "formal octave")
//   0         <- then one line per pattern key: its degree, or x (unmapped);
//   x            fewer lines than the size leave the rest unmapped
//   ...
//
// Text after a number on its line is ignored.
int fw_kbm_parse(const char* text, const char* name, FwKbm* out, char* err, int errlen);
int fw_kbm_load_file(const char* path, FwKbm* out, char* err, int errlen);

#endif
