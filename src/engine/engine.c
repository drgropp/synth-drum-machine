#include "engine/engine.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/output.h"
#include "engine/alloc.h"

void fw_engine_init(FwEngine* e, int sample_rate) {
    e->sample_rate = (float)sample_rate;
    fw_recorder_init(&e->rec, sample_rate);
    fw_midi_inbox_init(&e->inbox, (double)sample_rate);
    fw_midi_router_init(&e->router);
    e->now = NULL;
    fw_plan_bus_init(&e->bus);
    fw_graph_init(&e->graph, (float)sample_rate, &e->bus, &e->router.learn);
    atomic_init(&e->sub_block, FW_SUB_BLOCK_DEFAULT);
    e->active = e->old = NULL;
    e->xfade_len = (int)(FW_LOAD_FADE_MS * 0.001f * (float)sample_rate);
    e->xfade_left = 0;
    e->t = 0;
}

void fw_engine_free(FwEngine* e) {
    e->active = e->old = NULL;
    fw_graph_destroy(&e->graph);
}

int fw_engine_send_at(FwEngine* e, int source, double time, FwMidiMsg msg) {
    return fw_midi_inbox_push(&e->inbox, source, time, msg);
}

int fw_engine_send(FwEngine* e, int source, FwMidiMsg msg) {
    return fw_midi_inbox_push(&e->inbox, source, e->now ? e->now() : 0.0, msg);
}

void fw_engine_pump(FwEngine* e) { fw_graph_pump(&e->graph); }

// ---------------------------------------------------------------- audio thread

static void publish_in_use(FwEngine* e) {
    const uint64_t a = e->active ? e->active->seq : 0;
    const uint64_t o = e->old ? e->old->seq : a;
    atomic_store(&e->bus.in_use_min, o < a ? o : a);
}

// Patch load: modules that keep running state (transport, held notes)
// take it over from the one they replace - same type, the same id if
// there is one, else the first of that type.
static void carry_state(FwPlan* to, const FwPlan* from) {
    for (int k = 0; k < to->n; ++k) {
        FwModule* m = to->entry[k].node->m;
        if (!m->cls->carry) continue;
        const FwModule* src = NULL;
        for (int j = 0; j < from->n; ++j) {
            const FwNode* o = from->entry[j].node;
            if (o->m->cls != m->cls) continue;
            if (o->id == to->entry[k].node->id) {
                src = o->m;
                break;
            }
            if (!src) src = o->m;
        }
        if (src) m->cls->carry(m, src);
    }
}

static void adopt(FwEngine* e) {
    FwPlan* p = atomic_exchange(&e->bus.pending, NULL);
    if (!p) return;
    if (p->xfade && e->active) { // patch load: fade the old patch out
        carry_state(p, e->active);
        e->old = e->active;      // (an older fade still running is cut short)
        e->xfade_left = e->xfade_len;
    }
    e->active = p;
    atomic_store(&e->bus.active_since, e->t);
    atomic_store(&e->bus.active_seq, p->seq);
    publish_in_use(e);
}

// What the source of an input slot reads for samples t..t+n-1: channel 1
// returned, its channels 2.. in *poly and its channel count in *ch.
static const float* slot_read(FwSrcSlot* sl, FwModule* m, int i, uint64_t t, int n, int delay, const float** poly,
                              int* ch) {
    *poly = NULL;
    *ch = 1;
    if (!sl->src) {
        const int from = m->cls->inputs ? m->cls->inputs[i].normal_from - 1 : -1;
        if (from >= 0 && from < i) { // a copy of another input: all its channels
            *poly = m->in_poly[from];
            *ch = m->in_ch[from];
            return m->in[from];
        }
        return fw_normal_buffer(m, i);
    }
    if (!sl->fb) {
        if (sl->ch) {
            *ch = atomic_load_explicit(sl->ch, memory_order_relaxed);
            *poly = sl->poly;
        }
        return sl->src;
    }
    for (int s = 0; s < n; ++s) sl->tmp[s] = sl->hist[(t + (uint64_t)s - (uint64_t)delay) & (FW_FB_RING - 1)];
    for (int c = 1; c < sl->hist_ch; ++c)
        for (int s = 0; s < n; ++s) sl->tmp_p[c - 1][s] = sl->hist_p[c - 1][(t + (uint64_t)s - (uint64_t)delay) & (FW_FB_RING - 1)];
    if (sl->hist_ch > 1) {
        *poly = &sl->tmp_p[0][0];
        *ch = sl->hist_ch;
    }
    return sl->tmp;
}

