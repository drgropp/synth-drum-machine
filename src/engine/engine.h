#ifndef FW_ENGINE_H
#define FW_ENGINE_H
// Engine: the patch plus the recorder, behind one audio callback.
// Shared by the app (UI thread) and the audio device (audio thread).
// No UI or audio-device code: testable offline.

#include "dsp/patch.h"
#include "io/recorder.h"

#define FW_SAMPLE_RATE 48000

typedef struct {
    FwPatch patch;
    FwRecorder rec;
} FwEngine;

void fw_engine_init(FwEngine* e, int sample_rate);

// Audio callback body: render interleaved stereo and feed the recorder.
void fw_engine_render(void* engine, float* interleaved, int frames);

#endif
