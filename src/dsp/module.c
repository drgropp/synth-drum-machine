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
    for (int j = 0; j < FW_MAX_OUT; ++j) {
        m->poly_out[j] = NULL;
        atomic_init(&m->out_ch[j], (unsigned char)1);
    }
    for (int i = 0; i < FW_MAX_IN; ++i) {
        m->in_poly[i] = NULL;
        m->in_ch[i] = 1;
        m->in_src[i] = NULL;
    }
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

int fw_poly_channels(const FwModule* m) {
    int n = 1;
    for (int i = 0; i < m->cls->n_in; ++i)
        if (m->in_ch[i] > n) n = m->in_ch[i];
    return n;
}

int fw_poly_channels_of(const FwModule* m, unsigned mask) {
    int n = 1;
    for (int i = 0; i < m->cls->n_in; ++i)
        if (((mask >> i) & 1u) && m->in_ch[i] > n) n = m->in_ch[i];
    return n;
}

void fw_module_poly_out(FwModule* m, int j, float (*buf)[FW_BLOCK]) {
    if (j < 0 || j >= FW_MAX_OUT) return;
    m->poly_out[j] = &buf[0][0];
    memset(buf, 0, sizeof(float) * (FW_MAX_CHANNELS - 1) * FW_BLOCK);
}

void fw_connect_poly(FwModule* src, int src_out, FwModule* dst, int dst_in) {
    if (fw_connect(src, src_out, dst, dst_in) != 0) return;
    dst->in_src[dst_in] = src;
    dst->in_src_port[dst_in] = (unsigned char)src_out;
    fw_poly_refresh(dst);
}

void fw_poly_refresh(FwModule* dst) {
    for (int i = 0; i < FW_MAX_IN; ++i) {
        const FwModule* s = dst->in_src[i];
        if (!s || !(dst->patched & (1u << i))) {
            dst->in_ch[i] = 1, dst->in_poly[i] = NULL;
            continue;
        }
        const int j = dst->in_src_port[i];
        dst->in_poly[i] = s->poly_out[j];
        dst->in_ch[i] = (unsigned char)(s->poly_out[j] ? fw_out_channels(s, j) : 1);
    }
    // A normalled input carries its source input's channels (as the engine's).
    for (int i = 0; i < dst->cls->n_in && dst->cls->inputs; ++i) {
        const int from = dst->cls->inputs[i].normal_from - 1;
        if (!(dst->patched & (1u << i)) && from >= 0 && from < dst->cls->n_in)
            dst->in_ch[i] = dst->in_ch[from], dst->in_poly[i] = dst->in_poly[from];
    }
}

int fw_connect(FwModule* src, int src_out, FwModule* dst, int dst_in) {
    if (src_out < 0 || src_out >= src->cls->n_out) return -1;
    if (dst_in < 0 || dst_in >= dst->cls->n_in) return -1;
    dst->in[dst_in] = src->out[src_out];
    dst->patched |= 1u << dst_in;
    dst->in_src[dst_in] = NULL, dst->in_ch[dst_in] = 1, dst->in_poly[dst_in] = NULL;
    fw_module_renormal(dst);
    return 0;
}

void fw_set_input(FwModule* dst, int dst_in, const float* buf) {
    if (dst_in < 0 || dst_in >= dst->cls->n_in || !buf) return;
    dst->in[dst_in] = buf;
    dst->patched |= 1u << dst_in;
    dst->in_src[dst_in] = NULL, dst->in_ch[dst_in] = 1, dst->in_poly[dst_in] = NULL;
    fw_module_renormal(dst);
}

void fw_disconnect(FwModule* dst, int dst_in) {
    if (dst_in < 0 || dst_in >= FW_MAX_IN) return;
    dst->patched &= ~(1u << dst_in);
    dst->in_src[dst_in] = NULL;
    dst->in_ch[dst_in] = 1, dst->in_poly[dst_in] = NULL;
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
