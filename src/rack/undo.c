#include "rack/undo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void step_free(RkStep* s) {
    for (int i = 0; i < s->n; ++i)
        if (s->a[i].kind == RK_A_MODULE) rk_snap_module_free(s->a[i].snap);
    free(s->a);
    memset(s, 0, sizeof *s);
}

void rk_undo_init(RkUndo* u) { memset(u, 0, sizeof *u); }

void rk_undo_clear(RkUndo* u) {
    for (int i = 0; i < u->n_undo; ++i) step_free(&u->undo[i]);
    for (int i = 0; i < u->n_redo; ++i) step_free(&u->redo[i]);
    step_free(&u->cur);
    u->n_undo = u->n_redo = 0;
    u->open = 0;
    u->n_remap = 0;
}

void rk_undo_free(RkUndo* u) {
    rk_undo_clear(u);
    free(u->undo);
    free(u->redo);
    free(u->remap);
    memset(u, 0, sizeof *u);
}

int rk_undo_resolve(const RkUndo* u, int id) {
    // Follow the chain (a module can be brought back more than once).
    for (int guard = 0; guard < 64; ++guard) {
        int next = -1;
        for (int i = u->n_remap - 1; i >= 0; --i)
            if (u->remap[2 * i] == id) {
                next = u->remap[2 * i + 1];
                break;
            }
        if (next < 0 || next == id) return id;
        id = next;
    }
    return id;
}

static void add_remap(RkUndo* u, int from, int to) {
    if (u->n_remap == u->cap_remap) {
        const int cap = u->cap_remap ? 2 * u->cap_remap : 16;
        int* p = realloc(u->remap, sizeof(int) * 2 * (size_t)cap);
        if (!p) return;
        u->remap = p;
        u->cap_remap = cap;
    }
    u->remap[2 * u->n_remap] = from;
    u->remap[2 * u->n_remap + 1] = to;
    ++u->n_remap;
}

// ---------------------------------------------------------------- recording

void rk_undo_begin(RkUndo* u, const char* what) {
    if (u->open) rk_undo_end(u);
    step_free(&u->cur);
    snprintf(u->cur.what, sizeof u->cur.what, "%s", what ? what : "edit");
    u->open = 1;
}

void rk_undo_begin_group(RkUndo* u, const char* what, uint64_t group) {
    if (u->open) rk_undo_end(u);
    if (group && u->n_redo == 0 && u->n_undo > 0 && u->undo[u->n_undo - 1].group == group) {
        step_free(&u->cur);
        u->cur = u->undo[--u->n_undo]; // reopened: rk_undo_end puts it back on top
        u->open = 1;
        return;
    }
    rk_undo_begin(u, what);
    u->cur.group = group;
}

static RkAction* push_action(RkUndo* u) {
    RkStep* s = &u->cur;
    if (s->n == s->cap) {
        const int cap = s->cap ? 2 * s->cap : 8;
        RkAction* a = realloc(s->a, sizeof(RkAction) * (size_t)cap);
        if (!a) return NULL;
        s->a = a;
        s->cap = cap;
    }
    RkAction* a = &s->a[s->n++];
    memset(a, 0, sizeof *a);
    return a;
}

void rk_undo_add_module(RkUndo* u, int present_after, RkModuleSnap* snap) {
    if (!snap) return;
    RkAction* a = u->open ? push_action(u) : NULL;
    if (!a) {
        rk_snap_module_free(snap);
        return;
    }
    a->kind = RK_A_MODULE;
    a->present_after = present_after;
    a->snap = snap;
    a->id = snap->id;
}

void rk_undo_add_cable(RkUndo* u, int dst_id, int dst_port, RkEnd before, RkEnd after) {
    if (!u->open || (before.src_id == after.src_id && (before.src_id == 0 || before.src_port == after.src_port)))
        return;
    // Merge with an earlier action on the same input in this step.
    for (int i = 0; i < u->cur.n; ++i) {
        RkAction* a = &u->cur.a[i];
        if (a->kind == RK_A_CABLE && a->id == dst_id && a->index == dst_port) {
            a->after = after;
            const RkEnd x = a->before;
            if (x.src_id == after.src_id && (x.src_id == 0 || x.src_port == after.src_port))
                u->cur.a[i] = u->cur.a[--u->cur.n]; // back where it was: nothing to undo
            return;
        }
    }
    RkAction* a = push_action(u);
    if (!a) return;
    a->kind = RK_A_CABLE;
    a->id = dst_id;
    a->index = dst_port;
    a->before = before;
    a->after = after;
}

