#include "engine/alloc.h"

#include <stdatomic.h>
#include <stdlib.h>

static _Thread_local int t_audio;
static atomic_long g_violations;
static atomic_long g_live;

void* fw_alloc(size_t size) {
    if (t_audio) atomic_fetch_add(&g_violations, 1);
    void* p = calloc(1, size);
    if (p) atomic_fetch_add(&g_live, 1);
    return p;
}

void fw_free(void* p) {
    if (!p) return;
    if (t_audio) atomic_fetch_add(&g_violations, 1);
    atomic_fetch_sub(&g_live, 1);
    free(p);
}

void fw_alloc_enter_audio(void) { t_audio = 1; }
void fw_alloc_leave_audio(void) { t_audio = 0; }
long fw_alloc_audio_violations(void) { return atomic_load(&g_violations); }
long fw_alloc_live(void) { return atomic_load(&g_live); }
