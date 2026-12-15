#include "rack/edit.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rk_edit_init(RkEdit* e, FwGraph* g, FwMidiLearn* learn) {
    memset(e, 0, sizeof *e);
    e->g = g;
    e->learn = learn;
    rk_undo_init(&e->undo);
}

void rk_edit_free(RkEdit* e) {
    rk_undo_free(&e->undo);
    rk_snap_free(&e->move_base);
    free(e->colors.e);
    memset(e, 0, sizeof *e);
}

void rk_edit_reset_history(RkEdit* e) {
    rk_undo_clear(&e->undo);
    e->colors.n = 0;
    e->colors.next = 0;
    e->drag.active = 0;
    if (e->moving) rk_snap_free(&e->move_base);
    e->moving = 0;
    e->param_id = 0;
}

// Record a MOVE for every module whose slot differs from the snapshot.
static void record_moves(RkEdit* e, const RkPosSnap* base) {
    for (int i = 0; i < base->n; ++i) {
        const FwNode* n = fw_graph_node(e->g, base->id[i]);
        if (n) rk_undo_add_move(&e->undo, n->id, base->x[i], base->y[i], (int)n->x, (int)n->y);
    }
}

// ---------------------------------------------------------------- modules

int rk_edit_add(RkEdit* e, const char* type, int x, int row) {
    RkPosSnap base;
    if (rk_snap_take(e->g, &base) != 0) return -1;
    const int id = fw_graph_add(e->g, type, NULL, (float)x, (float)row, 0, 0);
    if (id < 0) {
        rk_snap_free(&base);
        return -1;
    }
    rk_insert(e->g, id, x, row);
    char what[40];
    snprintf(what, sizeof what, "add %s", type);
    rk_undo_begin(&e->undo, what);
    record_moves(e, &base);
    rk_undo_add_module(&e->undo, 1, rk_snap_module(e->g, e->learn, id));
    rk_undo_end(&e->undo);
    rk_snap_free(&base);
    return id;
}

int rk_edit_delete(RkEdit* e, int id) {
    RkModuleSnap* s = rk_snap_module(e->g, e->learn, id);
    if (!s) return -1;
    char what[40];
    snprintf(what, sizeof what, "delete %.28s", s->label);
    rk_undo_begin(&e->undo, what);
    fw_graph_remove(e->g, id); // drops its cables and MIDI mappings
    rk_undo_add_module(&e->undo, 0, s);
    rk_undo_end(&e->undo);
    rk_cable_colors_prune(e);
    return 0;
}

int rk_edit_duplicate(RkEdit* e, int id) {
    const FwNode* src = fw_graph_node(e->g, id);
    if (!src) return -1;
    RkPosSnap base;
    if (rk_snap_take(e->g, &base) != 0) return -1;
    const int x = (int)src->x + rk_node_hp(src), row = (int)src->y;
    const int nid = fw_graph_add(e->g, src->type->name, src->label, (float)x, (float)row, 0, 0);
    if (nid < 0) {
        rk_snap_free(&base);
        return -1;
    }
    src = fw_graph_node(e->g, id); // (the node array may have moved)
    FwNode* d = fw_graph_node(e->g, nid);
    for (int i = 0; i < d->m->cls->n_params; ++i) {
        fw_param_set_norm(&d->m->params[i], fw_param_get_norm(&src->m->params[i]));
        fw_param_snap(&d->m->params[i]); // (not in a published plan yet)
    }
    for (int i = 0; i < fw_data_count(d->m); ++i) fw_data_set(d->m, i, fw_data_get(src->m, i));
    rk_insert(e->g, nid, x, row);
    char what[40];
    snprintf(what, sizeof what, "duplicate %.28s", src->label);
    rk_undo_begin(&e->undo, what);
    record_moves(e, &base);
    rk_undo_add_module(&e->undo, 1, rk_snap_module(e->g, e->learn, nid));
    rk_undo_end(&e->undo);
    rk_snap_free(&base);
    return nid;
}

int rk_edit_reset(RkEdit* e, int id) {
    FwNode* n = fw_graph_node(e->g, id);
    if (!n) return -1;
    char what[40];
    snprintf(what, sizeof what, "reset %.28s", n->label);
    rk_undo_begin(&e->undo, what);
    for (int i = 0; i < n->m->cls->n_params; ++i) {
        FwParam* p = &n->m->params[i];
        const float before = fw_param_get_norm(p);
        fw_param_set_value(p, p->desc->def);
        rk_undo_add_param(&e->undo, id, i, before, fw_param_get_norm(p));
    }
    rk_undo_end(&e->undo);
    return 0;
}