void rk_undo_add_param(RkUndo* u, int id, int param, float before, float after) {
    if (!u->open || before == after) return;
    RkAction* a = push_action(u);
    if (!a) return;
    a->kind = RK_A_PARAM;
    a->id = id;
    a->index = param;
    a->before_v = before;
    a->after_v = after;
}

void rk_undo_add_move(RkUndo* u, int id, int bx, int by, int ax, int ay) {
    if (!u->open || (bx == ax && by == ay)) return;
    RkAction* a = push_action(u);
    if (!a) return;
    a->kind = RK_A_MOVE;
    a->id = id;
    a->bx = bx, a->by = by, a->ax = ax, a->ay = ay;
}

void rk_undo_add_data(RkUndo* u, int id, int index, uint32_t before, uint32_t after) {
    if (!u->open || before == after) return;
    for (int i = 0; i < u->cur.n; ++i) {
        RkAction* a = &u->cur.a[i];
        if (a->kind == RK_A_DATA && a->id == id && a->index == index) {
            a->after_w = after;
            if (a->before_w == after) u->cur.a[i] = u->cur.a[--u->cur.n];
            return;
        }
    }
    RkAction* a = push_action(u);
    if (!a) return;
    a->kind = RK_A_DATA;
    a->id = id;
    a->index = index;
    a->before_w = before;
    a->after_w = after;
}

static int push_step(RkStep** list, int* n, RkStep* s) {
    RkStep* p = realloc(*list, sizeof(RkStep) * (size_t)(*n + 1));
    if (!p) return -1;
    *list = p;
    p[(*n)++] = *s;
    memset(s, 0, sizeof *s);
    return 0;
}

void rk_undo_end(RkUndo* u) {
    if (!u->open) return;
    u->open = 0;
    if (u->cur.n == 0) {
        step_free(&u->cur);
        return;
    }
    for (int i = 0; i < u->n_redo; ++i) step_free(&u->redo[i]);
    u->n_redo = 0;
    if (u->n_undo == RK_UNDO_MAX) { // drop the oldest
        step_free(&u->undo[0]);
        memmove(u->undo, u->undo + 1, sizeof(RkStep) * (size_t)(u->n_undo - 1));
        --u->n_undo;
    }
    if (push_step(&u->undo, &u->n_undo, &u->cur) != 0) step_free(&u->cur);
}

int rk_undo_can_undo(const RkUndo* u) { return u->n_undo > 0; }
int rk_undo_can_redo(const RkUndo* u) { return u->n_redo > 0; }

// ---------------------------------------------------------------- snapshots

RkEnd rk_end_of(const FwGraph* g, int dst_id, int dst_port) {
    const FwCable* c = fw_graph_cable_into(g, dst_id, dst_port);
    return c ? (RkEnd){c->src_id, c->src_port} : (RkEnd){0, 0};
}

RkModuleSnap* rk_snap_module(const FwGraph* g, const FwMidiLearn* learn, int id) {
    const FwNode* n = fw_graph_node(g, id);
    if (!n) return NULL;
    RkModuleSnap* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    snprintf(s->type, sizeof s->type, "%s", n->type->name);
    snprintf(s->label, sizeof s->label, "%s", n->label);
    s->id = id;
    s->x = (int)lroundf(n->x);
    s->y = (int)lroundf(n->y);
    s->seed = n->seed;
    s->n_params = n->m->cls->n_params;
    for (int i = 0; i < s->n_params; ++i) s->norm[i] = fw_param_get_norm(&n->m->params[i]);
    int nc = 0;
    for (int i = 0; i < g->n_cables; ++i) nc += g->cable[i].src_id == id || g->cable[i].dst_id == id;
    if (nc) {
        s->cables = malloc(sizeof(FwCable) * (size_t)nc);
        if (!s->cables) {
            free(s);
            return NULL;
        }
        for (int i = 0; i < g->n_cables; ++i)
            if (g->cable[i].src_id == id || g->cable[i].dst_id == id) s->cables[s->n_cables++] = g->cable[i];
    }
    s->n_data = fw_data_count(n->m);
    if (s->n_data) {
        s->data = malloc(sizeof(uint32_t) * (size_t)s->n_data);
        if (!s->data) {
            free(s->cables);
            free(s);
            return NULL;
        }
        fw_data_read(n->m, 0, s->data, s->n_data); // UI thread: the only writer, always consistent
    }
    if (learn)
        for (int p = 0; p < s->n_params; ++p) {
            int ch, cc;
            if (fw_learn_get(learn, id, p, &ch, &cc) && s->n_maps < (int)(sizeof s->maps / sizeof s->maps[0])) {
                s->maps[s->n_maps].param = p;
                s->maps[s->n_maps].channel = ch;
                s->maps[s->n_maps].cc = cc;
                ++s->n_maps;
            }
        }
    return s;
}

