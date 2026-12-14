#include "midi/midi_parser.h"

void fw_midi_parser_reset(FwMidiParser* p) {
    p->status = 0;
    p->data[0] = p->data[1] = 0;
    p->need = p->have = 0;
    p->in_sysex = 0;
}

int fw_midi_parse_byte(FwMidiParser* p, uint8_t b, FwMidiMsg* out) {
    if (b >= 0xF8) { // realtime: never touches the parser state
        if (b == 0xF8 || b == 0xFA || b == 0xFB || b == 0xFC) {
            *out = fw_midi_system(b);
            return 1;
        }
        return 0;
    }
    if (b >= 0x80) { // status byte
        p->in_sysex = 0;
        p->have = 0;
        if (b == 0xF0) {
            p->in_sysex = 1;
            p->status = 0;
            return 0;
        }
        if (b == 0xF7) { // end of sysex (or stray): nothing pending
            p->status = 0;
            return 0;
        }
        p->status = b;
        p->need = fw_midi_data_len(b);
        if (p->need == 0) { // tune request, undefined F4/F5: complete, no running status
            *out = fw_midi_system(b);
            p->status = 0;
            return b == 0xF6;
        }
        return 0;
    }
    // Data byte.
    if (p->in_sysex || p->status == 0) return 0;
    p->data[p->have++] = b;
    if (p->have < p->need) return 0;
    out->status = p->status;
    out->d1 = p->data[0];
    out->d2 = p->need == 2 ? p->data[1] : 0;
    out->len = (uint8_t)(1 + p->need);
    p->have = 0;
    if (p->status >= 0xF0) p->status = 0; // system common: no running status
    return 1;
}

int fw_midi_parse_packed(FwMidiParser* p, uint32_t packed, FwMidiMsg out[2]) {
    const uint8_t bytes[3] = {(uint8_t)(packed & 0xFF), (uint8_t)((packed >> 8) & 0x7F),
                              (uint8_t)((packed >> 16) & 0x7F)};
    int count;
    if (bytes[0] >= 0x80) {
        const int len = fw_midi_data_len(bytes[0]);
        if (len < 0) return 0; // sysex never arrives as a short message
        count = 1 + len;
    } else {
        count = p->status ? p->need - p->have : 0; // packed running status
    }
    int n = 0;
    for (int i = 0; i < count && i < 3 && n < 2; ++i)
        if (fw_midi_parse_byte(p, bytes[i], &out[n])) ++n;
    return n;
}