// ---------------------------------------------------------------- module drag

void rk_edit_move_begin(RkEdit* e, int id) {
    if (e->moving) rk_edit_move_end(e);
    if (!fw_graph_node(e->g, id) || rk_snap_take(e->g, &e->move_base) != 0) return;
    e->moving = id;
}

void rk_edit_move_to(RkEdit* e, int x, int row) {
    if (!e->moving) return;
    rk_snap_restore(e->g, &e->move_base);
    rk_place(e->g, e->moving, x, row);
    ++e->g->version;
}

void rk_edit_move_end(RkEdit* e) {
    if (!e->moving) return;
    const FwNode* n = fw_graph_node(e->g, e->moving);
    char what[40];
    snprintf(what, sizeof what, "move %.28s", n ? n->label : "module");
    rk_undo_begin(&e->undo, what);
    record_moves(e, &e->move_base);
    rk_undo_end(&e->undo);
    rk_snap_free(&e->move_base);
    e->moving = 0;
}

// ---------------------------------------------------------------- knobs

static FwParam* param_of(RkEdit* e, int id, int index) {
    FwNode* n = fw_graph_node(e->g, id);
    return n && index >= 0 && index < n->m->cls->n_params ? &n->m->params[index] : NULL;
}

void rk_edit_param_begin(RkEdit* e, int id, int index) {
    if (e->param_id) rk_edit_param_end(e);
    FwParam* p = param_of(e, id, index);
    if (!p) return;
    e->param_id = id;
    e->param_index = index;
    e->param_before = fw_param_get_norm(p);
}

void rk_edit_param_end(RkEdit* e) {
    if (!e->param_id) return;
    FwParam* p = param_of(e, e->param_id, e->param_index);
    if (p) {
        char what[40];
        snprintf(what, sizeof what, "%.20s / %.16s", fw_graph_node(e->g, e->param_id)->label, p->desc->name);
        rk_undo_begin(&e->undo, what);
        rk_undo_add_param(&e->undo, e->param_id, e->param_index, e->param_before, fw_param_get_norm(p));
        rk_undo_end(&e->undo);
    }
    e->param_id = 0;
}

void rk_edit_param_set(RkEdit* e, int id, int index, float norm) {
    FwParam* p = param_of(e, id, index);
    if (!p) return;
    rk_edit_param_begin(e, id, index);
    fw_param_set_norm(p, norm);
    rk_edit_param_end(e);
}

// ---------------------------------------------------------------- data words

void rk_edit_data_begin(RkEdit* e, const char* what) {
    if (e->param_id) rk_edit_param_end(e);
    rk_undo_begin(&e->undo, what);
    e->data_open = 1;
}

void rk_edit_data_begin_group(RkEdit* e, const char* what, uint64_t group) {
    if (e->param_id) rk_edit_param_end(e);
    rk_undo_begin_group(&e->undo, what, group);
    e->data_open = 1;
}

void rk_edit_data_put(RkEdit* e, int id, int index, uint32_t value) {
    FwNode* n = fw_graph_node(e->g, id);
    if (!n || index < 0 || index >= fw_data_count(n->m)) return;
    const int own = !e->data_open;
    if (own) rk_edit_data_begin(e, "edit steps");
    const uint32_t before = fw_data_get(n->m, index);
    fw_data_set(n->m, index, value);
    rk_undo_add_data(&e->undo, id, index, before, value);
    if (own) rk_edit_data_end(e);
}

void rk_edit_data_end(RkEdit* e) {
    if (!e->data_open) return;
    e->data_open = 0;
    rk_undo_end(&e->undo);
}

// ---------------------------------------------------------------- cable colours

static int color_find(const RkCableColors* c, int dst, int port) {
    for (int i = 0; i < c->n; ++i)
        if (c->e[i].dst_id == dst && c->e[i].dst_port == port) return i;
    return -1;
}

