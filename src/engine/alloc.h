#ifndef FW_ALLOC_H
#define FW_ALLOC_H
// Every allocation of the patch engine goes through here, so it can be
// checked: the audio thread marks itself (fw_alloc_enter_audio) and any
// allocation or free made while marked is counted - the tests require that
// count to stay 0 while modules and cables change under running audio.

#include <stddef.h>

void* fw_alloc(size_t size); // zeroed
void fw_free(void* p);

void fw_alloc_enter_audio(void); // this thread is now the audio thread
void fw_alloc_leave_audio(void);

// Counters (all threads).
long fw_alloc_audio_violations(void); // allocs + frees made on the audio thread
long fw_alloc_live(void);             // allocations not yet freed

#endif
