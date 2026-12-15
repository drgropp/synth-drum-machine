// Audio output with a private copy of miniaudio.
//
// raylib already compiles miniaudio into libraylib.a and exports its symbols.
// A second ordinary copy would clash at link time, and calling raylib's copy
// would tie us to raylib's private build options. So this file compiles its
// own copy (from the header raylib ships) with MA_API defined as `static`:
// every miniaudio function has internal linkage, nothing is exported, nothing
// clashes. The one exported global miniaudio has outside MA_API, its atomic
// fallback spinlock, gets a private name.
#define ma_atomic_global_lock fernwire_ma_atomic_global_lock

#define MA_API static
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_JACK
#define MA_COINIT_VALUE 2 // apartment-threaded, the same as raylib's copy

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#pragma GCC diagnostic ignored "-Wdiscarded-qualifiers"
#endif
#include "miniaudio.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "platform/audio_out.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "platform/clock.h"

#if defined(__SSE__) || defined(__x86_64__)
#include <pmmintrin.h>
#include <xmmintrin.h>
#define HAVE_SSE_DENORMAL_CONTROL 1
#endif

static ma_device g_device;
static int g_running = 0;
static FwRenderFn g_fn = NULL;
static void* g_user = NULL;
static char g_desc[256] = "no audio device";
static double g_load_avg = 0.0;       // audio thread only
static atomic_uint g_load_bits;       // float bits of g_load_avg
static atomic_uint g_peak_bits;       // float bits, max since the last read
static float g_latency_ms = 0.0f;
static int g_period = 0;

static uint32_t f2u(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static float u2f(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static void data_callback(ma_device* dev, void* out, const void* in, ma_uint32 frames) {
    (void)in;
#ifdef HAVE_SSE_DENORMAL_CONTROL
    // Flush denormals to zero on the audio thread: decaying filter and
    // envelope tails must never fall into slow denormal arithmetic.
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
#endif
    const double t0 = fw_time_now();
    g_fn(g_user, (float*)out, (int)frames);
    const double load = (fw_time_now() - t0) * (double)dev->sampleRate / (double)(frames ? frames : 1);
    g_load_avg += (load - g_load_avg) * 0.05; // ~20 callbacks
    atomic_store_explicit(&g_load_bits, f2u((float)g_load_avg), memory_order_relaxed);
    // (one writer: the audio thread; the UI resets the peak)
    if ((float)load > u2f(atomic_load_explicit(&g_peak_bits, memory_order_relaxed)))
        atomic_store_explicit(&g_peak_bits, f2u((float)load), memory_order_relaxed);
}

void fw_audio_load(float* avg, float* peak) {
    *avg = u2f(atomic_load_explicit(&g_load_bits, memory_order_relaxed));
    *peak = u2f(atomic_exchange_explicit(&g_peak_bits, 0u, memory_order_relaxed));
}

float fw_audio_latency_ms(void) { return g_running ? g_latency_ms : 0.0f; }
int fw_audio_period_frames(void) { return g_running ? g_period : 0; }

int fw_audio_start(int sample_rate, int period_frames, FwRenderFn fn, void* user) {
    if (g_running) return -1;
    g_fn = fn;
    g_user = user;

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = (ma_uint32)sample_rate;
    cfg.periodSizeInFrames = (ma_uint32)period_frames;
    cfg.performanceProfile = ma_performance_profile_low_latency;
    cfg.noPreSilencedOutputBuffer = MA_TRUE; // we write every sample
    cfg.noClip = MA_TRUE;                    // our own limiter does that
    cfg.dataCallback = data_callback;

    if (ma_device_init(NULL, &cfg, &g_device) != MA_SUCCESS) {
        snprintf(g_desc, sizeof g_desc, "audio device failed to open");
        return -1;
    }
    if (ma_device_start(&g_device) != MA_SUCCESS) {
        ma_device_uninit(&g_device);
        snprintf(g_desc, sizeof g_desc, "audio device failed to start");
        return -1;
    }
    g_running = 1;
    g_period = (int)g_device.playback.internalPeriodSizeInFrames;
    g_latency_ms = 1000.0f * (float)(g_device.playback.internalPeriodSizeInFrames * g_device.playback.internalPeriods) /
                   (float)g_device.sampleRate;
    snprintf(g_desc, sizeof g_desc, "%.200s | %u Hz | %u-frame period", g_device.playback.name,
             (unsigned)g_device.sampleRate, (unsigned)g_device.playback.internalPeriodSizeInFrames);
    return 0;
}

void fw_audio_stop(void) {
    if (!g_running) return;
    ma_device_uninit(&g_device); // stops and joins the audio thread
    g_running = 0;
}

const char* fw_audio_description(void) { return g_desc; }
