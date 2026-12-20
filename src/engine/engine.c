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
    e->voice_skip = 1;
    e->skip_cur = 0;
    e->skips = 0;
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
        m->in_src[i] = b.mod; // (the new source while crossfading)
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

// ---------------------------------------------------------------- voice skipping
//
// Which channels of a voice-chain module (FW_MODF_VOICE) anything will hear
// this sub-block (dsp/module.h). Worked out just before the module runs,
// from what has run so far: a cable is followed downstream to its
// consumers; a VCA whose gain is exactly 0 on a channel (its cv from an
// envelope that is quiet there) doesn't hear that channel of its input; a
// voice-chain consumer hears what its own consumers hear; anything else
// hears every channel it reads. Cables that are crossfading, feedback
// cables and a patch-load fade switch it off (everything is heard).

typedef struct {
    FwEngine* e;
    FwPlan* p;
} SkipCtx;

static int voice_mode(const FwModule* m) {
    return (m->cls->flags & FW_MODF_VOICE) && m->cls->n_out > 0 && fw_out_channels(m, 0) > 1;
}

static FwPeek peek_for(SkipCtx* sc, int k, int n);

static int peek_known(const FwPeek* pk, int i, const FwBinding** bo) {
    const SkipCtx* sc = (const SkipCtx*)pk->ctx;
    const FwPlanEntry* pe = &sc->p->entry[pk->node];
    if (i < 0 || i >= pe->node->m->cls->n_in) return 0;
    const FwBinding* b = &pe->bind[i];
    *bo = b;
    if (!b->src) return pe->node->m->cls->inputs[i].normal_from == 0; // (a copied input: not followed)
    return !b->fb && b->src_k >= 0 && b->src_k < sc->e->skip_cur;   // its source has run this sub-block
}

static const float* peek_in(const FwPeek* pk, int i, int c) {
    const FwBinding* b;
    if (!peek_known(pk, i, &b)) return NULL;
    const FwModule* m = ((const SkipCtx*)pk->ctx)->p->entry[pk->node].node->m;
    if (!b->src) return fw_normal_buffer(m, i);
    const int ch = b->ch ? atomic_load_explicit(b->ch, memory_order_relaxed) : 1;
    return chan(b->src, b->poly, ch, c);
}

static int peek_in_ch(const FwPeek* pk, int i) {
    const FwBinding* b;
    if (!peek_known(pk, i, &b)) return -1;
    return b->src && b->ch ? atomic_load_explicit(b->ch, memory_order_relaxed) : 1;
}

static uint16_t peek_in_quiet(const FwPeek* pk, int i) {
    SkipCtx* sc = (SkipCtx*)pk->ctx;
    const FwPlanEntry* pe = &sc->p->entry[pk->node];
    if (i < 0 || i >= pe->node->m->cls->n_in) return 0;
    const FwBinding* b = &pe->bind[i];
    // Only a source that says so (an envelope that has finished): an
    // unpatched cv is 0 V too, but a voice held behind it is still playing
    // and must be there, as it was, when a cable comes back.
    if (!b->src || b->fb || b->src_k < 0) return 0;
    const FwModule* src = sc->p->entry[b->src_k].node->m;
    if (!src->cls->quiet) return 0;
    const FwPeek spk = peek_for(sc, b->src_k, pk->n);
    return src->cls->quiet(src, b->src_port, pk->n, b->src_k < sc->e->skip_cur, &spk);
}

static FwPeek peek_for(SkipCtx* sc, int k, int n) {
    return (FwPeek){peek_in, peek_in_ch, peek_in_quiet, sc, k, n};
}

// The channels of entry k's outputs that something downstream will hear.
static uint16_t need_of(SkipCtx* sc, int k, int n) {
    FwPlan* p = sc->p;
    FwNodeAudio* au = p->entry[k].node->au;
    const uint64_t stamp = sc->e->t + 1;
    if (au->need_at == stamp) return au->need;
    uint16_t need = 0;
    for (int k2 = k + 1; k2 < p->n && need != 0xFFFFu; ++k2) {
        const FwModule* m2 = p->entry[k2].node->m;
        for (int i = 0; i < m2->cls->n_in && need != 0xFFFFu; ++i) {
            const FwBinding* b = &p->entry[k2].bind[i];
            if (b->src_k != k || !b->src) continue;
            if (m2->cls->deaf) {
                const FwPeek pk = peek_for(sc, k2, n);
                need |= (uint16_t)~m2->cls->deaf(m2, i, n, &pk);
            } else if (voice_mode(m2)) {
                need |= need_of(sc, k2, n);
            } else if (m2->cls->flags & FW_MODF_POLY) {
                need = 0xFFFFu;
            } else {
                need |= 1u; // a mono module reads channel 1 only
            }
        }
    }
    // Feedback cables from it (to itself or earlier entries): heard.
    for (int k2 = 0; k2 <= k && need != 0xFFFFu; ++k2)
        for (int i = 0; i < p->entry[k2].node->m->cls->n_in; ++i)
            if (p->entry[k2].bind[i].src_k == k && p->entry[k2].bind[i].src) need = 0xFFFFu;
    au->need_at = stamp;
    au->need = need;
    return need;
}

// Whether skipping can be worked out this sub-block: a poly voice chain
// running, no cable crossfading or about to, no patch-load fade.
static int skip_possible(FwEngine* e, FwPlan* p) {
    if (!e->voice_skip || e->old) return 0;
    int any = 0;
    for (int k = 0; k < p->n && !any; ++k) any = voice_mode(p->entry[k].node->m);
    if (!any) return 0;
    for (int k = 0; k < p->n; ++k) {
        const FwNode* nd = p->entry[k].node;
        if (!nd->au->started) return 0;
        for (int i = 0; i < nd->m->cls->n_in; ++i) {
            const FwInputState* is = &nd->au->in[i];
            const FwSrcSlot* cur = &is->slot[is->cur];
            if (is->fade_left > 0 || cur->src != p->entry[k].bind[i].src || cur->fb != p->entry[k].bind[i].fb) return 0;
        }
    }
    return 1;
}

// Run one plan for n samples; its summed OUTPUT modules into l, r.
static void run_plan(FwEngine* e, FwPlan* p, int n, int delay, float* l, float* r) {
    SkipCtx sc = {e, p};
    const int skip = skip_possible(e, p);
    for (int k = 0; k < p->n; ++k) {
        bind_inputs(e, &p->entry[k], n, delay);
        FwModule* m = p->entry[k].node->m;
        m->skip = 0;
        if (skip && voice_mode(m)) {
            e->skip_cur = k;
            const int nch = fw_out_channels(m, 0);
            m->skip = (uint16_t)(~need_of(&sc, k, n) & ((1u << nch) - 1u));
            for (uint16_t b = m->skip; b; b &= (uint16_t)(b - 1)) ++e->skips;
        }
        m->cls->process(m, n);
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
