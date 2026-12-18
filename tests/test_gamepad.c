// GAMEPAD: the controller logic (io/gamepad_input.h: edges, hot-plug,
// OPTIONS / SHARE), the stick / trigger math and the module (midi/gamepad.h),
// its events through the inbox and router (to GAMEPAD and PADS only), and
// the settings line.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "io/gamepad_input.h"
#include "io/midi_settings.h"
#include "midi/gamepad.h"
#include "midi/midi_cv.h"
#include "midi/midi_inbox.h"
#include "midi/pads.h"
#include "test.h"
#include "test_util.h"
#include "tu_engine.h"

#define SR 48000

// ------------------------------------------------------------------ a fake controller

typedef struct {
    int present[FW_GP_SLOTS];
    char name[FW_GP_SLOTS][64];
    unsigned buttons[FW_GP_SLOTS];
    float axis[FW_GP_SLOTS][FW_GP_NUM_AXES];
} Fake;
static Fake g_fake;

static int f_available(void* c, int s) { return ((Fake*)c)->present[s]; }
static int f_name(void* c, int s, char* buf, int len) {
    snprintf(buf, (size_t)len, "%s", ((Fake*)c)->name[s]);
    return 0;
}
static int f_button(void* c, int s, int b) { return (int)(((Fake*)c)->buttons[s] >> b & 1u); }
static float f_axis(void* c, int s, int a) { return ((Fake*)c)->axis[s][a]; }

static void plug(int slot, const char* name) {
    g_fake.present[slot] = 1;
    snprintf(g_fake.name[slot], sizeof g_fake.name[slot], "%s", name);
    g_fake.buttons[slot] = 0;
    for (int a = 0; a < FW_GP_NUM_AXES; ++a) g_fake.axis[slot][a] = a >= FW_GP_AXIS_L2 ? -1.0f : 0.0f;
}
static void unplug(int slot) { g_fake.present[slot] = 0; }

static FwGamepadInput g_in;
static double g_t;
static FwGpEdge g_e[32];

static void fresh_input(const char* want) {
    memset(&g_fake, 0, sizeof g_fake);
    const FwGamepadApi api = {&g_fake, f_available, f_name, f_button, f_axis};
    fw_gp_input_init(&g_in, api, want);
    g_t = 0.0;
}
// One poll (a frame later); returns the number of edges in g_e.
static int poll(void) {
    g_t += 1.0 / 60.0;
    return fw_gp_input_poll(&g_in, g_t, g_e, 32);
}
static int count(int n, int button, int pressed) {
    int c = 0;
    for (int i = 0; i < n; ++i) c += g_e[i].button == button && g_e[i].pressed == pressed;
    return c;
}

// ------------------------------------------------------------------ edges

void test_gamepad_edges(void) {
    fresh_input("");
    plug(0, "Wireless Controller");
    poll();
    // A held button is one press, however many frames it is held.
    int presses = 0, releases = 0;
    g_fake.buttons[0] = 1u << FW_GP_CROSS;
    for (int f = 0; f < 30; ++f) {
        const int n = poll();
        presses += count(n, FW_GP_CROSS, 1), releases += count(n, FW_GP_CROSS, 0);
        CHECK(n == (f == 0)); // nothing else, no edge while held
    }
    g_fake.buttons[0] = 0;
    {
        const int n = poll();
        releases += count(n, FW_GP_CROSS, 0);
    }
    CHECK(presses == 1 && releases == 1);
    // Fast taps: down for one poll, up for one, again and again: every tap
    // is one press and one release (none missed, none doubled).
    presses = releases = 0;
    for (int f = 0; f < 40; ++f) {
        g_fake.buttons[0] = (f & 1) ? 0u : 1u << FW_GP_CIRCLE;
        const int n = poll();
        presses += count(n, FW_GP_CIRCLE, 1), releases += count(n, FW_GP_CIRCLE, 0);
    }
    CHECK(presses == 20 && releases == 20);
    // Several buttons in one frame: one edge each, timestamped with the poll.
    g_fake.buttons[0] = 1u << FW_GP_TRIANGLE | 1u << FW_GP_UP | 1u << FW_GP_RIGHT;
    int n = poll();
    CHECK(n == 3 && count(n, FW_GP_TRIANGLE, 1) == 1 && count(n, FW_GP_UP, 1) == 1 && count(n, FW_GP_RIGHT, 1) == 1);
    for (int i = 0; i < n; ++i) CHECK(g_e[i].time == g_t);
    // One released, one pressed, one kept: two edges.
    g_fake.buttons[0] = 1u << FW_GP_TRIANGLE | 1u << FW_GP_SQUARE;
    n = poll();
    CHECK(n == 3 && count(n, FW_GP_UP, 0) == 1 && count(n, FW_GP_RIGHT, 0) == 1 && count(n, FW_GP_SQUARE, 1) == 1);
    printf("    held 30 frames: 1 press + 1 release; 20 one-frame taps: 20 + 20; chords: one edge per button, at the poll's time\n");
}

