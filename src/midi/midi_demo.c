#include "midi/midi_demo.h"

// One bar of 8th notes (MIDI notes), two variations.
static const uint8_t k_riff[2][8] = {
    {45, 45, 57, 45, 52, 45, 55, 57},
    {41, 41, 53, 41, 48, 41, 52, 55},
};

typedef struct {
    uint8_t* out;
    int n, max;
    FwMidiDemo* d;
} Emit;

static void byte(Emit* e, uint8_t b) {
    if (e->n < e->max) e->out[e->n++] = b;
}

// A channel message, using running status when it can.
static void chan_msg(Emit* e, uint8_t status, uint8_t d1, uint8_t d2, int two) {
    if (e->d->last_status != status) byte(e, status);
    e->d->last_status = status;
    byte(e, d1);
    if (two) byte(e, d2);
}

void fw_midi_demo_init(FwMidiDemo* d) {
    d->tick = 0;
    d->last_status = 0;
}

int fw_midi_demo_next(FwMidiDemo* d, uint8_t* out, int max) {
    Emit e = {out, 0, max, d};
    const int64_t t = d->tick++;
    const int lt = (int)(t % FW_MIDI_DEMO_LOOP_TICKS); // tick in the loop
    const int bar = lt / 96, in_bar = lt % 96;

    if (t == 0) byte(&e, 0xFA); // Start: the next tick is the downbeat
    byte(&e, 0xF8);             // realtime: leaves running status alone

    if (lt == 1) { // sysex, ignored by the parser; it also cancels running status
        static const uint8_t sx[6] = {0xF0, 0x7D, 0x01, 0x02, 0x03, 0xF7};
        for (int i = 0; i < 6; ++i) byte(&e, sx[i]);
        d->last_status = 0;
    }
    // Bass: an 8th note every 12 ticks, held 8 ticks; note-off = note-on vel 0.
    if (in_bar % 12 == 0) {
        const uint8_t note = k_riff[bar & 1][in_bar / 12];
        chan_msg(&e, 0x90, note, (in_bar / 12) % 2 == 0 ? 112 : 64, 1);
    }
    if (in_bar % 12 == 8) {
        const uint8_t note = k_riff[bar & 1][in_bar / 12];
        chan_msg(&e, 0x90, note, 0, 1);
    }
    // Mod wheel: a triangle over the loop, every 6 ticks.
    if (lt % 6 == 3) {
        const int half = FW_MIDI_DEMO_LOOP_TICKS / 2;
        const int v = lt < half ? lt * 127 / half : (FW_MIDI_DEMO_LOOP_TICKS - lt) * 127 / half;
        chan_msg(&e, 0xB0, 1, (uint8_t)v, 1);
    }
    // Pitch-bend scoop over the last beat of the loop: down, back to centre.
    if (lt >= FW_MIDI_DEMO_LOOP_TICKS - 24 && lt % 3 == 0) {
        const int k = lt - (FW_MIDI_DEMO_LOOP_TICKS - 24); // 0..21
        const int depth = k < 12 ? k : 24 - k;              // 0..12..3
        const int v = 8192 - depth * 400;
        chan_msg(&e, 0xE0, (uint8_t)(v & 0x7F), (uint8_t)(v >> 7), 1);
    }
    if (lt == FW_MIDI_DEMO_LOOP_TICKS - 1) chan_msg(&e, 0xE0, 0x00, 0x40, 1); // centre
    // Extra soft kick on the last off-beat of every bar.
    if (in_bar == 84) chan_msg(&e, 0x99, 36, 50, 1);
    if (in_bar == 90) chan_msg(&e, 0x89, 36, 0, 1);
    return e.n;
}
