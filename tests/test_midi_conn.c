// MIDI device connection (io/midi_conn.c) against a fake MIDI device:
// connect, disconnect, reconnect at startup and after replugging, a device
// held by another program, renumbered ports, and the label always telling
// the real state. Notes from the fake keyboard reach the patch only while
// it is really open.

#include <string.h>

#include "io/midi_conn.h"
#include "midi/midi_cv.h"
#include "test.h"
#include "tu_engine.h"

typedef struct {
    int n;
    char names[8][64];
    int busy[8];      // open fails as "in use by another program"
    int open_index;   // -1 = closed
    char open_name[64];
    int opens, closes;
    int lost;
} FakePorts;

static int f_count(void* c) { return ((FakePorts*)c)->n; }
static int f_name(void* c, int i, char* buf, int len) {
    FakePorts* f = c;
    if (i < 0 || i >= f->n) return -1;
    snprintf(buf, (size_t)len, "%s", f->names[i]);
    return 0;
}
static int f_open(void* c, int i) {
    FakePorts* f = c;
    ++f->opens;
    if (i < 0 || i >= f->n) return FW_MIDI_OPEN_NO_PORT;
    if (f->busy[i]) return FW_MIDI_OPEN_BUSY;
    f->open_index = i;
    snprintf(f->open_name, sizeof f->open_name, "%s", f->names[i]);
    f->lost = 0;
    return FW_MIDI_OPEN_OK;
}
static void f_close(void* c) {
    FakePorts* f = c;
    ++f->closes;
    f->open_index = -1;
    f->open_name[0] = '\0';
}
static int f_lost(void* c) { return ((FakePorts*)c)->lost; }

static void plug(FakePorts* f, const char* name) {
    snprintf(f->names[f->n++], sizeof f->names[0], "%s", name);
}
static void unplug(FakePorts* f, const char* name) { // Windows renumbers the rest
    for (int i = 0; i < f->n; ++i)
        if (strcmp(f->names[i], name) == 0) {
            for (int k = i; k + 1 < f->n; ++k) {
                memcpy(f->names[k], f->names[k + 1], sizeof f->names[0]);
                f->busy[k] = f->busy[k + 1];
            }
            --f->n;
            if (f->open_index == i) f->lost = 1; // the driver tells the open device it went away
            return;
        }
}

static int label_is(const FwMidiConn* c, const char* want) {
    char buf[96];
    fw_midi_conn_label(c, buf, sizeof buf);
    if (strcmp(buf, want) != 0) printf("    label \"%s\", expected \"%s\"\n", buf, want);
    return strcmp(buf, want) == 0;
}

static FwEngine g_ce;

// A note from the fake keyboard: delivered only while its port is open.
static int keyboard_plays(FakePorts* f) {
    if (f->open_index < 0 || strcmp(f->open_name, "AKM320") != 0) return 0;
    tu_route(&g_ce, fw_midi_note_on(1, 60, 100));
    const int on = fw_midi_cv_sounding((const FwMidiCv*)tu_mod(&g_ce, "KEYBOARD")) == 60;
    tu_route(&g_ce, fw_midi_note_off(1, 60));
    return on;
}

