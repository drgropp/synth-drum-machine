#ifndef FW_WAV_WRITER_H
#define FW_WAV_WRITER_H
// 24-bit PCM WAV file writer (stereo or mono, any rate). Not real-time: call
// it from a non-audio thread. Float samples are clamped to [-1, 1] and
// converted with TPDF dither (+/-1 LSB triangular), the standard way to
// reduce word length without correlated distortion.

#include <stdint.h>
#include <stdio.h>

#include "dsp/rng.h"

typedef struct {
    FILE* f;
    int channels;
    int sample_rate;
    uint32_t frames;
    int dither;
    FwRng rng;
} FwWavWriter;

// Returns 0 on success.
int fw_wav_open(FwWavWriter* w, const char* path, int sample_rate, int channels);
// Interleaved float frames. Returns 0 on success.
int fw_wav_write(FwWavWriter* w, const float* interleaved, uint32_t frames);
// Patch the header sizes and close. Returns 0 on success.
int fw_wav_close(FwWavWriter* w);

// Float -> signed 24-bit integer, no dither (exposed for tests).
int32_t fw_float_to_s24(float x);

#endif
