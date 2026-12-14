#ifndef FW_PLATFORM_CLOCK_H
#define FW_PLATFORM_CLOCK_H
// One monotonic clock for every timestamp in the app (MIDI driver thread,
// UI thread, audio callback). Seconds since an arbitrary start.

double fw_time_now(void);

#endif