void rk_snap_module_free(RkModuleSnap* s) {
    if (!s) return;
    free(s->cables);
    free(s->data);
    free(s);
}

// ---------------------------------------------------------------- applying

static void restore_module(RkUndo* u, FwGraph* g, FwMidiLearn* learn, const RkModuleSnap* s) {
    const int want = rk_undo_resolve(u, s->id);
    int id = fw_graph_add(g, s->type, s->label, (float)s->x, (float)s->y, want, s->seed);
    if (id < 0) { // the id is still held by the module fading out
        id = fw_graph_add(g, s->type, s->label, (float)s->x, (float)s->y, 0, s->seed);
        if (id < 0) return;
        add_remap(u, want, id);
    }
    FwNode* n = fw_graph_node(g, id);
    for (int i = 0; i < s->n_params && i < n->m->cls->n_params; ++i) {
        fw_param_set_norm(&n->m->params[i], s->norm[i]);
        fw_param_snap(&n->m->params[i]); // (not yet in a published plan: no audio thread on it)
    }
    if (s->n_data && s->n_data == fw_data_count(n->m)) fw_data_write(n->m, 0, s->data, s->n_data);
    for (int i = 0; i < s->n_cables; ++i) {
        const FwCable* c = &s->cables[i];
        fw_graph_connect(g, rk_undo_resolve(u, c->src_id), c->src_port, rk_undo_resolve(u, c->dst_id), c->dst_port);
    }
    if (learn)
        for (int i = 0; i < s->n_maps; ++i) fw_learn_set(learn, id, s->maps[i].param, s->maps[i].channel, s->maps[i].cc);
}

static void set_end(RkUndo* u, FwGraph* g, int dst, int port, RkEnd e) {
    dst = rk_undo_resolve(u, dst);
    if (e.src_id == 0)
        fw_graph_disconnect(g, dst, port);
    else
        fw_graph_connect(g, rk_undo_resolve(u, e.src_id), e.src_port, dst, port);
}

static void apply(RkUndo* u, FwGraph* g, FwMidiLearn* learn, const RkAction* a, int forward) {
    switch (a->kind) {
    case RK_A_MODULE:
        if (a->present_after == forward)
            restore_module(u, g, learn, a->snap);
        else
            fw_graph_remove(g, rk_undo_resolve(u, a->id));
        break;
    case RK_A_CABLE: set_end(u, g, a->id, a->index, forward ? a->after : a->before); break;
    case RK_A_PARAM: {
        FwNode* n = fw_graph_node(g, rk_undo_resolve(u, a->id));
        if (n && a->index < n->m->cls->n_params) fw_param_set_norm(&n->m->params[a->index], forward ? a->after_v : a->before_v);
        break;
    }
    case RK_A_DATA: {
        FwNode* n = fw_graph_node(g, rk_undo_resolve(u, a->id));
        if (n) fw_data_set(n->m, a->index, forward ? a->after_w : a->before_w);
        break;
    }
    case RK_A_MOVE: {
        FwNode* n = fw_graph_node(g, rk_undo_resolve(u, a->id));
        if (n) {
            n->x = (float)(forward ? a->ax : a->bx);
            n->y = (float)(forward ? a->ay : a->by);
            ++g->version;
        }
        break;
    }
    }
}

int rk_undo_undo(RkUndo* u, FwGraph* g, FwMidiLearn* learn, const char** what) {
    if (u->open) rk_undo_end(u);
    if (u->n_undo == 0) return -1;
    RkStep s = u->undo[--u->n_undo];
    for (int i = s.n - 1; i >= 0; --i) apply(u, g, learn, &s.a[i], 0);
    if (push_step(&u->redo, &u->n_redo, &s) != 0) {
        step_free(&s);
        if (what) *what = "edit";
    } else if (what) {
        *what = u->redo[u->n_redo - 1].what;
    }
    return 0;
}

int rk_undo_redo(RkUndo* u, FwGraph* g, FwMidiLearn* learn, const char** what) {
    if (u->open) rk_undo_end(u);
    if (u->n_redo == 0) return -1;
    RkStep s = u->redo[--u->n_redo];
    for (int i = 0; i < s.n; ++i) apply(u, g, learn, &s.a[i], 1);
    if (push_step(&u->undo, &u->n_undo, &s) != 0) {
        step_free(&s);
        if (what) *what = "edit";
    } else if (what) {
        *what = u->undo[u->n_undo - 1].what;
    }
    return 0;
}
