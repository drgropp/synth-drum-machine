#include "midi/midi.h"

#include <stdio.h>

static int clamp7(int v) { return v < 0 ? 0 : (v > 127 ? 127 : v); }
static uint8_t chan(int channel) { return (uint8_t)((channel < 1 ? 0 : (channel > 16 ? 15 : channel - 1)) & 0x0F); }

int fw_midi_data_len(uint8_t s) {
    if (s < 0x80) return 0;
    switch (s & 0xF0) {
    case 0x80: case 0x90: case 0xA0: case 0xB0: case 0xE0: return 2;
    case 0xC0: case 0xD0: return 1;
    default: break;
    }
    switch (s) {
    case 0xF0: return -1;
    case 0xF1: case 0xF3: return 1;
    case 0xF2: return 2;
    default: return 0; // F4..F7 and realtime
    }
}

FwMidiEvent fw_midi_decode(FwMidiMsg m) {
    FwMidiEvent e = {FW_MIDI_EV_OTHER, 0, 0, 0, 0.0f};
    if (m.status < 0xF0) {
        e.channel = (m.status & 0x0F) + 1;
        e.a = m.d1;
        e.b = m.d2;
        switch (m.status & 0xF0) {
        case 0x90: e.type = m.d2 > 0 ? FW_MIDI_EV_NOTE_ON : FW_MIDI_EV_NOTE_OFF; break;
        case 0x80: e.type = FW_MIDI_EV_NOTE_OFF; break;
        case 0xB0: e.type = FW_MIDI_EV_CC; break;
        case 0xE0: {
            const int v = ((int)m.d2 << 7 | m.d1) - 8192; // -8192..8191
            e.type = FW_MIDI_EV_BEND;
            e.bend = v < 0 ? (float)v / 8192.0f : (float)v / 8191.0f;
            break;
        }
        default: break;
        }
        return e;
    }
    switch (m.status) {
    case 0xF8: e.type = FW_MIDI_EV_CLOCK; break;
    case 0xFA: e.type = FW_MIDI_EV_START; break;
    case 0xFB: e.type = FW_MIDI_EV_CONTINUE; break;
    case 0xFC: e.type = FW_MIDI_EV_STOP; break;
    default: break;
    }
    return e;
}

FwMidiMsg fw_midi_note_on(int channel, int note, int velocity) {
    return (FwMidiMsg){(uint8_t)(0x90 | chan(channel)), (uint8_t)clamp7(note), (uint8_t)clamp7(velocity), 3};
}

FwMidiMsg fw_midi_note_off(int channel, int note) {
    return (FwMidiMsg){(uint8_t)(0x80 | chan(channel)), (uint8_t)clamp7(note), 0, 3};
}

FwMidiMsg fw_midi_cc(int channel, int cc, int value) {
    return (FwMidiMsg){(uint8_t)(0xB0 | chan(channel)), (uint8_t)clamp7(cc), (uint8_t)clamp7(value), 3};
}

FwMidiMsg fw_midi_bend(int channel, float amount) {
    if (amount < -1.0f) amount = -1.0f;
    if (amount > 1.0f) amount = 1.0f;
    int v = 8192 + (int)(amount < 0.0f ? amount * 8192.0f - 0.5f : amount * 8191.0f + 0.5f);
    if (v < 0) v = 0;
    if (v > 16383) v = 16383;
    return (FwMidiMsg){(uint8_t)(0xE0 | chan(channel)), (uint8_t)(v & 0x7F), (uint8_t)(v >> 7), 3};
}

FwMidiMsg fw_midi_system(uint8_t status) { return (FwMidiMsg){status, 0, 0, 1}; }

void fw_midi_note_name(int note, char* buf, int len) {
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    note = clamp7(note);
    snprintf(buf, (size_t)len, "%s%d", names[note % 12], note / 12 - 1);
}

void fw_midi_describe(FwMidiMsg m, char* buf, int len) {
    const FwMidiEvent e = fw_midi_decode(m);
    char nn[8];
    switch (e.type) {
    case FW_MIDI_EV_NOTE_ON:
        fw_midi_note_name(e.a, nn, sizeof nn);
        snprintf(buf, (size_t)len, "ch%d Note On %s %d", e.channel, nn, e.b);
        return;
    case FW_MIDI_EV_NOTE_OFF:
        fw_midi_note_name(e.a, nn, sizeof nn);
        snprintf(buf, (size_t)len, "ch%d Note Off %s", e.channel, nn);
        return;
    case FW_MIDI_EV_CC: snprintf(buf, (size_t)len, "ch%d CC%d = %d", e.channel, e.a, e.b); return;
    case FW_MIDI_EV_BEND: snprintf(buf, (size_t)len, "ch%d Bend %+.2f", e.channel, (double)e.bend); return;
    case FW_MIDI_EV_CLOCK: snprintf(buf, (size_t)len, "Clock"); return;
    case FW_MIDI_EV_START: snprintf(buf, (size_t)len, "Start"); return;
    case FW_MIDI_EV_CONTINUE: snprintf(buf, (size_t)len, "Continue"); return;
    case FW_MIDI_EV_STOP: snprintf(buf, (size_t)len, "Stop"); return;
    default: break;
    }
    if (m.status < 0xF0) {
        static const char* kinds[8] = {"", "", "Poly AT", "", "Program", "Pressure", "", ""};
        snprintf(buf, (size_t)len, "ch%d %s %d", e.channel, kinds[(m.status >> 4) & 7], m.d1);
    } else {
        snprintf(buf, (size_t)len, "System %02X", m.status);
    }
}
