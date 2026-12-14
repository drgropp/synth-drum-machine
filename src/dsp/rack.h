#ifndef FW_RACK_H
#define FW_RACK_H
// A rack: an ordered list of modules, processed in that order each block.
// Modules are owned elsewhere (the rack stores pointers, never allocates).
// A connection from a later module to an earlier one reads the previous
// block's output: a one-block delay, as in any block-based modular.

#include "dsp/module.h"

#define FW_RACK_MAX 32

typedef struct {
    FwModule* modules[FW_RACK_MAX];
    int count;
} FwRack;

void fw_rack_init(FwRack* r);
int fw_rack_add(FwRack* r, FwModule* m); // returns index, or -1 if full
// Process every module for n (1..FW_BLOCK) samples.
void fw_rack_process(FwRack* r, int n);

#endif
