#include "rack/layout.h"

#include <math.h>
#include <stdlib.h>

int rk_snap_take(const FwGraph* g, RkPosSnap* s) {
    s->n = 0;
    s->id = malloc(sizeof(int) * (size_t)(g->n_nodes + 1));
    s->x = malloc(sizeof(int) * (size_t)(g->n_nodes + 1));
    s->y = malloc(sizeof(int) * (size_t)(g->n_nodes + 1));
    if (!s->id || !s->x || !s->y) {
        rk_snap_free(s);
        return -1;
    }
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        s->id[s->n] = n->id;
        s->x[s->n] = (int)lroundf(n->x);
        s->y[s->n] = (int)lroundf(n->y);
        ++s->n;
    }
    return 0;
}

void rk_snap_restore(FwGraph* g, const RkPosSnap* s) {
    for (int i = 0; i < s->n; ++i) {
        FwNode* n = fw_graph_node(g, s->id[i]);
        if (n) n->x = (float)s->x[i], n->y = (float)s->y[i];
    }
}

void rk_snap_free(RkPosSnap* s) {
    free(s->id);
    free(s->x);
    free(s->y);
    s->id = s->x = s->y = NULL;
    s->n = 0;
}

int rk_node_hp(const FwNode* n) { return rk_panel(n->type)->hp; }

void rk_snap_slot(RkVec w, int* x, int* row) {
    const int sx = (int)lroundf(w.x / FW_HP_PX), sy = (int)lroundf(w.y / FW_PANEL_H);
    *x = sx < 0 ? 0 : sx;
    *row = sy < 0 ? 0 : sy;
}

// LIVE modules of a row except `skip`, sorted by x.
static int row_members(const FwGraph* g, int row, int skip, FwNode** out) {
    int n = 0;
    for (int i = 0; i < g->n_nodes; ++i) {
        FwNode* m = g->node[i];
        if (m->state == FW_NODE_LIVE && m->id != skip && (int)lroundf(m->y) == row) out[n++] = m;
    }
    for (int i = 1; i < n; ++i) // insertion sort: rows are short
        for (int j = i; j > 0 && out[j - 1]->x > out[j]->x; --j) {
            FwNode* t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

void rk_place(FwGraph* g, int id, int x, int row) {
    FwNode* m = fw_graph_node(g, id);
    if (!m) return;
    if (x < 0) x = 0;
    if (row < 0) row = 0;
    FwNode** others = malloc(sizeof(FwNode*) * (size_t)(g->n_nodes + 1));
    if (!others) return;
    const int n = row_members(g, row, id, others);
    const int w = rk_node_hp(m);
    const float centre = x + w * 0.5f;
    // Split at the placed module's centre: left side pushed left, right side right.
    int split = 0;
    while (split < n && others[split]->x + rk_node_hp(others[split]) * 0.5f < centre) ++split;
    int limit = x;
    for (int i = split - 1; i >= 0; --i) {
        FwNode* o = others[i];
        const int ow = rk_node_hp(o), ox = (int)lroundf(o->x);
        if (ox + ow > limit) o->x = (float)(limit - ow);
        limit = (int)lroundf(o->x) < limit ? (int)lroundf(o->x) : limit;
    }
    // Pushed past column 0: shift the left side and the placed module right.
    int shift = 0;
    for (int i = 0; i < split; ++i)
        if (-(int)lroundf(others[i]->x) > shift) shift = -(int)lroundf(others[i]->x);
    if (shift > 0) {
        for (int i = 0; i < split; ++i) others[i]->x += (float)shift;
        x += shift;
    }
    m->x = (float)x;
    m->y = (float)row;
    limit = x + w;
    for (int i = split; i < n; ++i) {
        FwNode* o = others[i];
        if (o->x < (float)limit) o->x = (float)limit;
        limit = (int)lroundf(o->x) + rk_node_hp(o);
    }
    free(others);
}

void rk_insert(FwGraph* g, int id, int x, int row) {
    FwNode* m = fw_graph_node(g, id);
    if (!m) return;
    if (x < 0) x = 0;
    if (row < 0) row = 0;
    FwNode** others = malloc(sizeof(FwNode*) * (size_t)(g->n_nodes + 1));
    if (!others) return;
    const int n = row_members(g, row, id, others);
    for (int i = 0; i < n; ++i) { // inside a module: after it
        const int ox = (int)lroundf(others[i]->x), ow = rk_node_hp(others[i]);
        if (ox < x && x < ox + ow) x = ox + ow;
    }
    m->x = (float)x;
    m->y = (float)row;
    int limit = x + rk_node_hp(m);
    for (int i = 0; i < n; ++i) {
        FwNode* o = others[i];
        if ((int)lroundf(o->x) < x) continue;
        if (o->x < (float)limit) o->x = (float)limit;
        limit = (int)lroundf(o->x) + rk_node_hp(o);
    }
    free(others);
}

int rk_layout_ok(const FwGraph* g) {
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* a = g->node[i];
        if (a->state != FW_NODE_LIVE) continue;
        if (a->x < 0 || a->y < 0 || a->x != floorf(a->x) || a->y != floorf(a->y)) return 0;
        for (int j = i + 1; j < g->n_nodes; ++j) {
            const FwNode* b = g->node[j];
            if (b->state != FW_NODE_LIVE || b->y != a->y) continue;
            if (a->x < b->x + rk_node_hp(b) && b->x < a->x + rk_node_hp(a)) return 0;
        }
    }
    return 1;
}

int rk_layout_fix(FwGraph* g) {
    int moved = 0, max_row = 0;
    for (int i = 0; i < g->n_nodes; ++i) {
        FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        float x = roundf(n->x), y = roundf(n->y);
        if (!(x >= 0)) x = 0; // (NaN too)
        if (!(y >= 0)) y = 0;
        if (y > 999) y = 999;
        if (x > 99999) x = 99999;
        if (x != n->x || y != n->y) ++moved;
        n->x = x, n->y = y;
        if ((int)y > max_row) max_row = (int)y;
    }
    FwNode** row = malloc(sizeof(FwNode*) * (size_t)(g->n_nodes + 1));
    if (!row) return moved;
    for (int r = 0; r <= max_row; ++r) {
        const int n = row_members(g, r, 0, row);
        int limit = 0;
        for (int i = 0; i < n; ++i) {
            if (row[i]->x < (float)limit) {
                row[i]->x = (float)limit;
                ++moved;
            }
            limit = (int)row[i]->x + rk_node_hp(row[i]);
        }
    }
    free(row);
    return moved;
}

void rk_layout_pack(FwGraph* g, int max_hp) {
    int x = 0, row = 0;
    for (int i = 0; i < g->n_nodes; ++i) {
        FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        const int w = rk_node_hp(n);
        if (x > 0 && x + w > max_hp) x = 0, ++row;
        n->x = (float)x, n->y = (float)row;
        x += w;
    }
}

int rk_free_x(const FwGraph* g, int row, int x, int hp, int ignore_id) {
    if (x < 0) x = 0;
    for (int guard = 0; guard < 10000; ++guard) {
        int clash = -1;
        for (int i = 0; i < g->n_nodes; ++i) {
            const FwNode* n = g->node[i];
            if (n->state != FW_NODE_LIVE || n->id == ignore_id || (int)n->y != row) continue;
            const int nx = (int)n->x, nw = rk_node_hp(n);
            if (x < nx + nw && nx < x + hp) {
                clash = nx + nw;
                break;
            }
        }
        if (clash < 0) return x;
        x = clash;
    }
    return x;
}