void test_midi_conn_fake_device(void) {
    tu_engine_classic(&g_ce, 48000);
    static FakePorts f;
    memset(&f, 0, sizeof f);
    f.open_index = -1;
    plug(&f, "Loopback A");
    plug(&f, "Fernwire test player (built-in)");
    const FwMidiPortApi api = {&f, f_count, f_name, f_open, f_close, f_lost};
    static FwMidiConn c;
    double t = 0.0;

    // Startup with the saved device unplugged: remembered, waiting, honest label.
    fw_midi_conn_init(&c, api, "AKM320");
    CHECK(c.state == FW_MIDI_CONN_MISSING && !fw_midi_conn_is_open(&c) && label_is(&c, "AKM320: not plugged in"));
    CHECK(!keyboard_plays(&f));
    // Plugged in: the next poll (within a second) connects it.
    plug(&f, "AKM320");
    t += 0.5;
    fw_midi_conn_poll(&c, t);
    CHECK(fw_midi_conn_is_open(&c) && f.open_index == 2 && label_is(&c, "AKM320"));
    CHECK(keyboard_plays(&f));
    // Polls between rescans don't reopen it.
    const int opens = f.opens;
    for (int i = 0; i < 10; ++i) fw_midi_conn_poll(&c, t += 0.1);
    CHECK(f.opens == opens && fw_midi_conn_is_open(&c));

    // Unplugged while open: closed at once (driver notice), label follows.
    unplug(&f, "AKM320");
    CHECK(fw_midi_conn_poll(&c, t += 0.01) == 1);
    CHECK(!fw_midi_conn_is_open(&c) && f.open_index == -1 && c.state == FW_MIDI_CONN_MISSING);
    CHECK(label_is(&c, "AKM320: not plugged in") && !keyboard_plays(&f));
    // Unplugged without a notice: the rescan finds it gone.
    plug(&f, "AKM320");
    fw_midi_conn_poll(&c, t += 1.0);
    CHECK(fw_midi_conn_is_open(&c));
    f.lost = 0;
    const int closes = f.closes;
    memset(f.names[2], 0, sizeof f.names[2]);
    f.n = 2; // gone, silently
    fw_midi_conn_poll(&c, t += 1.0);
    CHECK(!fw_midi_conn_is_open(&c) && f.closes == closes + 1 && label_is(&c, "AKM320: not plugged in"));

    // Plugged back in at a different index (another device came first): found by name.
    f.n = 1;
    plug(&f, "USB Pads");
    plug(&f, "AKM320");
    plug(&f, "Fernwire test player (built-in)");
    fw_midi_conn_poll(&c, t += 1.0);
    CHECK(fw_midi_conn_is_open(&c) && f.open_index == 2 && strcmp(f.open_name, "AKM320") == 0);
    CHECK(label_is(&c, "AKM320") && keyboard_plays(&f));

    // Held by another program: the label says so, it retries, and connects
    // once the other program lets go.
    fw_midi_conn_disconnect(&c);
    CHECK(label_is(&c, "no MIDI input") && c.state == FW_MIDI_CONN_NONE && f.open_index == -1);
    f.busy[2] = 1;
    CHECK(fw_midi_conn_connect(&c, "AKM320") == FW_MIDI_OPEN_BUSY);
    CHECK(!fw_midi_conn_is_open(&c) && c.state == FW_MIDI_CONN_BUSY && label_is(&c, "AKM320: in use elsewhere"));
    CHECK(!keyboard_plays(&f));
    fw_midi_conn_poll(&c, t += 1.0);
    CHECK(c.state == FW_MIDI_CONN_BUSY);
    f.busy[2] = 0;
    fw_midi_conn_poll(&c, t += 1.0);
    CHECK(fw_midi_conn_is_open(&c) && label_is(&c, "AKM320") && keyboard_plays(&f));

    // Switching devices by name (the picker's one click) closes the old one first.
    const unsigned changes = c.changes;
    CHECK(fw_midi_conn_connect(&c, "USB Pads") == FW_MIDI_OPEN_OK);
    CHECK(strcmp(f.open_name, "USB Pads") == 0 && label_is(&c, "USB Pads") && c.changes == changes + 1);
    CHECK(!keyboard_plays(&f));

    // Disconnect: nothing wanted, no reconnects whatever is plugged in.
    fw_midi_conn_disconnect(&c);
    CHECK(c.want[0] == '\0' && label_is(&c, "no MIDI input") && c.changes == changes + 2);
    for (int i = 0; i < 5; ++i) fw_midi_conn_poll(&c, t += 1.0);
    CHECK(!fw_midi_conn_is_open(&c) && f.open_index == -1);

    // Exit keeps the device wanted; the next start reconnects it.
    fw_midi_conn_connect(&c, "AKM320");
    fw_midi_conn_shutdown(&c);
    CHECK(f.open_index == -1 && strcmp(c.want, "AKM320") == 0);
    static FwMidiConn next;
    fw_midi_conn_init(&next, api, c.want);
    CHECK(fw_midi_conn_is_open(&next) && label_is(&next, "AKM320") && keyboard_plays(&f));
    printf("    fake MIDI device: connect, unplug, replug (renumbered), busy, switch, disconnect, restart: label always matches\n");
}
