#ifndef FW_SPSC_RING_H
#define FW_SPSC_RING_H
// Lock-free single-producer / single-consumer ring of fixed-size items
// (ported to C from instrument-lab). One thread only writes, one thread only
// reads. The caller provides the storage (no allocation), its capacity in
// items must be a power of two. Never blocks: when full, write() stores what
// fits and counts the rest as dropped.
//
// Read/write positions are free-running 32-bit counters, so all slots are
// usable and wrap-around is natural.

#include <stdatomic.h>
#include <stdint.h>

typedef struct {
    unsigned char* data;
    uint32_t capacity;  // items, power of two
    uint32_t item_size; // bytes
    atomic_uint write_pos;
    atomic_uint read_pos;
    atomic_uint dropped;
} FwRing;

// Returns 0 on success, -1 if capacity is not a power of two >= 2.
int fw_ring_init(FwRing* r, void* storage, uint32_t capacity, uint32_t item_size);

// Producer side.
uint32_t fw_ring_write(FwRing* r, const void* items, uint32_t n);
uint32_t fw_ring_space(const FwRing* r);

// Consumer side.
uint32_t fw_ring_read(FwRing* r, void* items, uint32_t max);
uint32_t fw_ring_available(const FwRing* r);
// Drop everything currently waiting (consumer side).
void fw_ring_discard(FwRing* r);

uint32_t fw_ring_dropped(const FwRing* r);

#endif
