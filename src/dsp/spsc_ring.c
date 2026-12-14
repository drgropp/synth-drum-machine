#include "dsp/spsc_ring.h"

#include <string.h>

int fw_ring_init(FwRing* r, void* storage, uint32_t capacity, uint32_t item_size) {
    if (capacity < 2 || (capacity & (capacity - 1)) != 0 || item_size == 0) return -1;
    r->data = (unsigned char*)storage;
    r->capacity = capacity;
    r->item_size = item_size;
    atomic_init(&r->write_pos, 0u);
    atomic_init(&r->read_pos, 0u);
    atomic_init(&r->dropped, 0u);
    return 0;
}

uint32_t fw_ring_space(const FwRing* r) {
    FwRing* m = (FwRing*)r;
    uint32_t w = atomic_load_explicit(&m->write_pos, memory_order_relaxed);
    uint32_t rd = atomic_load_explicit(&m->read_pos, memory_order_acquire);
    return r->capacity - (w - rd);
}

uint32_t fw_ring_available(const FwRing* r) {
    FwRing* m = (FwRing*)r;
    uint32_t w = atomic_load_explicit(&m->write_pos, memory_order_acquire);
    uint32_t rd = atomic_load_explicit(&m->read_pos, memory_order_relaxed);
    return w - rd;
}

// Copy n items between the ring and a flat buffer, handling the wrap.
static void copy_in(FwRing* r, uint32_t pos, const unsigned char* src, uint32_t n) {
    uint32_t idx = pos & (r->capacity - 1);
    uint32_t first = r->capacity - idx;
    if (first > n) first = n;
    memcpy(r->data + (size_t)idx * r->item_size, src, (size_t)first * r->item_size);
    if (n > first) memcpy(r->data, src + (size_t)first * r->item_size, (size_t)(n - first) * r->item_size);
}

static void copy_out(FwRing* r, uint32_t pos, unsigned char* dst, uint32_t n) {
    uint32_t idx = pos & (r->capacity - 1);
    uint32_t first = r->capacity - idx;
    if (first > n) first = n;
    memcpy(dst, r->data + (size_t)idx * r->item_size, (size_t)first * r->item_size);
    if (n > first) memcpy(dst + (size_t)first * r->item_size, r->data, (size_t)(n - first) * r->item_size);
}

uint32_t fw_ring_write(FwRing* r, const void* items, uint32_t n) {
    uint32_t w = atomic_load_explicit(&r->write_pos, memory_order_relaxed);
    uint32_t rd = atomic_load_explicit(&r->read_pos, memory_order_acquire);
    uint32_t space = r->capacity - (w - rd);
    uint32_t k = n < space ? n : space;
    if (k) copy_in(r, w, (const unsigned char*)items, k);
    atomic_store_explicit(&r->write_pos, w + k, memory_order_release);
    if (k < n) atomic_fetch_add_explicit(&r->dropped, n - k, memory_order_relaxed);
    return k;
}

uint32_t fw_ring_read(FwRing* r, void* items, uint32_t max) {
    uint32_t rd = atomic_load_explicit(&r->read_pos, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&r->write_pos, memory_order_acquire);
    uint32_t avail = w - rd;
    uint32_t k = max < avail ? max : avail;
    if (k) copy_out(r, rd, (unsigned char*)items, k);
    atomic_store_explicit(&r->read_pos, rd + k, memory_order_release);
    return k;
}

void fw_ring_discard(FwRing* r) {
    uint32_t w = atomic_load_explicit(&r->write_pos, memory_order_acquire);
    atomic_store_explicit(&r->read_pos, w, memory_order_release);
}

uint32_t fw_ring_dropped(const FwRing* r) {
    return atomic_load_explicit(&((FwRing*)r)->dropped, memory_order_relaxed);
}
