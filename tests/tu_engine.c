#include "tu_engine.h"

#include <string.h>

void tu_adopt(FwEngine* e) {
    float st[2];
    fw_engine_render(e, st, 0);
}

void tu_engine_empty(FwEngine* e, int sample_rate) {
    fw_engine_free(e);
    fw_engine_init(e, sample_rate);
}

void tu_engine_classic(FwEngine* e, int sample_rate) {
    tu_engine_empty(e, sample_rate);
    fw_patch_load_classic(e);
    tu_adopt(e);
}

void tu_engine_default(FwEngine* e, int sample_rate) {
    tu_engine_empty(e, sample_rate);
    fw_patch_load_default(e);
    tu_adopt(e);
}

FwModule* tu_mod(FwEngine* e, const char* label) {
    for (int i = 0; i < e->graph.n_nodes; ++i)
        if (strcmp(e->graph.node[i]->label, label) == 0) return e->graph.node[i]->m;
    return NULL;
}

int tu_id(FwEngine* e, const char* label) {
    for (int i = 0; i < e->graph.n_nodes; ++i)
        if (strcmp(e->graph.node[i]->label, label) == 0) return e->graph.node[i]->id;
    return -1;
}

void tu_route(FwEngine* e, FwMidiMsg msg) {
    if (!e->active) tu_adopt(e);
    if (e->active) fw_midi_route(&e->router, e->active->route, e->active->n, msg, FW_MIDI_SRC_DEVICE);
}

int tu_set(FwModule* m, const char* param, float value) {
    const int i = fw_find_param(m, param);
    if (i < 0) return -1;
    fw_param_set_value(&m->params[i], value);
    fw_param_snap(&m->params[i]);
    return 0;
}