void test_gamepad_hot_plug(void) {
    // Auto, nothing connected.
    fresh_input("");
    poll();
    CHECK(g_in.state == FW_GP_STATE_NONE && g_in.slot < 0);
    char label[128];
    fw_gp_input_label(&g_in, label, sizeof label);
    CHECK(strcmp(label, "no controller") == 0);
    // Plugged in (slot 2) with a button already held: connected, but the
    // held button is not a hit; its release is an edge, then presses work.
    plug(2, "Wireless Controller");
    g_fake.buttons[2] = 1u << FW_GP_CROSS;
    int n = poll();
    CHECK(g_in.state == FW_GP_STATE_CONNECTED && g_in.slot == 2 && n == 0);
    g_fake.buttons[2] = 0;
    n = poll();
    CHECK(n == 1 && count(n, FW_GP_CROSS, 0) == 1);
    // Unplugged with two buttons held: both released at once, axes centred.
    g_fake.buttons[2] = 1u << FW_GP_CROSS | 1u << FW_GP_LEFT;
    g_fake.axis[2][FW_GP_AXIS_LX] = 0.8f;
    g_fake.axis[2][FW_GP_AXIS_R2] = 1.0f;
    poll();
    CHECK(g_in.axes[FW_GP_AXIS_LX] > 0.7f && g_in.axes[FW_GP_AXIS_R2] == 1.0f);
    unplug(2);
    n = poll();
    CHECK(n == 2 && count(n, FW_GP_CROSS, 0) == 1 && count(n, FW_GP_LEFT, 0) == 1);
    CHECK(g_in.state == FW_GP_STATE_NONE && g_in.held == 0 && g_in.axes[FW_GP_AXIS_LX] == 0.0f && g_in.axes[FW_GP_AXIS_R2] == 0.0f);
    for (int f = 0; f < 10; ++f) CHECK(poll() == 0); // stays quiet while away
    // Plugged back in, into another slot: found again, works.
    plug(0, "Wireless Controller");
    poll();
    CHECK(g_in.state == FW_GP_STATE_CONNECTED && g_in.slot == 0);
    g_fake.buttons[0] = 1u << FW_GP_SQUARE;
    n = poll();
    CHECK(n == 1 && count(n, FW_GP_SQUARE, 1) == 1);

    // A named controller: another one connected is not used; the named one
    // is waited for (MISSING) and picked up wherever it appears.
    fresh_input("PS4 Pad B");
    plug(0, "Other Pad");
    g_fake.buttons[0] = 1u << FW_GP_CROSS;
    poll();
    n = poll();
    CHECK(g_in.state == FW_GP_STATE_MISSING && g_in.slot < 0 && n == 0);
    fw_gp_input_label(&g_in, label, sizeof label);
    CHECK(strcmp(label, "PS4 Pad B: not connected") == 0);
    plug(3, "PS4 Pad B");
    poll();
    CHECK(g_in.state == FW_GP_STATE_CONNECTED && g_in.slot == 3);
    // Auto with two connected: the first; choosing the other switches over
    // (anything held on the first is released).
    fresh_input("");
    plug(1, "Pad One");
    plug(2, "Pad Two");
    g_fake.buttons[1] = 0;
    poll();
    CHECK(g_in.slot == 1);
    g_fake.buttons[1] = 1u << FW_GP_UP;
    poll();
    char names[4][FW_GP_NAME];
    CHECK(fw_gp_input_list(&g_in, names, 4) == 2 && strcmp(names[1], "Pad Two") == 0);
    fw_gp_input_select(&g_in, "Pad Two");
    CHECK(g_in.changes == 1);
    n = poll();
    CHECK(g_in.slot == 2 && count(n, FW_GP_UP, 0) == 1);
    // The first one unplugged under auto: the next connected is used.
    fresh_input("");
    plug(0, "Pad One");
    plug(1, "Pad Two");
    poll();
    unplug(0);
    poll();
    CHECK(g_in.slot == 1 && g_in.state == FW_GP_STATE_CONNECTED);
    printf("    hot-plug: held-at-connect not a hit, unplug releases held buttons and centres, replug in any slot found by name, "
           "named waits (other pads ignored), auto moves on\n");
}

