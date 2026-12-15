// WAV writer, recorder, and the full patch / engine (integration).

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine/engine.h"
#include "io/recorder.h"
#include "io/wav_writer.h"
#include "test.h"
#include "test_util.h"
#include "tu_engine.h"
#include "dsp/output.h"
#include "midi/midi_cv.h"

#define SR 48000

static uint32_t rd_u32(const unsigned char* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd_u16(const unsigned char* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static int32_t rd_s24(const unsigned char* p) {
    int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
    if (v & 0x800000) v -= 0x1000000;
    return v;
}

static long read_file(const char* path, unsigned char** out) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = (unsigned char*)malloc((size_t)n);
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) n = -1;
    fclose(f);
    return n;
}

void test_wav_writer(void) {
    CHECK(fw_float_to_s24(0.0f) == 0);
    CHECK(fw_float_to_s24(1.0f) == 8388607);
    CHECK(fw_float_to_s24(-1.0f) == -8388608);
    CHECK(fw_float_to_s24(0.5f) == 4194304);
    CHECK(fw_float_to_s24(3.0f) == 8388607);

    const char* path = "build/test_stereo.wav";
    FwWavWriter w;
    CHECK(fw_wav_open(&w, path, SR, 2) == 0);
    w.dither = 0; // exact values for checking
    float frames[2 * 100];
    for (int i = 0; i < 100; ++i) {
        frames[2 * i] = (float)i / 100.0f;
        frames[2 * i + 1] = -(float)i / 100.0f;
    }
    CHECK(fw_wav_write(&w, frames, 60) == 0);
    CHECK(fw_wav_write(&w, frames + 120, 40) == 0);
    CHECK(fw_wav_close(&w) == 0);

    unsigned char* d = NULL;
    long n = read_file(path, &d);
    CHECK(n == 44 + 100 * 6);
    if (n == 44 + 100 * 6) {
        CHECK(memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WAVE", 4) == 0);
        CHECK(rd_u32(d + 4) == (uint32_t)(n - 8));
        CHECK(rd_u16(d + 20) == 1);  // PCM
        CHECK(rd_u16(d + 22) == 2);  // stereo
        CHECK(rd_u32(d + 24) == SR); // rate
        CHECK(rd_u32(d + 28) == SR * 6);
        CHECK(rd_u16(d + 32) == 6);
        CHECK(rd_u16(d + 34) == 24);
        CHECK(memcmp(d + 36, "data", 4) == 0 && rd_u32(d + 40) == 600);
        CHECK(rd_s24(d + 44 + 6 * 50) == fw_float_to_s24(0.5f));
        CHECK(rd_s24(d + 44 + 6 * 50 + 3) == fw_float_to_s24(-0.5f));
        CHECK(rd_s24(d + 44 + 6 * 99) == fw_float_to_s24(0.99f));
    }
    free(d);

    // Mono with an odd frame count gets a RIFF pad byte.
    CHECK(fw_wav_open(&w, "build/test_mono.wav", SR, 1) == 0);
    CHECK(fw_wav_write(&w, frames, 3) == 0);
    CHECK(fw_wav_close(&w) == 0);
    n = read_file("build/test_mono.wav", &d);
    CHECK(n == 44 + 9 + 1);
    if (n > 44) {
        CHECK(rd_u32(d + 40) == 9);
        CHECK(rd_u32(d + 4) == 36 + 9 + 1);
    }
    free(d);

    // Dither stays within +/-1 LSB of the exact value.
    CHECK(fw_wav_open(&w, "build/test_dither.wav", SR, 1) == 0);
    float half[64];
    for (int i = 0; i < 64; ++i) half[i] = 0.25f;
    fw_wav_write(&w, half, 64);
    fw_wav_close(&w);
    n = read_file("build/test_dither.wav", &d);
    int ok = n == 44 + 64 * 3;
    for (int i = 0; ok && i < 64; ++i) ok = abs(rd_s24(d + 44 + 3 * i) - 2097152) <= 1;
    CHECK(ok);
    free(d);
}

static FwRecorder g_rec; // ~2 MB: keep off the stack

void test_recorder(void) {
    fw_recorder_init(&g_rec, SR);
    float buf[2 * 256];
    for (int i = 0; i < 256; ++i) buf[2 * i] = buf[2 * i + 1] = 0.1f;

    // Not armed: pushes are ignored.
    fw_recorder_push(&g_rec, buf, 256);
    CHECK(fw_ring_available(&g_rec.ring) == 0);

    CHECK(fw_recorder_start(&g_rec, "build/test_rec.wav") == 0);
    CHECK(fw_recorder_is_recording(&g_rec));
    for (int b = 0; b < 100; ++b) {
        fw_recorder_push(&g_rec, buf, 256); // "audio thread"
        if (b % 10 == 0) fw_recorder_pump(&g_rec); // "UI thread"
    }
    CHECK(fw_recorder_stop(&g_rec) == 0);
    CHECK(!fw_recorder_is_recording(&g_rec));
    CHECK(fw_recorder_dropped(&g_rec) == 0);
    CHECK_NEAR(fw_recorder_seconds(&g_rec), 25600.0 / SR, 1e-9);

    unsigned char* d = NULL;
    long n = read_file("build/test_rec.wav", &d);
    CHECK(n == 44 + 25600 * 6);
    free(d);

    char path[256];
    CHECK(fw_recorder_make_path(path, sizeof path, "build/recordings") == 0);
    CHECK(strstr(path, "build/recordings/fernwire-") == path);
    CHECK(strstr(path, ".wav") != NULL);
}

static FwEngine g_engine;

void test_patch_integration(void) {
    tu_engine_default(&g_engine, SR);
    FwMidiCv* kb = (FwMidiCv*)tu_mod(&g_engine, "KEYBOARD");
    FwOutput* out = (FwOutput*)tu_mod(&g_engine, "OUTPUT");
    const int n = SR / 2;
    float* st = (float*)malloc(sizeof(float) * 2 * n);

    // Silence until a key is played.
    fw_engine_render(&g_engine, st, n);
    CHECK(tu_peak(st, 2 * n) < 1e-6f);

    // Play C4: sound, bounded, finite, both channels.
    fw_midi_cv_note_on(kb, 60, 1.0f);
    fw_engine_render(&g_engine, st, n);
    CHECK(tu_all_finite(st, 2 * n));
    CHECK(tu_peak(st, 2 * n) > 0.05f);
    CHECK(tu_peak(st, 2 * n) <= 1.0f);
    CHECK(st[2 * 1000] == st[2 * 1000 + 1]);
    float pl, pr, pre;
    fw_output_take_peaks(out, &pl, &pr, &pre);
    CHECK(pl > 0.05f && pl <= 1.0f);

    // Release: decays to silence after the release time (0.3 s).
    fw_midi_cv_note_off(kb, 60);
    fw_engine_render(&g_engine, st, n);
    fw_engine_render(&g_engine, st, n);
    CHECK(tu_peak(st + n, n) < 1e-3f);

    // Record a phrase through the engine; the WAV gets every frame.
    CHECK(fw_recorder_start(&g_engine.rec, "build/test_patch.wav") == 0);
    fw_midi_cv_note_on(kb, 55, 1.0f);
    fw_engine_render(&g_engine, st, 4800);
    fw_midi_cv_note_on(kb, 67, 1.0f);
    fw_engine_render(&g_engine, st, 4800);
    fw_midi_cv_all_off(kb);
    fw_engine_render(&g_engine, st, 4800);
    CHECK(fw_recorder_stop(&g_engine.rec) == 0);
    unsigned char* d = NULL;
    long len = read_file("build/test_patch.wav", &d);
    CHECK(len == 44 + 14400 * 6);
    free(d);
    free(st);
}
