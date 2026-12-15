#include "dsp/module.h"

#include <string.h>

static const float k_zeros[FW_BLOCK];

const float* fw_zero_buffer(void) { return k_zeros; }

void fw_module_init(FwModule* m, const FwModuleClass* cls, const char* label, float sample_rate) {
    m->cls = cls;
    m->label = label ? label : cls->name;
    m->sample_rate = sample_rate;
    m->patched = 0;
    atomic_init(&m->data_seq, 0u);
    for (int i = 0; i < FW_MAX_IN; ++i) {
        const float v = i < cls->n_in && cls->inputs ? cls->inputs[i].normal : 0.0f;
        for (int s = 0; s < FW_BLOCK; ++s) m->normals[i][s] = v;
    }
    fw_module_renormal(m);
    memset(m->out, 0, sizeof m->out);
    for (int i = 0; i < cls->n_params && i < FW_MAX_PARAMS; ++i) {
        fw_param_init(&m->params[i], &cls->params[i], sample_rate);
    }
    if (cls->reset) cls->reset(m);
}

uint32_t fw_data_get(const FwModule* m, int i) {
    if (i < 0 || i >= m->cls->n_data) return 0;
    return atomic_load_explicit(&fw_data_words(m)[i], memory_order_acquire);
}

void fw_data_write(FwModule* m, int first, const uint32_t* w, int n) {
    atomic_fetch_add_explicit(&m->data_seq, 1u, memory_order_acq_rel); // odd: writing
    atomic_thread_fence(memory_order_release);
    for (int k = 0; k < n; ++k)
        if (first + k >= 0 && first + k < m->cls->n_data)
            atomic_store_explicit(&fw_data_words(m)[first + k], w[k], memory_order_relaxed);
    atomic_fetch_add_explicit(&m->data_seq, 1u, memory_order_release); // even: done
}

void fw_data_set(FwModule* m, int i, uint32_t v) { fw_data_write(m, i, &v, 1); }

int fw_data_read(const FwModule* m, int first, uint32_t* out, int n) {
    FwModule* mm = (FwModule*)m;
    const unsigned s0 = atomic_load_explicit(&mm->data_seq, memory_order_acquire);
    if (s0 & 1u) return 0;
    for (int k = 0; k < n; ++k)
        out[k] = first + k >= 0 && first + k < m->cls->n_data
                     ? atomic_load_explicit(&fw_data_words(m)[first + k], memory_order_relaxed)
                     : 0u;
    atomic_thread_fence(memory_order_acquire);
    return atomic_load_explicit(&mm->data_seq, memory_order_relaxed) == s0;
}

const float* fw_normal_buffer(const FwModule* m, int in) {
    if (in < 0 || in >= m->cls->n_in || !m->cls->inputs || m->cls->inputs[in].normal == 0.0f) return k_zeros;
    return m->normals[in];
}

void fw_module_renormal(FwModule* m) {
    for (int i = 0; i < FW_MAX_IN; ++i)
        if (!(m->patched & (1u << i))) m->in[i] = fw_normal_buffer(m, i);
    for (int i = 0; i < m->cls->n_in && m->cls->inputs; ++i) {
        const int from = m->cls->inputs[i].normal_from - 1;
        if (!(m->patched & (1u << i)) && from >= 0 && from < m->cls->n_in) m->in[i] = m->in[from];
    }
}

int fw_connect(FwModule* src, int src_out, FwModule* dst, int dst_in) {
    if (src_out < 0 || src_out >= src->cls->n_out) return -1;
    if (dst_in < 0 || dst_in >= dst->cls->n_in) return -1;
    dst->in[dst_in] = src->out[src_out];
    dst->patched |= 1u << dst_in;
    fw_module_renormal(dst);
    return 0;
}

void fw_set_input(FwModule* dst, int dst_in, const float* buf) {
    if (dst_in < 0 || dst_in >= dst->cls->n_in || !buf) return;
    dst->in[dst_in] = buf;
    dst->patched |= 1u << dst_in;
    fw_module_renormal(dst);
}

void fw_disconnect(FwModule* dst, int dst_in) {
    if (dst_in < 0 || dst_in >= FW_MAX_IN) return;
    dst->patched &= ~(1u << dst_in);
    fw_module_renormal(dst);
}

int fw_input_connected(const FwModule* m, int in) { return in >= 0 && in < FW_MAX_IN && (m->patched >> in) & 1u; }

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