void test_gamepad_triggers_untouched(void) {
    // Released triggers read -1 -> 0; full +1 -> 1. A driver that reports
    // exactly 0 before the trigger was ever touched reads released, not half.
    fresh_input("");
    plug(0, "Wireless Controller");
    g_fake.axis[0][FW_GP_AXIS_L2] = 0.0f;
    g_fake.axis[0][FW_GP_AXIS_R2] = 0.0f;
    poll();
    CHECK(g_in.axes[FW_GP_AXIS_L2] == 0.0f && g_in.axes[FW_GP_AXIS_R2] == 0.0f);
    g_fake.axis[0][FW_GP_AXIS_R2] = 1.0f;
    poll();
    CHECK(g_in.axes[FW_GP_AXIS_R2] == 1.0f);
    g_fake.axis[0][FW_GP_AXIS_R2] = 0.0f; // now a real half press
    poll();
    CHECK(fabsf(g_in.axes[FW_GP_AXIS_R2] - 0.5f) < 1e-6f && g_in.axes[FW_GP_AXIS_L2] == 0.0f);
    g_fake.axis[0][FW_GP_AXIS_L2] = -1.0f;
    poll();
    CHECK(g_in.axes[FW_GP_AXIS_L2] == 0.0f);
}

void test_gamepad_actions(void) {
    // OPTIONS: one toggle per press (not per frame held, not on release);
    // SHARE the same for RECORD; each off when its switch is off. L1 (not
    // even read) does nothing.
    fresh_input("");
    plug(0, "Wireless Controller");
    poll();
    int t = 0, r = 0;
    for (int f = 0; f < 20; ++f) {
        g_fake.buttons[0] = f < 10 ? 1u << FW_GP_OPTIONS : 0u;
        const int n = poll();
        const FwGpActions a = fw_gp_actions(g_e, n, 1, 1);
        t += a.transport, r += a.record;
    }
    CHECK(t == 1 && r == 0);
    g_fake.buttons[0] = 1u << FW_GP_SHARE | 1u << FW_GP_OPTIONS;
    int n = poll();
    FwGpActions a = fw_gp_actions(g_e, n, 1, 1);
    CHECK(a.transport == 1 && a.record == 1);
    g_fake.buttons[0] = 0;
    poll();
    g_fake.buttons[0] = 1u << FW_GP_SHARE | 1u << FW_GP_OPTIONS;
    n = poll();
    a = fw_gp_actions(g_e, n, 0, 0); // both switched off
    CHECK(a.transport == 0 && a.record == 0);
    a = fw_gp_actions(g_e, n, 0, 1);
    CHECK(a.transport == 0 && a.record == 1);
    // Hit buttons never act.
    g_fake.buttons[0] = 0x0FFu;
    n = poll();
    a = fw_gp_actions(g_e, n, 1, 1);
    CHECK(a.transport == 0 && a.record == 0);
}

// ------------------------------------------------------------------ math

