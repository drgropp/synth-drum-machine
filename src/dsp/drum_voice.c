#include "dsp/drum_voice.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/kick.h"
#include "dsp/module.h"
#include "dsp/rng.h"

#define DC_HZ 4.0f
#define VOLTS_TO_UNIT 0.2f

float fw_drum_decay_coeff(float seconds, float sample_rate) {
    if (seconds <= 0.0f) return 0.0f;
    return expf(-6.9077553f / (seconds * sample_rate)); // ln(1000)
}

void fw_drum_host_init(FwDrumHost* h, const FwDrumModel* model, float sample_rate, uint32_t seed) {
    h->model = model;
    h->sample_rate = sample_rate;
    h->oversample = 1;
    h->dc_r = expf(-FW_TWO_PI * DC_HZ / sample_rate);
    fw_ring_init(&h->manual, h->manual_storage, FW_DRUM_MANUAL_CAP, sizeof(FwDrumManualHit));
    atomic_init(&h->hits, 0u);
    for (int i = 0; i < FW_DRUM_VOICES; ++i) model->voice_init(h->slots[i].mem.bytes, fw_seed_mix(seed, (uint32_t)i));
    fw_drum_host_reset(h);
}

void fw_drum_host_reset(FwDrumHost* h) {
    for (int i = 0; i < FW_DRUM_VOICES; ++i) {
        h->slots[i].active = 0;
        h->slots[i].fade = h->slots[i].fade_pos = h->slots[i].fade_step = 0.0f;
    }
    h->trig_high[0] = h->trig_high[1] = 0;
    h->idle_samples = 1 << 20;
    h->dc_x1 = h->dc_y1 = 0.0f;
    fw_os_init(&h->os);
}

static void start_hit(FwDrumHost* h, const FwDrumParams* p, float velocity, int kind) {
    const float fade_step = 1.0f / (FW_DRUM_FADE_MS * 0.001f * h->sample_rate);
    for (int i = 0; i < FW_DRUM_VOICES; ++i)
        if (h->slots[i].active && h->slots[i].fade_step == 0.0f) h->slots[i].fade_step = fade_step;
    int pick = -1;
    for (int i = 0; i < FW_DRUM_VOICES && pick < 0; ++i)
        if (!h->slots[i].active) pick = i;
    if (pick < 0) {
        pick = 0;
        for (int i = 1; i < FW_DRUM_VOICES; ++i)
            if (h->slots[i].fade < h->slots[pick].fade) pick = i;
    }
    FwDrumSlot* s = &h->slots[pick];
    s->active = 1;
    s->kind = kind;
    s->fade = 1.0f;
    s->fade_pos = s->fade_step = 0.0f;
    h->model->voice_trigger(s->mem.bytes, p, fw_clampf(velocity, 0.0f, 1.0f), kind);
    h->idle_samples = 0;
    atomic_fetch_add_explicit(&h->hits, 1u, memory_order_relaxed);
}

static void render_voices(FwDrumHost* h, const FwDrumParams* p, float* dst, int from, int to) {
    const int n = to - from;
    if (n <= 0) return;
    float tmp[FW_BLOCK];
    for (int i = 0; i < FW_DRUM_VOICES; ++i) {
        FwDrumSlot* s = &h->slots[i];
        if (!s->active) continue;
        const int alive = h->model->voice_render(s->mem.bytes, p, tmp, n);
        for (int j = 0; j < n; ++j) {
            dst[from + j] += tmp[j] * s->fade;
            if (s->fade_step > 0.0f) {
                s->fade_pos = fw_minf(s->fade_pos + s->fade_step, 1.0f);
                s->fade = 0.5f + 0.5f * fw_sin2pi(0.25f + 0.5f * s->fade_pos); // cos(pi * pos)
            }
        }
        if (!alive || (s->fade_step > 0.0f && s->fade_pos >= 1.0f)) {
            s->active = 0;
            s->fade = s->fade_pos = s->fade_step = 0.0f;
        }
    }
}

void fw_drum_host_process(FwDrumHost* h, const FwDrumParams* p, const float* const* trig, int n_trig,
                          const float* accent, float acc_amt, FwParam* drive, FwParam* level, float* out, int n) {
    float sum[FW_BLOCK];
    memset(sum, 0, sizeof(float) * (size_t)n);
    FwDrumManualHit mh;
    while (fw_ring_read(&h->manual, &mh, 1) == 1) start_hit(h, p, mh.velocity, mh.kind);
    int seg = 0;
    for (int s = 0; s < n; ++s) {
        for (int t = 0; t < n_trig; ++t) {
            const int high = fw_gate_read(h->trig_high[t], trig[t][s]);
            if (high && !h->trig_high[t]) {
                render_voices(h, p, sum, seg, s);
                seg = s;
                start_hit(h, p, (1.0f - acc_amt) + acc_amt * fw_clampf(accent[s] * 0.1f, 0.0f, 1.0f), t);
            }
            h->trig_high[t] = high;
        }
    }
    render_voices(h, p, sum, seg, n);

    int any = 0;
    for (int i = 0; i < FW_DRUM_VOICES; ++i) any |= h->slots[i].active;
    if (!any) {
        if (h->idle_samples > 4 * FW_OS_TAPS + (int)h->sample_rate) {
            memset(out, 0, sizeof(float) * (size_t)n);
            fw_param_advance(drive, n);
            fw_param_advance(level, n);
            return;
        }
        h->idle_samples += n;
    }
    for (int s = 0; s < n; ++s) {
        const float d = fw_param_next(drive);
        const float lv = fw_param_next(level);
        const float x = sum[s] * VOLTS_TO_UNIT;
        float y;
        if (h->oversample) {
            float up[2];
            fw_os_up(&h->os, x, up);
            up[0] = fw_kick_drive_curve(up[0], d);
            up[1] = fw_kick_drive_curve(up[1], d);
            y = fw_os_down(&h->os, up);
        } else {
            y = fw_kick_drive_curve(x, d);
        }
        float hp = y - h->dc_x1 + h->dc_r * h->dc_y1;
        if (fabsf(hp) < 1e-20f) hp = 0.0f;
        h->dc_x1 = y;
        h->dc_y1 = hp;
        out[s] = hp * (1.0f / VOLTS_TO_UNIT) * lv;
    }
}

void fw_drum_host_trigger(FwDrumHost* h, float velocity, int kind) {
    const FwDrumManualHit mh = {velocity, kind};
    fw_ring_write(&h->manual, &mh, 1);
}

void fw_drum_host_hit(FwDrumHost* h, const FwDrumParams* p, float velocity, int kind) { start_hit(h, p, velocity, kind); }

unsigned fw_drum_host_hits(const FwDrumHost* h) { return atomic_load_explicit(&((FwDrumHost*)h)->hits, memory_order_relaxed); }
