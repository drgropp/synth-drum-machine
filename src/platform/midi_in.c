#include "platform/midi_in.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "midi/midi_demo.h"
#include "midi/midi_parser.h"
#include "platform/clock.h"

// Shared state of the one open input.
static struct {
    int open;
    char name[128];
    FwMidiInFn fn;
    void* user;
    FwMidiParser parser; // used only on the input's own thread
    atomic_uint received;
    atomic_int lost;
    int error; // raw driver code of the last failed open
} g_in;

static void deliver(double t, const FwMidiMsg* m, int n) {
    for (int i = 0; i < n; ++i) g_in.fn(g_in.user, t, m[i]);
    atomic_fetch_add_explicit(&g_in.received, (unsigned)n, memory_order_relaxed);
}

// Feed raw bytes (the test player) through the parser.
static void deliver_bytes(double t, const uint8_t* b, int n) {
    for (int i = 0; i < n; ++i) {
        FwMidiMsg m;
        if (fw_midi_parse_byte(&g_in.parser, b[i], &m)) deliver(t, &m, 1);
    }
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

static HMIDIIN g_handle;
static double g_start_time; // fw_time_now() at midiInStart (driver stamps are ms since then)

// Test player thread.
static HANDLE g_player;
static atomic_int g_player_stop;

static int device_count(void) { return (int)midiInGetNumDevs(); }

int fw_midi_port_count(FwMidiDir dir) { return dir == FW_MIDI_DIR_IN ? device_count() + 1 : 0; }

int fw_midi_port_name(FwMidiDir dir, int index, char* buf, int len) {
    if (dir != FW_MIDI_DIR_IN || index < 0 || len <= 0) return -1;
    const int n = device_count();
    if (index == n) {
        snprintf(buf, (size_t)len, "%s", FW_MIDI_TEST_PLAYER_NAME);
        return 0;
    }
    if (index > n) return -1;
    MIDIINCAPSA caps;
    if (midiInGetDevCapsA((UINT_PTR)index, &caps, sizeof caps) != MMSYSERR_NOERROR) return -1;
    snprintf(buf, (size_t)len, "%s", caps.szPname);
    return 0;
}

// WinMM calls this on its own thread. Only short messages are handled; no
// sysex buffers are ever added, so long messages (sysex) are dropped by the
// driver before they reach us.
static void CALLBACK midi_proc(HMIDIIN h, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2) {
    (void)h;
    (void)inst;
    if (msg == MIM_CLOSE) { // the driver closed it: the device went away
        atomic_store(&g_in.lost, 1);
        return;
    }
    if (msg != MIM_DATA) return;
    const double now = fw_time_now();
    // The driver's timestamp (ms since start) is closer to the real arrival
    // than our callback time; trust it unless it is clearly off.
    double t = g_start_time + (double)p2 * 0.001;
    if (t > now || t < now - 0.05) t = now;
    FwMidiMsg out[2];
    const int n = fw_midi_parse_packed(&g_in.parser, (uint32_t)p1, out);
    deliver(t, out, n);
}

static DWORD WINAPI player_thread(LPVOID arg) {
    (void)arg;
    FwMidiDemo demo;
    fw_midi_demo_init(&demo);
    const double tick = 60.0 / (FW_MIDI_DEMO_BPM * 24.0);
    timeBeginPeriod(1);
    double next = fw_time_now() + 0.05;
    while (!atomic_load(&g_player_stop)) {
        const double now = fw_time_now();
        if (now < next) {
            // ~1 ms steps (timeBeginPeriod): about as steady as a USB MIDI
            // device, without burning a core. Jitter is the tracker's job.
            if ((next - now) * 1000.0 > 0.6)
                Sleep(1);
            else
                SwitchToThread();
            continue;
        }
        uint8_t b[64];
        const int n = fw_midi_demo_next(&demo, b, 64);
        deliver_bytes(fw_time_now(), b, n);
        next += tick;
        if (now - next > 0.5) next = now; // fell far behind (debugger, sleep): resync
    }
    const uint8_t stop[4] = {0xFC, 0xB0, 123, 0}; // Stop + all notes off
    deliver_bytes(fw_time_now(), stop, 4);
    timeEndPeriod(1);
    return 0;
}

int fw_midi_in_open(int index, FwMidiInFn fn, void* user) {
    fw_midi_in_close();
    const int n = device_count();
    g_in.error = 0;
    if (index < 0 || index > n || !fn) return FW_MIDI_OPEN_NO_PORT;
    g_in.fn = fn;
    g_in.user = user;
    fw_midi_parser_reset(&g_in.parser);
    atomic_store(&g_in.received, 0u);
    atomic_store(&g_in.lost, 0);
    if (fw_midi_port_name(FW_MIDI_DIR_IN, index, g_in.name, sizeof g_in.name) != 0) return FW_MIDI_OPEN_NO_PORT;

    if (index == n) { // the built-in test player
        atomic_store(&g_player_stop, 0);
        g_player = CreateThread(NULL, 0, player_thread, NULL, 0, NULL);
        if (!g_player) {
            g_in.name[0] = '\0';
            return FW_MIDI_OPEN_FAILED;
        }
        SetThreadPriority(g_player, THREAD_PRIORITY_ABOVE_NORMAL);
        g_in.open = 1;
        return 0;
    }
    const MMRESULT r = midiInOpen(&g_handle, (UINT)index, (DWORD_PTR)midi_proc, 0, CALLBACK_FUNCTION);
    if (r != MMSYSERR_NOERROR) {
        g_handle = NULL;
        g_in.name[0] = '\0';
        g_in.error = (int)r;
        // ALLOCATED: another program has it. The USB class driver says NOMEM
        // for the same thing (and when it is stuck after an unplug).
        if (r == MMSYSERR_ALLOCATED || r == MMSYSERR_NOMEM) return FW_MIDI_OPEN_BUSY;
        if (r == MMSYSERR_BADDEVICEID || r == MMSYSERR_NODRIVER) return FW_MIDI_OPEN_NO_PORT;
        return FW_MIDI_OPEN_FAILED;
    }
    g_start_time = fw_time_now();
    const MMRESULT s = midiInStart(g_handle);
    if (s != MMSYSERR_NOERROR) {
        midiInClose(g_handle);
        g_handle = NULL;
        g_in.name[0] = '\0';
        g_in.error = (int)s;
        return FW_MIDI_OPEN_FAILED;
    }
    g_in.open = 1;
    return 0;
}

void fw_midi_in_close(void) {
    if (!g_in.open) return;
    if (g_player) {
        atomic_store(&g_player_stop, 1);
        WaitForSingleObject(g_player, INFINITE);
        CloseHandle(g_player);
        g_player = NULL;
    }
    if (g_handle) {
        midiInStop(g_handle);
        midiInReset(g_handle);
        midiInClose(g_handle); // no callbacks after this returns
        g_handle = NULL;
    }
    g_in.open = 0;
    g_in.name[0] = '\0';
}

#else // No backend yet (ALSA comes later): only the test player is missing too.

int fw_midi_port_count(FwMidiDir dir) {
    (void)dir;
    return 0;
}
int fw_midi_port_name(FwMidiDir dir, int index, char* buf, int len) {
    (void)dir;
    (void)index;
    (void)buf;
    (void)len;
    return -1;
}
int fw_midi_in_open(int index, FwMidiInFn fn, void* user) {
    (void)index;
    (void)fn;
    (void)user;
    (void)deliver_bytes;
    return FW_MIDI_OPEN_NO_PORT;
}
void fw_midi_in_close(void) {}
#endif

int fw_midi_in_is_open(void) { return g_in.open; }
int fw_midi_in_error(void) { return g_in.error; }
int fw_midi_in_lost(void) { return atomic_load(&g_in.lost); }
const char* fw_midi_in_name(void) { return g_in.name; }
unsigned fw_midi_in_received(void) { return atomic_load_explicit(&g_in.received, memory_order_relaxed); }
