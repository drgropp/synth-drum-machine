#ifndef FW_AUDIO_OUT_H
#define FW_AUDIO_OUT_H
// Audio output device (miniaudio, WASAPI on Windows). Runs the render
// callback on miniaudio's own high-priority audio thread: 32-bit float,
// stereo, interleaved, at the requested sample rate.

typedef void (*FwRenderFn)(void* user, float* interleaved, int frames);

// Returns 0 on success. Only one device at a time.
int fw_audio_start(int sample_rate, int period_frames, FwRenderFn fn, void* user);
void fw_audio_stop(void);

// Description of the opened device (name, rate, period) for the UI.
const char* fw_audio_description(void);

// Audio thread load: render time / period time, smoothed (avg) and the
// highest since the last call (peak, read and reset). 0..1+ (1 = 100%).
void fw_audio_load(float* avg, float* peak);
// Output latency of the device buffer (period x periods), in ms; 0 if closed.
float fw_audio_latency_ms(void);
// Period size actually used, in frames; 0 if closed.
int fw_audio_period_frames(void);

#endif
