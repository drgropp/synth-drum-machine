#include "dsp/rack.h"

void fw_rack_init(FwRack* r) { r->count = 0; }

int fw_rack_add(FwRack* r, FwModule* m) {
    if (r->count >= FW_RACK_MAX) return -1;
    r->modules[r->count] = m;
    return r->count++;
}

void fw_rack_process(FwRack* r, int n) {
    for (int i = 0; i < r->count; ++i) fw_module_process(r->modules[i], n);
}
