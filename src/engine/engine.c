#include "engine/engine.h"

void fw_engine_init(FwEngine* e, int sample_rate) {
    fw_patch_init(&e->patch, (float)sample_rate);
    fw_recorder_init(&e->rec, sample_rate);
}

void fw_engine_render(void* engine, float* interleaved, int frames) {
    FwEngine* e = (FwEngine*)engine;
    fw_patch_render(&e->patch, interleaved, frames);
    fw_recorder_push(&e->rec, interleaved, frames);
}
