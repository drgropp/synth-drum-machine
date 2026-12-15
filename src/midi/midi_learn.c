#include "midi/midi_learn.h"

#include <stddef.h>

// Entry: bit 62 = used | id << 24 | param << 16 | (channel - 1) << 8 | cc
#define USED (1ull << 62)
#define TARGET_MASK (0x3FFFFFFFFFull << 16) // id + param
#define CTRL_MASK 0xFFFFull                  // channel + cc

static uint64_t pack_target(int id, int param) {
    return USED | ((uint64_t)(uint32_t)id & 0x3FFFFFFFull) << 24 | ((uint64_t)param & 0xFF) << 16;
}
static uint64_t pack_ctrl(int channel, int cc) { return (uint64_t)((channel - 1) & 15) << 8 | (uint64_t)(cc & 127); }
static FwLearnTarget unpack_target(uint64_t v) {
    return (FwLearnTarget){(int)((v >> 24) & 0x3FFFFFFFull), (int)((v >> 16) & 0xFF)};
}

static void bump(FwMidiLearn* l) { atomic_fetch_add_explicit(&l->version, 1u, memory_order_release); }

void fw_learn_init(FwMidiLearn* l) {
    for (int i = 0; i < FW_LEARN_MAX; ++i) atomic_init(&l->map[i], 0ull);
    atomic_init(&l->armed, 0ull);
    atomic_init(&l->version, 0u);
}

void fw_learn_arm(FwMidiLearn* l, int id, int param) {
    if (id > 0 && param >= 0 && param < 256) atomic_store(&l->armed, pack_target(id, param));
}

void fw_learn_cancel(FwMidiLearn* l) { atomic_store(&l->armed, 0ull); }

int fw_learn_armed(const FwMidiLearn* l, FwLearnTarget* t) {
    const uint64_t v = atomic_load(&((FwMidiLearn*)l)->armed);
    if (!v) return 0;
    if (t) *t = unpack_target(v);
    return 1;
}

static int find_target(FwMidiLearn* l, uint64_t target) {
    for (int i = 0; i < FW_LEARN_MAX; ++i)
        if ((atomic_load_explicit(&l->map[i], memory_order_relaxed) & (USED | TARGET_MASK)) == target) return i;
    return -1;
}

static int set_packed(FwMidiLearn* l, uint64_t target, uint64_t ctrl) {
    int i = find_target(l, target);
    for (int k = 0; i < 0 && k < FW_LEARN_MAX; ++k)
        if (atomic_load_explicit(&l->map[k], memory_order_relaxed) == 0) i = k;
    if (i < 0) return -1;
    atomic_store(&l->map[i], target | ctrl);
    bump(l);
    return 0;
}

int fw_learn_set(FwMidiLearn* l, int id, int param, int channel, int cc) {
    if (id <= 0 || param < 0 || param > 255 || channel < 1 || channel > 16 || cc < 0 || cc > 127) return -1;
    return set_packed(l, pack_target(id, param), pack_ctrl(channel, cc));
}

void fw_learn_clear(FwMidiLearn* l, int id, int param) {
    const int i = find_target(l, pack_target(id, param));
    if (i >= 0) {
        atomic_store(&l->map[i], 0ull);
        bump(l);
    }
}

void fw_learn_clear_module(FwMidiLearn* l, int id) {
    for (int i = 0; i < FW_LEARN_MAX; ++i) {
        const uint64_t v = atomic_load(&l->map[i]);
        if (v && unpack_target(v).id == id) atomic_store(&l->map[i], 0ull);
    }
    bump(l);
}

void fw_learn_clear_all(FwMidiLearn* l) {
    for (int i = 0; i < FW_LEARN_MAX; ++i) atomic_store(&l->map[i], 0ull);
    bump(l);
}

unsigned fw_learn_version(const FwMidiLearn* l) {
    return atomic_load_explicit(&((FwMidiLearn*)l)->version, memory_order_acquire);
}

int fw_learn_entry(const FwMidiLearn* l, int i, FwLearnTarget* t, int* channel, int* cc) {
    if (i < 0 || i >= FW_LEARN_MAX) return 0;
    const uint64_t v = atomic_load_explicit(&((FwMidiLearn*)l)->map[i], memory_order_relaxed);
    if (!v) return 0;
    if (t) *t = unpack_target(v);
    if (channel) *channel = (int)((v >> 8) & 15) + 1;
    if (cc) *cc = (int)(v & 127);
    return 1;
}

int fw_learn_get(const FwMidiLearn* l, int id, int param, int* channel, int* cc) {
    const int i = find_target((FwMidiLearn*)l, pack_target(id, param));
    return i >= 0 && fw_learn_entry(l, i, NULL, channel, cc);
}

int fw_learn_cc(FwMidiLearn* l, int channel, int cc, FwLearnTarget* out, int max) {
    const uint64_t armed = atomic_exchange(&l->armed, 0ull);
    const uint64_t ctrl = pack_ctrl(channel, cc);
    if (armed) set_packed(l, armed & (USED | TARGET_MASK), ctrl);
    int n = 0;
    for (int i = 0; i < FW_LEARN_MAX && n < max; ++i) {
        const uint64_t v = atomic_load_explicit(&l->map[i], memory_order_relaxed);
        if (v && (v & CTRL_MASK) == ctrl) out[n++] = unpack_target(v);
    }
    return n;
}

int fw_learn_uses(const FwMidiLearn* l, int channel, int cc) {
    const uint64_t ctrl = pack_ctrl(channel, cc);
    for (int i = 0; i < FW_LEARN_MAX; ++i) {
        const uint64_t v = atomic_load_explicit(&((FwMidiLearn*)l)->map[i], memory_order_relaxed);
        if (v && (v & CTRL_MASK) == ctrl) return 1;
    }
    return 0;
}
