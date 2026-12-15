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

// Parse scale text. 0 on success, else -1 with a reason in err.
// `fallback_name` names the scale if its description is empty (e.g. the file name).
int fw_scale_parse(const char* text, const char* fallback_name, FwScale* out, char* err, int errlen);
// Read and parse a file.
int fw_scale_load_file(const char* path, FwScale* out, char* err, int errlen);

#endif