static void slot_set(FwSrcSlot* sl, FwBinding b) {
    sl->src = b.src;
    sl->fb = b.fb;
    sl->poly = b.poly;
    sl->ch = b.ch;
    memset(sl->hist, 0, sizeof sl->hist);
    if (sl->hist_ch > 1) memset(sl->hist_p, 0, sizeof sl->hist_p);
    sl->hist_ch = 1;
}

// Channel c of a source read by slot_read (the fw_in_c rule).
static const float* chan(const float* c0, const float* poly, int ch, int c) {
    if (c == 0 || ch <= 1) return c0;
    if (c >= ch) return fw_zero_buffer();
    return poly + (size_t)(c - 1) * FW_BLOCK;
}

// Point every input of one module at what it should read this sub-block,
// crossfading inputs whose source changed.
static void bind_inputs(FwEngine* e, FwPlanEntry* pe, int n, int delay) {
    FwNode* nd = pe->node;
    FwModule* m = nd->m;
    FwNodeAudio* au = nd->au;
    const int fade_len = e->graph.fade_samples;
    unsigned patched = 0;
    for (int i = 0; i < m->cls->n_in; ++i) {
        FwInputState* is = &au->in[i];
        const FwBinding b = pe->bind[i];
        FwSrcSlot* cur = &is->slot[is->cur];
        if (!au->started) {
            slot_set(cur, b);
            is->fade_left = 0;
        } else if (cur->src != b.src || cur->fb != b.fb) {
            is->cur ^= 1; // the current source becomes the one fading out
            cur = &is->slot[is->cur];
            slot_set(cur, b);
            is->fade_left = fade_len;
        }
        if (b.src) patched |= 1u << i;
        const float* cp;
        int cch;
        if (is->fade_left <= 0) {
            m->in[i] = slot_read(cur, m, i, e->t, n, delay, &cp, &cch);
            m->in_poly[i] = cp;
            m->in_ch[i] = (unsigned char)cch;
            continue;
        }
        const float *ap;
        int ach;
        const float* a = slot_read(&is->slot[is->cur ^ 1], m, i, e->t, n, delay, &ap, &ach);
        const float* c = slot_read(cur, m, i, e->t, n, delay, &cp, &cch);
        const int done = fade_len - is->fade_left;
        float g[FW_BLOCK];
        for (int s = 0; s < n; ++s) {
            const float x = fw_minf((float)(done + s + 1) / (float)fade_len, 1.0f);
            g[s] = 0.5f - 0.5f * cosf(FW_PI * x);
            is->buf[s] = a[s] + g[s] * (c[s] - a[s]);
        }
        const int nch = ach > cch ? ach : cch;
        for (int k = 1; k < nch; ++k) {
            const float* ak = chan(a, ap, ach, k);
            const float* ck = chan(c, cp, cch, k);
            for (int s = 0; s < n; ++s) is->buf_p[k - 1][s] = ak[s] + g[s] * (ck[s] - ak[s]);
        }
        is->fade_left -= n;
        m->in[i] = is->buf;
        m->in_poly[i] = nch > 1 ? &is->buf_p[0][0] : NULL;
        m->in_ch[i] = (unsigned char)nch;
    }
    m->patched = patched;
    au->started = 1;
}

// After a sub-block: feed the history rings of feedback cables.
static void record_feedback(FwEngine* e, FwPlan* p, int n) {
    for (int k = 0; k < p->n; ++k) {
        FwNode* nd = p->entry[k].node;
        for (int i = 0; i < nd->m->cls->n_in; ++i) {
            FwInputState* is = &nd->au->in[i];
            for (int j = 0; j < 2; ++j) {
                FwSrcSlot* sl = &is->slot[j];
                if (!sl->fb || !sl->src || (j != is->cur && is->fade_left <= 0)) continue;
                for (int s = 0; s < n; ++s) sl->hist[(e->t + (uint64_t)s) & (FW_FB_RING - 1)] = sl->src[s];
                if (!sl->ch) continue;
                const int ch = atomic_load_explicit(sl->ch, memory_order_relaxed);
                for (int c = 1; c < FW_MAX_CHANNELS; ++c) {
                    if (c >= ch && c >= sl->hist_ch) break;
                    const float* src = c < ch ? sl->poly + (size_t)(c - 1) * FW_BLOCK : fw_zero_buffer();
                    for (int s = 0; s < n; ++s) sl->hist_p[c - 1][(e->t + (uint64_t)s) & (FW_FB_RING - 1)] = src[s];
                }
                if (ch > sl->hist_ch) sl->hist_ch = ch; // (channels that went away read 0 V)
            }
        }
    }
}

