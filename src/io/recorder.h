#ifndef FW_RECORDER_H
#define FW_RECORDER_H
// Recorder: real-time-safe capture of the stereo output to a WAV file.
//
//   audio thread : fw_recorder_push()  - if armed, copy frames into a
//                                        lock-free ring (never blocks)
//   UI thread    : fw_recorder_start() / fw_recorder_pump() (each frame) /
//                  fw_recorder_stop()  - drain the ring and write the file
//
// The ring holds ~5 s of audio, so a UI hitch never loses samples; if it
// ever does overflow, the lost frames are counted (fw_recorder_dropped).

#include <stdatomic.h>
#include <stdint.h>

#include "dsp/spsc_ring.h"
#include "io/wav_writer.h"

#define FW_REC_RING_FRAMES (1u << 18) // 262144 frames ~ 5.5 s at 48 kHz

typedef struct {
    FwRing ring; // items: one stereo frame (2 floats)
    float storage[FW_REC_RING_FRAMES * 2];
    atomic_int armed;
    FwWavWriter wav;
    int sample_rate;
    char path[512];
    uint32_t dropped_at_start;
} FwRecorder;

void fw_recorder_init(FwRecorder* r, int sample_rate);

// UI thread. Returns 0 on success (file opened, recording armed).
int fw_recorder_start(FwRecorder* r, const char* path);
// UI thread: write whatever is waiting. Call regularly while recording.
void fw_recorder_pump(FwRecorder* r);
// UI thread: disarm, flush, finalize the file. Returns 0 on success.
int fw_recorder_stop(FwRecorder* r);

int fw_recorder_is_recording(const FwRecorder* r);
double fw_recorder_seconds(const FwRecorder* r);
uint32_t fw_recorder_dropped(const FwRecorder* r);

// Audio thread: interleaved stereo frames.
void fw_recorder_push(FwRecorder* r, const float* interleaved, int frames);

// Build "dir/fernwire-YYYYMMDD-HHMMSS.wav" from the local time and make sure
// the directory exists. Returns 0 on success.
int fw_recorder_make_path(char* out, int outlen, const char* dir);

#endif