void test_gamepad_stick_math(void) {
    float x, y;
    // Inside the deadzone: exactly 0.
    fw_gp_stick(0.08f, -0.05f, 0.1f, 0, &x, &y);
    CHECK(x == 0.0f && y == 0.0f);
    // Just outside: tiny (no jump at the edge); full throw: 1.
    fw_gp_stick(0.1001f, 0.0f, 0.1f, 0, &x, &y);
    CHECK(x > 0.0f && x < 0.001f);
    fw_gp_stick(1.0f, 0.0f, 0.1f, 0, &x, &y);
    CHECK(fabsf(x - 1.0f) < 1e-6f && y == 0.0f);
    // Halfway between the edge and full throw: half.
    fw_gp_stick(0.55f, 0.0f, 0.1f, 0, &x, &y);
    CHECK(fabsf(x - 0.5f) < 1e-5f);
    // Round: the same radius on the diagonal; the corner clamps to the circle.
    fw_gp_stick(0.55f * 0.70710678f, -0.55f * 0.70710678f, 0.1f, 0, &x, &y);
    CHECK(fabsf(sqrtf(x * x + y * y) - 0.5f) < 1e-5f);
    fw_gp_stick(1.0f, 1.0f, 0.0f, 0, &x, &y);
    CHECK(fabsf(sqrtf(x * x + y * y) - 1.0f) < 1e-5f);
    // Up is +: the controller's y down -1 (stick pushed up) reads +1.
    fw_gp_stick(0.0f, -1.0f, 0.0f, 0, &x, &y);
    CHECK(fabsf(y - 1.0f) < 1e-6f);
    // INV: X, Y, both.
    fw_gp_stick(0.6f, -0.6f, 0.0f, FW_GP_AXES_X, &x, &y);
    CHECK(x < 0.0f && y > 0.0f);
    fw_gp_stick(0.6f, -0.6f, 0.0f, FW_GP_AXES_Y, &x, &y);
    CHECK(x > 0.0f && y < 0.0f);
    fw_gp_stick(0.6f, -0.6f, 0.0f, FW_GP_AXES_XY, &x, &y);
    CHECK(x < 0.0f && y < 0.0f);
    // A broken driver's NaN: centre.
    fw_gp_stick(NAN, 0.5f, 0.0f, 0, &x, &y);
    CHECK(x == 0.0f && x == x && y == y);
    // Monotonic across the throw (a smooth curve).
    float prev = -1.0f;
    int mono = 1;
    for (int i = 0; i <= 100; ++i) {
        fw_gp_stick(i / 100.0f, 0.0f, 0.2f, 0, &x, &y);
        mono &= x >= prev;
        prev = x;
    }
    CHECK(mono);
}

void test_gamepad_quantize(void) {
    // Every result is a whole semitone (1/12 V).
    int st = 0;
    int whole = 1;
    for (int i = -600; i <= 600; ++i) {
        const float v = fw_gp_quantize(i / 100.0f, &st);
        whole &= fabsf(v * 12.0f - roundf(v * 12.0f)) < 1e-4f;
    }
    CHECK(whole);
    // Nearest semitone from rest; 7 semitones = 7/12 V.
    st = 0;
    CHECK(fabsf(fw_gp_quantize(7.2f / 12.0f, &st) - 7.0f / 12.0f) < 1e-6f);
    // Hysteresis: wobbling around the 7.5 boundary (±0.1 st) doesn't flicker...
    int flips = 0, last = st;
    for (int i = 0; i < 100; ++i) {
        fw_gp_quantize((7.5f + ((i & 1) ? 0.1f : -0.1f)) / 12.0f, &st);
        flips += st != last;
        last = st;
    }
    CHECK(flips == 0);
    // ... but going clearly past it (7.7) moves to 8, and back past 7.3 to 7.
    fw_gp_quantize(7.7f / 12.0f, &st);
    CHECK(st == 8);
    fw_gp_quantize(7.4f / 12.0f, &st);
    CHECK(st == 8);
    fw_gp_quantize(7.3f / 12.0f, &st);
    CHECK(st == 7);
    // Negative.
    st = 0;
    CHECK(fabsf(fw_gp_quantize(-1.0f, &st) + 1.0f) < 1e-6f);
}

