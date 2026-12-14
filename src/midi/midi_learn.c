#include "midi/midi_learn.h"

#define MAPPED 0x10000u

static unsigned pack(int channel, int cc) {
    return MAPPED | (unsigned)((channel - 1) & 15) << 8 | (unsigned)(cc & 127);
}

static void bump(FwMidiLearn* l) { atomic_fetch_add_explicit(&l->version, 1u, memory_order_release); }

void fw_learn_init(FwMidiLearn* l) {
    for (int i = 0; i < FW_LEARN_SLOTS; ++i) atomic_init(&l->map[i], 0u);
    atomic_init(&l->armed, FW_LEARN_NONE);
    atomic_init(&l->version, 0u);
}

void fw_learn_arm(FwMidiLearn* l, int slot) {
    if (slot >= 0 && slot < FW_LEARN_SLOTS) atomic_store(&l->armed, slot);
}

void fw_learn_cancel(FwMidiLearn* l) { atomic_store(&l->armed, FW_LEARN_NONE); }

int fw_learn_armed(const FwMidiLearn* l) { return atomic_load(&((FwMidiLearn*)l)->armed); }

void fw_learn_set(FwMidiLearn* l, int slot, int channel, int cc) {
    if (slot < 0 || slot >= FW_LEARN_SLOTS || channel < 1 || channel > 16 || cc < 0 || cc > 127) return;
    atomic_store(&l->map[slot], pack(channel, cc));
    bump(l);
}

void fw_learn_clear(FwMidiLearn* l, int slot) {
    if (slot < 0 || slot >= FW_LEARN_SLOTS) return;
    atomic_store(&l->map[slot], 0u);
    bump(l);
}

void fw_learn_clear_all(FwMidiLearn* l) {
    for (int i = 0; i < FW_LEARN_SLOTS; ++i) atomic_store(&l->map[i], 0u);
    bump(l);
}

unsigned fw_learn_version(const FwMidiLearn* l) {
    return atomic_load_explicit(&((FwMidiLearn*)l)->version, memory_order_acquire);
}

int fw_learn_get(const FwMidiLearn* l, int slot, int* channel, int* cc) {
    if (slot < 0 || slot >= FW_LEARN_SLOTS) return 0;
    const unsigned v = atomic_load_explicit(&((FwMidiLearn*)l)->map[slot], memory_order_relaxed);
    if (!(v & MAPPED)) return 0;
    if (channel) *channel = (int)((v >> 8) & 15) + 1;
    if (cc) *cc = (int)(v & 127);
    return 1;
}

int fw_learn_cc(FwMidiLearn* l, int channel, int cc, int* out, int max) {
    const int armed = atomic_exchange(&l->armed, FW_LEARN_NONE);
    if (armed != FW_LEARN_NONE) fw_learn_set(l, armed, channel, cc);
    const unsigned key = pack(channel, cc);
    int n = 0;
    for (int i = 0; i < FW_LEARN_SLOTS && n < max; ++i)
        if (atomic_load_explicit(&l->map[i], memory_order_relaxed) == key) out[n++] = i;
    return n;
}

int fw_learn_uses(const FwMidiLearn* l, int channel, int cc) {
    const unsigned key = pack(channel, cc);
    for (int i = 0; i < FW_LEARN_SLOTS; ++i)
        if (atomic_load_explicit(&((FwMidiLearn*)l)->map[i], memory_order_relaxed) == key) return 1;
    return 0;
}