// Run one plan for n samples; its summed OUTPUT modules into l, r.
static void run_plan(FwEngine* e, FwPlan* p, int n, int delay, float* l, float* r) {
    for (int k = 0; k < p->n; ++k) {
        bind_inputs(e, &p->entry[k], n, delay);
        p->entry[k].node->m->cls->process(p->entry[k].node->m, n);
    }
    record_feedback(e, p, n);
    if (p->n_out == 0) {
        memset(l, 0, sizeof(float) * (size_t)n);
        memset(r, 0, sizeof(float) * (size_t)n);
        return;
    }
    memcpy(l, p->outs[0]->out[FW_OUT_OUT_L], sizeof(float) * (size_t)n);
    memcpy(r, p->outs[0]->out[FW_OUT_OUT_R], sizeof(float) * (size_t)n);
    for (int o = 1; o < p->n_out; ++o)
        for (int s = 0; s < n; ++s) {
            l[s] += p->outs[o]->out[FW_OUT_OUT_L][s];
            r[s] += p->outs[o]->out[FW_OUT_OUT_R][s];
        }
}

static void render_segment(FwEngine* e, float* out, int frames, int sub) {
    while (frames > 0) {
        const int n = frames < sub ? frames : sub;
        float l[FW_BLOCK], r[FW_BLOCK];
        if (e->active) {
            run_plan(e, e->active, n, sub, l, r);
        } else {
            memset(l, 0, sizeof l);
            memset(r, 0, sizeof r);
        }
        if (e->old) {
            run_plan(e, e->old, n, sub, e->scratch[0], e->scratch[1]);
            for (int s = 0; s < n; ++s) {
                const float x = fw_minf((float)(e->xfade_len - e->xfade_left + s + 1) / (float)e->xfade_len, 1.0f);
                const float g = 0.5f - 0.5f * cosf(FW_PI * x);
                l[s] = e->scratch[0][s] + g * (l[s] - e->scratch[0][s]);
                r[s] = e->scratch[1][s] + g * (r[s] - e->scratch[1][s]);
            }
            e->xfade_left -= n;
            if (e->xfade_left <= 0) {
                e->old = NULL;
                publish_in_use(e);
            }
        }
        for (int s = 0; s < n; ++s) {
            out[2 * s] = l[s];
            out[2 * s + 1] = r[s];
        }
        out += 2 * n;
        frames -= n;
        e->t += (uint64_t)n;
    }
}

static void route(FwEngine* e, const FwMidiPlaced* ev) {
    if (e->active) fw_midi_route(&e->router, e->active->route, e->active->n, ev->msg, ev->source);
    if (e->old) fw_midi_route(&e->router, e->old->route, e->old->n, ev->msg, ev->source);
}

void fw_engine_render(void* engine, float* interleaved, int frames) {
    FwEngine* e = (FwEngine*)engine;
    fw_alloc_enter_audio();
    adopt(e);
    if (e->active) fw_midi_router_tick(&e->router, e->active->route, e->active->n);
    if (e->old) fw_midi_router_tick(&e->router, e->old->route, e->old->n);
    fw_midi_router_tick_end(&e->router);
    if (frames <= 0) {
        fw_alloc_leave_audio();
        return;
    }
    int sub = atomic_load_explicit(&e->sub_block, memory_order_relaxed);
    if (sub < 1 || sub > FW_BLOCK) sub = FW_SUB_BLOCK_DEFAULT;
    const double now = e->now ? e->now() : -1.0;

    FwMidiPlaced ev[FW_ENGINE_MAX_EVENTS];
    const int n_ev = fw_midi_inbox_collect(&e->inbox, now, frames, ev, FW_ENGINE_MAX_EVENTS);

    // Render up to each event's sample, apply it, carry on.
    int pos = 0, i = 0;
    while (pos < frames) {
        while (i < n_ev && ev[i].offset <= pos) route(e, &ev[i++]);
        const int end = i < n_ev ? ev[i].offset : frames;
        render_segment(e, interleaved + 2 * pos, end - pos, sub);
        pos = end;
    }
    fw_recorder_push(&e->rec, interleaved, frames);
    atomic_store(&e->bus.samples, e->t);
    fw_alloc_leave_audio();
}