void test_gamepad_accent(void) {
    // Past halfway only (0.5 itself is not).
    CHECK(!fw_gp_accented(0.0f) && !fw_gp_accented(0.5f) && fw_gp_accented(0.51f) && fw_gp_accented(1.0f));
    CHECK(fw_gp_velocity(100, 0) == 100 && fw_gp_velocity(100, 1) == 127 && fw_gp_velocity(0, 0) == 1);
    // The message carries the accent as its own bit, decided on the raw R2:
    // exactly halfway is not accented, a hair past it is (7-bit R2 alone
    // would round 0.5 up to 64/127 and accent it).
    FwGpMsg d;
    FwMidiMsg m = fw_gp_msg(FW_GP_SQUARE, 1, 1, 0.5f);
    CHECK(fw_gp_msg_decode(&m, &d) && d.button == FW_GP_SQUARE && d.pressed && d.to_pads && !d.accent);
    m = fw_gp_msg(FW_GP_SQUARE, 1, 1, 0.501f);
    CHECK(fw_gp_msg_decode(&m, &d) && d.accent);
    m = fw_gp_msg(FW_GP_RIGHT, 0, 0, 0.53f);
    CHECK(fw_gp_msg_decode(&m, &d) && d.button == FW_GP_RIGHT && !d.pressed && !d.to_pads && d.accent && fabsf(d.r2 - 0.53f) < 0.005f);
    const FwMidiMsg note = fw_midi_note_on(1, 60, 100);
    CHECK(!fw_gp_msg_decode(&note, &d));
    // Pads: cross kick (1), circle snare (2), square closed hat (3), triangle
    // open hat (4), d-pad 5-8; every hit button a different pad.
    CHECK(fw_gp_pad_of(FW_GP_CROSS) == 0 && fw_gp_pad_of(FW_GP_CIRCLE) == 1 && fw_gp_pad_of(FW_GP_SQUARE) == 2 &&
          fw_gp_pad_of(FW_GP_TRIANGLE) == 3 && fw_gp_pad_of(FW_GP_OPTIONS) == -1);
    unsigned seen = 0;
    for (int b = 0; b < FW_GP_HIT_BUTTONS; ++b) seen |= 1u << fw_gp_pad_of(b);
    CHECK(seen == 0xFFu);
}

// ------------------------------------------------------------------ the module

static FwGamepad g_gp;

static void set_snap(FwModule* m, int p, float v) {
    fw_param_set_value(&m->params[p], v);
    fw_param_snap(&m->params[p]);
}

