#include "io/recorder.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#define MAKE_DIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MAKE_DIR(p) mkdir(p, 0755)
#endif

void fw_recorder_init(FwRecorder* r, int sample_rate) {
    fw_ring_init(&r->ring, r->storage, FW_REC_RING_FRAMES, 2 * sizeof(float));
    atomic_init(&r->armed, 0);
    memset(&r->wav, 0, sizeof r->wav);
    r->sample_rate = sample_rate;
    r->path[0] = '\0';
    r->dropped_at_start = 0;
}

int fw_recorder_start(FwRecorder* r, const char* path) {
    if (fw_recorder_is_recording(r)) return -1;
    if (fw_wav_open(&r->wav, path, r->sample_rate, 2) != 0) return -1;
    snprintf(r->path, sizeof r->path, "%s", path);
    fw_ring_discard(&r->ring); // stale frames from a previous take
    r->dropped_at_start = fw_ring_dropped(&r->ring);
    atomic_store_explicit(&r->armed, 1, memory_order_release);
    return 0;
}

void fw_recorder_pump(FwRecorder* r) {
    if (!r->wav.f) return;
    float buf[2 * 1024];
    uint32_t k;
    while ((k = fw_ring_read(&r->ring, buf, 1024)) > 0) fw_wav_write(&r->wav, buf, k);
}

int fw_recorder_stop(FwRecorder* r) {
    if (!r->wav.f) return -1;
    atomic_store_explicit(&r->armed, 0, memory_order_release);
    // Frames pushed before the disarm was seen are already in the ring;
    // anything that slips in later is discarded by the next start.
    fw_recorder_pump(r);
    return fw_wav_close(&r->wav);
}

int fw_recorder_is_recording(const FwRecorder* r) {
    return atomic_load_explicit(&((FwRecorder*)r)->armed, memory_order_acquire) != 0;
}

double fw_recorder_seconds(const FwRecorder* r) {
    return r->sample_rate > 0 ? (double)r->wav.frames / r->sample_rate : 0.0;
}

uint32_t fw_recorder_dropped(const FwRecorder* r) { return fw_ring_dropped(&r->ring) - r->dropped_at_start; }

void fw_recorder_push(FwRecorder* r, const float* interleaved, int frames) {
    if (!atomic_load_explicit(&r->armed, memory_order_acquire)) return;
    fw_ring_write(&r->ring, interleaved, (uint32_t)frames);
}

int fw_recorder_make_path(char* out, int outlen, const char* dir) {
    MAKE_DIR(dir); // fine if it already exists
    time_t now = time(NULL);
    struct tm* t = localtime(&now);
    if (!t) return -1;
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", t);
    int n = snprintf(out, (size_t)outlen, "%s/fernwire-%s.wav", dir, stamp);
    return (n > 0 && n < outlen) ? 0 : -1;
}
