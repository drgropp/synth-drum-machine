#include "io/wav_writer.h"

#include <math.h>
#include <string.h>

#define S24_MAX 8388607
#define S24_MIN (-8388608)
#define HEADER_BYTES 44

static void put_u16(unsigned char* p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)(v >> 8);
}

static void put_u32(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFF);
    p[1] = (unsigned char)((v >> 8) & 0xFF);
    p[2] = (unsigned char)((v >> 16) & 0xFF);
    p[3] = (unsigned char)(v >> 24);
}

static void build_header(unsigned char h[HEADER_BYTES], int sample_rate, int channels, uint32_t frames) {
    const uint32_t block_align = (uint32_t)channels * 3u;
    const uint32_t data_bytes = frames * block_align;
    memcpy(h, "RIFF", 4);
    put_u32(h + 4, 36u + data_bytes);
    memcpy(h + 8, "WAVE", 4);
    memcpy(h + 12, "fmt ", 4);
    put_u32(h + 16, 16u);
    put_u16(h + 20, 1u); // PCM
    put_u16(h + 22, (uint16_t)channels);
    put_u32(h + 24, (uint32_t)sample_rate);
    put_u32(h + 28, (uint32_t)sample_rate * block_align);
    put_u16(h + 32, (uint16_t)block_align);
    put_u16(h + 34, 24u);
    memcpy(h + 36, "data", 4);
    put_u32(h + 40, data_bytes);
}

int32_t fw_float_to_s24(float x) {
    if (!(x == x)) x = 0.0f; // NaN -> silence
    double v = (double)x * 8388608.0;
    v = floor(v + 0.5);
    if (v > S24_MAX) v = S24_MAX;
    if (v < S24_MIN) v = S24_MIN;
    return (int32_t)v;
}

int fw_wav_open(FwWavWriter* w, const char* path, int sample_rate, int channels) {
    memset(w, 0, sizeof *w);
    if (channels < 1 || channels > 8 || sample_rate <= 0) return -1;
    w->f = fopen(path, "wb");
    if (!w->f) return -1;
    w->channels = channels;
    w->sample_rate = sample_rate;
    w->dither = 1;
    fw_rng_seed(&w->rng, 0xD17E5u);
    unsigned char h[HEADER_BYTES];
    build_header(h, sample_rate, channels, 0);
    if (fwrite(h, 1, HEADER_BYTES, w->f) != HEADER_BYTES) {
        fclose(w->f);
        w->f = NULL;
        return -1;
    }
    return 0;
}

int fw_wav_write(FwWavWriter* w, const float* in, uint32_t frames) {
    if (!w->f) return -1;
    unsigned char buf[3 * 512];
    const uint32_t total = frames * (uint32_t)w->channels;
    uint32_t done = 0;
    while (done < total) {
        uint32_t k = total - done;
        if (k > 512) k = 512;
        for (uint32_t i = 0; i < k; ++i) {
            float x = in[done + i];
            if (!(x == x)) x = 0.0f;
            if (x > 1.0f) x = 1.0f;
            if (x < -1.0f) x = -1.0f;
            if (w->dither) {
                // TPDF: sum of two uniform [-0.5, 0.5) LSB values.
                const float lsb = 1.0f / 8388608.0f;
                x += (fw_rng_unit(&w->rng) - fw_rng_unit(&w->rng)) * lsb;
            }
            const int32_t s = fw_float_to_s24(x);
            const uint32_t u = (uint32_t)s;
            buf[3 * i] = (unsigned char)(u & 0xFF);
            buf[3 * i + 1] = (unsigned char)((u >> 8) & 0xFF);
            buf[3 * i + 2] = (unsigned char)((u >> 16) & 0xFF);
        }
        if (fwrite(buf, 3, k, w->f) != k) return -1;
        done += k;
    }
    w->frames += frames;
    return 0;
}

int fw_wav_close(FwWavWriter* w) {
    if (!w->f) return -1;
    int rc = 0;
    // RIFF chunks must have even length: 24-bit mono with an odd frame count
    // needs a pad byte.
    const uint32_t data_bytes = w->frames * (uint32_t)w->channels * 3u;
    if (data_bytes & 1u) {
        unsigned char z = 0;
        if (fwrite(&z, 1, 1, w->f) != 1) rc = -1;
    }
    unsigned char h[HEADER_BYTES];
    build_header(h, w->sample_rate, w->channels, w->frames);
    if (data_bytes & 1u) put_u32(h + 4, 36u + data_bytes + 1u);
    if (fseek(w->f, 0, SEEK_SET) != 0 || fwrite(h, 1, HEADER_BYTES, w->f) != HEADER_BYTES) rc = -1;
    if (fclose(w->f) != 0) rc = -1;
    w->f = NULL;
    return rc;
}