void test_gamepad_module(void) {
    fw_gamepad_init(&g_gp, NULL, (float)SR);
    // A press: the trigger high for 2 ms from the first sample, the accent
    // jack at KEY VEL; with R2 past halfway, 10 V.
    FwMidiMsg m = fw_gp_msg(FW_GP_CIRCLE, 1, 0, 0.0f);
    fw_gamepad_midi(&g_gp.m, &m);
    int high = 0;
    float y[SR / 100];
    for (int s = 0; s < SR / 100; s += FW_BLOCK) {
        fw_module_process(&g_gp.m, FW_BLOCK);
        memcpy(y + s, g_gp.m.out[FW_GP_OUT_TRIG(FW_GP_CIRCLE)], sizeof(float) * FW_BLOCK);
    }
    for (int s = 0; s < SR / 100; ++s) high += y[s] > 5.0f;
    CHECK(y[0] == FW_GATE_HIGH_V && high == (int)(FW_GP_TRIG_MS * 0.001f * SR));
    CHECK(fabsf(g_gp.m.out[FW_GP_OUT_ACC(FW_GP_CIRCLE)][0] - 100.0f / 127.0f * 10.0f) < 1e-4f);
    CHECK(g_gp.m.out[FW_GP_OUT_TRIG(FW_GP_CROSS)][0] == 0.0f);
    m = fw_gp_msg(FW_GP_CIRCLE, 1, 0, 0.9f);
    fw_gamepad_midi(&g_gp.m, &m);
    fw_module_process(&g_gp.m, FW_BLOCK);
    CHECK(g_gp.m.out[FW_GP_OUT_ACC(FW_GP_CIRCLE)][0] == 10.0f);
    // A release does nothing; a retrigger while high dips for one sample.
    m = fw_gp_msg(FW_GP_UP, 1, 0, 0.0f);
    fw_gamepad_midi(&g_gp.m, &m);
    fw_module_process(&g_gp.m, 8);
    m = fw_gp_msg(FW_GP_UP, 0, 0, 0.0f);
    fw_gamepad_midi(&g_gp.m, &m);
    m = fw_gp_msg(FW_GP_UP, 1, 0, 0.0f);
    fw_gamepad_midi(&g_gp.m, &m);
    fw_module_process(&g_gp.m, 8);
    const float* t = g_gp.m.out[FW_GP_OUT_TRIG(FW_GP_UP)];
    CHECK(t[0] == 0.0f && t[1] == FW_GATE_HIGH_V);
    CHECK(atomic_load(&g_gp.hits) == 4u);

    // Sticks: left pushed fully right and up, default RANGE 5 V: lx -> +5,
    // ly -> +5 (after the slew); right with RANGE 1 V, INV X, QUANT X: rx a
    // whole semitone of -0.5 V; triggers to 0..10 V.
    fw_gamepad_init(&g_gp, NULL, (float)SR);
    set_snap(&g_gp.m, FW_GP_P_R_RANGE, 1.0f);
    set_snap(&g_gp.m, FW_GP_P_R_INV, (float)FW_GP_AXES_X);
    set_snap(&g_gp.m, FW_GP_P_R_QUANT, (float)FW_GP_AXES_X);
    set_snap(&g_gp.m, FW_GP_P_R_DEAD, 0.0f);
    const float axes[FW_GP_NUM_AXES] = {0.7071f, -0.7071f, 0.52f, 0.0f, 0.25f, 1.0f};
    fw_gamepad_set_frame(&g_gp, axes, 1u << FW_GP_CROSS, 1);
    for (int b = 0; b < SR / 2 / FW_BLOCK; ++b) fw_module_process(&g_gp.m, FW_BLOCK);
    const float lx = g_gp.m.out[FW_GP_OUT_LX][FW_BLOCK - 1], ly = g_gp.m.out[FW_GP_OUT_LY][FW_BLOCK - 1];
    const float rx = g_gp.m.out[FW_GP_OUT_RX][FW_BLOCK - 1];
    const float l2 = g_gp.m.out[FW_GP_OUT_L2][FW_BLOCK - 1], r2 = g_gp.m.out[FW_GP_OUT_R2][FW_BLOCK - 1];
    printf("    sticks: lx %.3f ly %.3f V (diagonal, 10%% deadzone, RANGE 5), rx %.4f V (0.52 in, RANGE 1, INV X, QUANT -> -6 st), "
           "l2 %.2f r2 %.2f V\n", lx, ly, rx, l2, r2);
    CHECK(fabsf(lx - 3.5355f) < 0.01f && fabsf(ly - 3.5355f) < 0.01f); // the diagonal: radius 5 V
    CHECK(fabsf(rx + 6.0f / 12.0f) < 1e-5f);
    CHECK(fabsf(l2 - 2.5f) < 0.01f && fabsf(r2 - 10.0f) < 0.01f);
    CHECK(fw_gamepad_held(&g_gp) == 1u << FW_GP_CROSS && fabsf(fw_gamepad_out(&g_gp, FW_GP_AXIS_LX) - lx) < 1e-6f);
    // SLEW: 0.25 s after a jump, a 0.1 s slew is 92% there, a 1 s one 22%.
    fw_gamepad_init(&g_gp, NULL, (float)SR);
    set_snap(&g_gp.m, FW_GP_P_L_SLEW, 0.1f);
    set_snap(&g_gp.m, FW_GP_P_R_SLEW, 1.0f);
    set_snap(&g_gp.m, FW_GP_P_L_DEAD, 0.0f);
    set_snap(&g_gp.m, FW_GP_P_R_DEAD, 0.0f);
    const float jump[FW_GP_NUM_AXES] = {1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f};
    fw_gamepad_set_frame(&g_gp, jump, 0, 1);
    for (int b = 0; b < SR / 4 / FW_BLOCK; ++b) fw_module_process(&g_gp.m, FW_BLOCK);
    const float fast = g_gp.m.out[FW_GP_OUT_LX][FW_BLOCK - 1] / 5.0f, slow = g_gp.m.out[FW_GP_OUT_RX][FW_BLOCK - 1] / 5.0f;
    CHECK(fabsf(fast - (1.0f - expf(-2.5f))) < 0.01f && fabsf(slow - (1.0f - expf(-0.25f))) < 0.01f);
}