static void color_set(RkEdit* e, int dst, int port, int color) {
    RkCableColors* c = &e->colors;
    int i = color_find(c, dst, port);
    if (i < 0) {
        if (c->n == c->cap) {
            const int cap = c->cap ? 2 * c->cap : 32;
            void* p = realloc(c->e, sizeof c->e[0] * (size_t)cap);
            if (!p) return;
            c->e = p;
            c->cap = cap;
        }
        i = c->n++;
        c->e[i].dst_id = dst;
        c->e[i].dst_port = port;
    }
    c->e[i].color = color;
}

static int color_next(RkEdit* e) {
    const int col = e->colors.next;
    e->colors.next = (e->colors.next + 1) % RK_CABLE_COLORS;
    return col;
}

int rk_cable_color(RkEdit* e, int dst, int port) {
    const int i = color_find(&e->colors, dst, port);
    if (i >= 0) return e->colors.e[i].color;
    const int col = color_next(e);
    color_set(e, dst, port, col);
    return col;
}

void rk_cable_colors_prune(RkEdit* e) {
    RkCableColors* c = &e->colors;
    int k = 0;
    for (int i = 0; i < c->n; ++i)
        if (fw_graph_cable_into(e->g, c->e[i].dst_id, c->e[i].dst_port)) c->e[k++] = c->e[i];
    c->n = k;
}

// ---------------------------------------------------------------- cable drag

int rk_cable_begin(RkEdit* e, int id, int is_out, int port, int ctrl) {
    RkCableDrag* d = &e->drag;
    const FwNode* n = fw_graph_node(e->g, id);
    if (!n || port < 0 || port >= (is_out ? n->m->cls->n_out : n->m->cls->n_in)) return 0;
    memset(d, 0, sizeof *d);
    d->color = -1;
    if (is_out) {
        if (!ctrl)
            for (int i = e->g->n_cables - 1; i >= 0; --i) { // newest cable from this output
                const FwCable c = e->g->cable[i];
                if (c.src_id != id || c.src_port != port) continue;
                d->picked = 1;
                d->orig = c;
                d->color = rk_cable_color(e, c.dst_id, c.dst_port);
                d->anchor_id = c.dst_id, d->anchor_out = 0, d->anchor_port = c.dst_port;
                fw_graph_disconnect(e->g, c.dst_id, c.dst_port);
                break;
            }
        if (!d->picked) d->anchor_id = id, d->anchor_out = 1, d->anchor_port = port;
    } else {
        const FwCable* c = fw_graph_cable_into(e->g, id, port);
        if (c && !ctrl) {
            d->picked = 1;
            d->orig = *c;
            d->color = rk_cable_color(e, id, port);
            d->anchor_id = c->src_id, d->anchor_out = 1, d->anchor_port = c->src_port;
            fw_graph_disconnect(e->g, id, port);
        } else if (c) {
            d->anchor_id = c->src_id, d->anchor_out = 1, d->anchor_port = c->src_port;
        } else {
            d->anchor_id = id, d->anchor_out = 0, d->anchor_port = port;
        }
    }
    d->active = 1;
    return 1;
}

int rk_cable_valid_target(const RkEdit* e, int id, int is_out, int port) {
    const RkCableDrag* d = &e->drag;
    if (!d->active) return 0;
    const FwNode* n = fw_graph_node(e->g, id);
    if (!n || port < 0 || port >= (is_out ? n->m->cls->n_out : n->m->cls->n_in)) return 0;
    return is_out != d->anchor_out; // an output to an input (the same module is fine: feedback)
}

int rk_cable_end(RkEdit* e, int has_target, int id, int is_out, int port) {
    RkCableDrag* d = &e->drag;
    if (!d->active) return 0;
    int connected = 0;
    rk_undo_begin(&e->undo, "cable");
    if (d->picked)
        rk_undo_add_cable(&e->undo, d->orig.dst_id, d->orig.dst_port, (RkEnd){d->orig.src_id, d->orig.src_port},
                          (RkEnd){0, 0});
    if (has_target && rk_cable_valid_target(e, id, is_out, port)) {
        int src_id = d->anchor_id, src_port = d->anchor_port, dst_id = id, dst_port = port;
        if (!d->anchor_out) src_id = id, src_port = port, dst_id = d->anchor_id, dst_port = d->anchor_port;
        const RkEnd before = rk_end_of(e->g, dst_id, dst_port);
        if (fw_graph_connect(e->g, src_id, src_port, dst_id, dst_port) == 0) {
            rk_undo_add_cable(&e->undo, dst_id, dst_port, before, (RkEnd){src_id, src_port});
            color_set(e, dst_id, dst_port, d->color >= 0 ? d->color : color_next(e));
            connected = 1;
        }
    }
    rk_undo_end(&e->undo);
    d->active = 0;
    rk_cable_colors_prune(e);
    return connected;
}

