#include "dsp/module.h"

#include <string.h>

static const float k_zeros[FW_BLOCK];

const float* fw_zero_buffer(void) { return k_zeros; }

void fw_module_init(FwModule* m, const FwModuleClass* cls, const char* label, float sample_rate) {
    m->cls = cls;
    m->label = label ? label : cls->name;
    m->sample_rate = sample_rate;
    for (int i = 0; i < FW_MAX_IN; ++i) m->in[i] = k_zeros;
    memset(m->out, 0, sizeof m->out);
    for (int i = 0; i < cls->n_params && i < FW_MAX_PARAMS; ++i) {
        fw_param_init(&m->params[i], &cls->params[i], sample_rate);
    }
    if (cls->reset) cls->reset(m);
}

int fw_connect(FwModule* src, int src_out, FwModule* dst, int dst_in) {
    if (src_out < 0 || src_out >= src->cls->n_out) return -1;
    if (dst_in < 0 || dst_in >= dst->cls->n_in) return -1;
    dst->in[dst_in] = src->out[src_out];
    return 0;
}

void fw_disconnect(FwModule* dst, int dst_in) {
    if (dst_in >= 0 && dst_in < FW_MAX_IN) dst->in[dst_in] = k_zeros;
}

int fw_input_connected(const FwModule* m, int in) { return m->in[in] != k_zeros; }

int fw_find_input(const FwModule* m, const char* name) {
    for (int i = 0; i < m->cls->n_in; ++i)
        if (strcmp(m->cls->inputs[i].name, name) == 0) return i;
    return -1;
}

int fw_find_output(const FwModule* m, const char* name) {
    for (int i = 0; i < m->cls->n_out; ++i)
        if (strcmp(m->cls->outputs[i].name, name) == 0) return i;
    return -1;
}

int fw_find_param(const FwModule* m, const char* name) {
    for (int i = 0; i < m->cls->n_params; ++i)
        if (strcmp(m->cls->params[i].name, name) == 0) return i;
    return -1;
}