// ------------------------------------------------------------------ timing and routing

void test_gamepad_events_placed_like_midi(void) {
    // Presses timestamped by the poll land on their sample, all late by the
    // same one period, with their spacing kept (the MIDI inbox's rule).
    static FwMidiInbox in;
    fw_midi_inbox_init(&in, SR);
    FwMidiPlaced out[16];
    fw_midi_inbox_collect(&in, 1.0, 480, out, 16); // the clock starts
    const double t[4] = {1.0 + 13.0 / SR, 1.0 + 100.0 / SR, 1.0 + 101.0 / SR, 1.0 + 479.0 / SR};
    for (int i = 0; i < 4; ++i) fw_midi_inbox_push(&in, FW_MIDI_SRC_GAMEPAD, t[i], fw_gp_msg(i, 1, 0, 0.0f));
    const int n = fw_midi_inbox_collect(&in, 1.0 + 480.0 / SR, 480, out, 16);
    CHECK(n == 4);
    for (int i = 0; i < n && i < 4; ++i)
        CHECK(out[i].source == FW_MIDI_SRC_GAMEPAD && out[i].msg.status == FW_GAMEPAD_STATUS &&
              abs(out[i].offset - (int)lround((t[i] - 1.0) * SR)) <= 1);
    // (timestamps floor to the sample: spacing within one sample)
    CHECK(n == 4 && abs(out[2].offset - out[1].offset - 1) <= 1 && abs(out[3].offset - out[0].offset - 466) <= 1);
}

static FwEngine g_ge;
static double g_now;
static double now_fn(void) { return g_now; }

void test_gamepad_routing(void) {
    // Through the engine: a press reaches GAMEPAD; with TO PADS it also
    // hits PADS (at PADS's KEY VEL, R2 = accent); never a MIDI-CV; a stray
    // 0xF4 from a MIDI device (one byte) reaches nothing.
    static const char* const text =
        "fernwire-patch 2\n"
        "module 1 GAMEPAD 0 0 \"GAMEPAD\"\n"
        "module 2 PADS 26 0 \"PADS\"\n"
        "module 3 MIDI-CV 52 0 \"KEYBOARD\"\n";
    tu_engine_empty(&g_ge, SR);
    FwPatchLoadInfo info;
    CHECK(fw_patch_load_text(&g_ge, text, &info) == 0 && info.modules == 3);
    g_ge.now = now_fn;
    float st[2 * 480];
    g_now = 0.01;
    fw_engine_render(&g_ge, st, 480);
    FwGamepad* gp = (FwGamepad*)tu_mod(&g_ge, "GAMEPAD");
    FwPads* pads = (FwPads*)tu_mod(&g_ge, "PADS");
    FwMidiCv* kb = (FwMidiCv*)tu_mod(&g_ge, "KEYBOARD");
    CHECK(gp && pads && kb);
    if (!gp || !pads || !kb) return;
    fw_engine_send_at(&g_ge, FW_MIDI_SRC_GAMEPAD, 0.012, fw_gp_msg(FW_GP_CROSS, 1, 0, 0.0f)); // GAMEPAD only
    fw_engine_send_at(&g_ge, FW_MIDI_SRC_GAMEPAD, 0.013, fw_gp_msg(FW_GP_CROSS, 0, 0, 0.0f));
    fw_engine_send_at(&g_ge, FW_MIDI_SRC_GAMEPAD, 0.014, fw_gp_msg(FW_GP_CIRCLE, 1, 1, 0.9f)); // + PADS pad 2, accented
    fw_engine_send_at(&g_ge, FW_MIDI_SRC_GAMEPAD, 0.016, fw_gp_msg(FW_GP_CIRCLE, 0, 1, 0.0f));
    fw_engine_send_at(&g_ge, FW_MIDI_SRC_DEVICE, 0.015, (FwMidiMsg){FW_GAMEPAD_STATUS, 0x33, 0, 1});
    for (int k = 0; k < 6; ++k) {
        g_now += 0.01;
        fw_engine_render(&g_ge, st, 480);
    }
    CHECK(atomic_load(&gp->hits) == 2u);
    CHECK(atomic_load(&pads->hits[0]) == 0u && atomic_load(&pads->hits[1]) == 1u);
    CHECK(atomic_load(&pads->last_vel[1]) == 127);
    CHECK(fw_midi_cv_sounding(kb) < 0);
    printf("    engine: GAMEPAD got 2 presses, PADS pad 2 one (vel %d, accent), MIDI-CV none, a 1-byte 0xF4 from MIDI ignored\n",
           atomic_load(&pads->last_vel[1]));
}