void rk_cable_cancel(RkEdit* e) {
    RkCableDrag* d = &e->drag;
    if (!d->active) return;
    if (d->picked) fw_graph_connect(e->g, d->orig.src_id, d->orig.src_port, d->orig.dst_id, d->orig.dst_port);
    d->active = 0;
}

// ---------------------------------------------------------------- undo

int rk_edit_undo(RkEdit* e, const char** what) {
    if (e->drag.active) rk_cable_cancel(e);
    if (e->moving) rk_edit_move_end(e);
    if (e->param_id) rk_edit_param_end(e);
    rk_edit_data_end(e);
    const int r = rk_undo_undo(&e->undo, e->g, e->learn, what);
    rk_cable_colors_prune(e);
    return r;
}

int rk_edit_redo(RkEdit* e, const char** what) {
    if (e->drag.active) rk_cable_cancel(e);
    if (e->moving) rk_edit_move_end(e);
    if (e->param_id) rk_edit_param_end(e);
    rk_edit_data_end(e);
    const int r = rk_undo_redo(&e->undo, e->g, e->learn, what);
    rk_cable_colors_prune(e);
    return r;
}

// ---------------------------------------------------------------- misc

static uint64_t mix64(uint64_t h) {
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ull;
    h ^= h >> 33;
    return h;
}

static uint64_t str_hash(const char* s) {
    uint64_t h = 1469598103934665603ull;
    while (*s) h = (h ^ (unsigned char)*s++) * 1099511628211ull;
    return h;
}

// A module by what it is and where it sits (not by id: undo may bring a
// module back under a new id, and that is still the same patch).
static uint64_t node_key(const FwNode* n) {
    if (!n) return 0;
    uint64_t h = mix64(str_hash(n->type->name) ^ (str_hash(n->label) << 1));
    return mix64(h ^ ((uint64_t)(int64_t)lroundf(n->x) << 20) ^ (uint64_t)(int64_t)lroundf(n->y));
}

// Order-independent (a module brought back by undo is appended): the sum of
// per-item hashes. Equal patches hash equal however they got there.
uint64_t rk_patch_hash(const FwGraph* g, const FwMidiLearn* learn) {
    uint64_t sum = 0;
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        uint64_t h = node_key(n);
        for (int k = 0; k < n->m->cls->n_params; ++k)
            h = mix64(h ^ atomic_load_explicit(&((FwModule*)n->m)->params[k].target, memory_order_relaxed));
        for (int k = 0; k < fw_data_count(n->m); ++k) h = mix64(h ^ ((uint64_t)k << 32) ^ fw_data_get(n->m, k));
        sum += h;
    }
    for (int i = 0; i < g->n_cables; ++i) {
        const FwCable* c = &g->cable[i];
        sum += mix64(0xCAB1Eull ^ node_key(fw_graph_node(g, c->src_id)) ^
                     mix64(node_key(fw_graph_node(g, c->dst_id)) + 1) ^ ((uint64_t)c->src_port << 8) ^
                     (uint64_t)c->dst_port);
    }
    if (learn)
        for (int i = 0; i < FW_LEARN_MAX; ++i) {
            FwLearnTarget t;
            int ch, cc;
            if (fw_learn_entry(learn, i, &t, &ch, &cc))
                sum += mix64(0x1EA4Aull ^ node_key(fw_graph_node(g, t.id)) ^ ((uint64_t)t.param << 16) ^
                             ((uint64_t)ch << 8) ^ (uint64_t)cc);
        }
    return sum;
}

int rk_pad_note(const FwGraph* g, int kick_id, int* channel, int* note) {
    const FwCable* c = fw_graph_cable_into(g, kick_id, 0); // KICK input 0 = trig
    const FwNode* s = c ? fw_graph_node(g, c->src_id) : NULL;
    if (!s || strcmp(s->type->name, "MIDI-TRIG") != 0) return 0;
    *note = (int)fw_param_target_value(&s->m->params[0]);
    const int ch = (int)fw_param_target_value(&s->m->params[1]);
    *channel = ch == 0 ? 10 : ch;
    return 1;
}