void test_gamepad_settings_line(void) {
    // The chosen controller is a `gamepad` line in this computer's settings;
    // saving the MIDI device keeps it, setting it keeps the device.
    const char* p = "build/test_gamepad_settings.txt";
    CHECK(fw_midi_settings_save(p, "My Keys", "ECO") == 0);
    CHECK(fw_settings_set(p, "gamepad", "Wireless Controller") == 0);
    char dev[64], q[16], gp[128];
    CHECK(fw_midi_settings_load(p, dev, sizeof dev, q, sizeof q) == 0 && strcmp(dev, "My Keys") == 0 && strcmp(q, "ECO") == 0);
    CHECK(fw_settings_get(p, "gamepad", gp, sizeof gp) == 0 && strcmp(gp, "Wireless Controller") == 0);
    CHECK(fw_midi_settings_save(p, "Other Keys", "HIGH") == 0);
    CHECK(fw_settings_get(p, "gamepad", gp, sizeof gp) == 0 && strcmp(gp, "Wireless Controller") == 0);
    CHECK(fw_settings_set(p, "gamepad", "") == 0); // auto
    CHECK(fw_settings_get(p, "gamepad", gp, sizeof gp) == 0 && gp[0] == '\0');
    CHECK(fw_midi_settings_load(p, dev, sizeof dev, q, sizeof q) == 0 && strcmp(dev, "Other Keys") == 0 && strcmp(q, "HIGH") == 0);
    CHECK(fw_settings_get("build/does-not-exist.txt", "gamepad", gp, sizeof gp) == -1 && gp[0] == '\0');
    remove(p);
}

void test_gamepad_poll_stats(void) {
    // The poll-interval statistics the jitter report uses.
    fresh_input("");
    for (int i = 0; i < 100; ++i) fw_gp_input_poll(&g_in, i * 0.016 + (i == 50 ? 0.004 : 0.0), g_e, 32);
    float mean, p99, worst;
    CHECK(fw_gp_input_poll_stats(&g_in, &mean, &p99, &worst) == 99);
    CHECK(fabsf(mean - 16.0f) < 0.1f && fabsf(worst - 20.0f) < 0.01f);
    // Steady 60 fps polls: a press waits 0..16.7 ms, 8.3 on average - the
    // jitter reading once a frame adds.
    fresh_input("");
    for (int i = 0; i < 300; ++i) fw_gp_input_poll(&g_in, i / 60.0, g_e, 32);
    float dm, d99, dw;
    const float spread = fw_gp_input_press_delay(&g_in, &dm, &d99, &dw);
    printf("    60 fps polls: press waits %.1f ms avg, %.1f p99, %.1f worst: %.1f ms of jitter\n", dm, d99, dw, spread);
    CHECK(fabsf(dm - 8.33f) < 0.4f && dw <= 16.67f && dw > 16.4f && spread > 16.3f);
    // A 250 Hz reader thread (the alternative): 0..4 ms.
    fresh_input("");
    for (int i = 0; i < 1000; ++i) fw_gp_input_poll(&g_in, i * 0.004, g_e, 32);
    fw_gp_input_press_delay(&g_in, &dm, &d99, &dw);
    CHECK(fabsf(dm - 2.0f) < 0.1f && dw <= 4.001f);
}
