#include "engine/graph.h"

#include <stdio.h>
#include <string.h>

#include "dsp/output.h"
#include "engine/alloc.h"

// ---------------------------------------------------------------- helpers

static int grow(void** arr, int* cap, int need, int elem) {
    if (need <= *cap) return 0;
    int n = *cap ? *cap * 2 : 16;
    while (n < need) n *= 2;
    void* p = fw_alloc((size_t)n * (size_t)elem);
    if (!p) return -1;
    if (*arr) memcpy(p, *arr, (size_t)*cap * (size_t)elem);
    fw_free(*arr);
    *arr = p;
    *cap = n;
    return 0;
}

static void node_free(FwNode* n) {
    if (!n) return;
    fw_module_destroy(n->m);
    fw_free(n->au);
    fw_free(n);
}

static int node_index(const FwGraph* g, int id) {
    for (int i = 0; i < g->n_nodes; ++i)
        if (g->node[i]->id == id) return i;
    return -1;
}

static void touch(FwGraph* g) {
    g->dirty = 1;
    ++g->version;
}

// ---------------------------------------------------------------- life cycle

void fw_plan_bus_init(FwPlanBus* bus) {
    atomic_init(&bus->pending, NULL);
    atomic_init(&bus->in_use_min, 0);
    atomic_init(&bus->active_seq, 0);
    atomic_init(&bus->active_since, 0);
    atomic_init(&bus->samples, 0);
}

void fw_graph_init(FwGraph* g, float sample_rate, FwPlanBus* bus, FwMidiLearn* learn) {
    memset(g, 0, sizeof *g);
    g->sample_rate = sample_rate;
    g->bus = bus;
    g->learn = learn;
    g->next_id = 1;
    g->fade_samples = (int)(FW_INPUT_FADE_MS * 0.001f * sample_rate);
}

void fw_plan_free(FwPlan* p) { fw_free(p); }

void fw_graph_destroy(FwGraph* g) {
    if (!g->bus) return; // never initialised
    atomic_store(&g->bus->pending, NULL);
    while (g->plans) {
        FwPlan* next = g->plans->next;
        fw_plan_free(g->plans);
        g->plans = next;
    }
    for (int i = 0; i < g->n_nodes; ++i) node_free(g->node[i]);
    for (int i = 0; i < g->n_dead; ++i) node_free(g->dead[i]);
    fw_free(g->node);
    fw_free(g->cable);
    fw_free(g->dead);
    FwPlanBus* bus = g->bus;
    FwMidiLearn* learn = g->learn;
    fw_graph_init(g, g->sample_rate, bus, learn);
}

// ---------------------------------------------------------------- editing

int fw_graph_add(FwGraph* g, const char* type, const char* label, float x, float y, int id, uint32_t seed) {
    const FwModuleType* t = fw_registry_find(type);
    if (!t) return -1;
    if (id <= 0) id = g->next_id;
    if (node_index(g, id) >= 0) return -1;
    if (grow((void**)&g->node, &g->cap_nodes, g->n_nodes + 1, sizeof(FwNode*)) != 0) return -1;
    FwNode* n = fw_alloc(sizeof *n);
    if (!n) return -1;
    n->id = id;
    n->type = t;
    snprintf(n->label, sizeof n->label, "%s", label && label[0] ? label : t->default_label);
    for (char* c = n->label; *c; ++c) // a label is saved in "quotes" on one line
        if (*c == '"') *c = '\'';
        else if ((unsigned char)*c < 32) *c = ' ';
    n->x = x;
    n->y = y;
    n->seed = seed ? seed : (t->default_seed ? t->default_seed + 0x9E3779B1u * (uint32_t)(id - 1) : 0);
    n->au = fw_alloc(sizeof *n->au + (size_t)(t->cls->n_in > 0 ? t->cls->n_in : 0) * sizeof(FwInputState));
    n->m = n->au ? fw_module_create(t, n->label, g->sample_rate, n->seed) : NULL;
    if (!n->m) {
        node_free(n);
        return -1;
    }
    n->state = FW_NODE_LIVE;
    g->node[g->n_nodes++] = n;
    if (id >= g->next_id) g->next_id = id + 1;
    touch(g);
    return id;
}

static void drop_cables_of(FwGraph* g, int id) {
    int k = 0;
    for (int i = 0; i < g->n_cables; ++i)
        if (g->cable[i].src_id != id && g->cable[i].dst_id != id) g->cable[k++] = g->cable[i];
    g->n_cables = k;
}

int fw_graph_remove(FwGraph* g, int id) {
    FwNode* n = fw_graph_node(g, id);
    if (!n) return -1;
    drop_cables_of(g, id);
    n->state = FW_NODE_REMOVING;
    n->mark = 0;
    if (g->learn) fw_learn_clear_module(g->learn, id);
    touch(g);
    return 0;
}

static int bury(FwGraph* g, FwNode* n) {
    if (grow((void**)&g->dead, &g->cap_dead, g->n_dead + 1, sizeof(FwNode*)) != 0) return -1;
    n->state = FW_NODE_DEAD;
    n->mark = g->seq; // the newest published plan may still contain it
    g->dead[g->n_dead++] = n;
    return 0;
}

void fw_graph_clear(FwGraph* g) {
    int k = 0;
    for (int i = 0; i < g->n_nodes; ++i)
        if (bury(g, g->node[i]) != 0) g->node[k++] = g->node[i]; // out of memory: keep it, harmless
    g->n_nodes = k;
    g->n_cables = 0;
    touch(g);
}

int fw_graph_connect(FwGraph* g, int src_id, int src_port, int dst_id, int dst_port) {
    const FwNode* s = fw_graph_node(g, src_id);
    const FwNode* d = fw_graph_node(g, dst_id);
    if (!s || !d) return -1;
    if (src_port < 0 || src_port >= s->m->cls->n_out || dst_port < 0 || dst_port >= d->m->cls->n_in) return -1;
    const FwCable c = {src_id, src_port, dst_id, dst_port, 1};
    for (int i = 0; i < g->n_cables; ++i)
        if (g->cable[i].dst_id == dst_id && g->cable[i].dst_port == dst_port) {
            g->cable[i] = c; // an input takes one cable
            touch(g);
            return 0;
        }
    if (grow((void**)&g->cable, &g->cap_cables, g->n_cables + 1, sizeof(FwCable)) != 0) return -1;
    g->cable[g->n_cables++] = c;
    touch(g);
    return 0;
}

int fw_graph_connect_named(FwGraph* g, int src_id, const char* out, int dst_id, const char* in) {
    const FwNode* s = fw_graph_node(g, src_id);
    const FwNode* d = fw_graph_node(g, dst_id);
    if (!s || !d) return -1;
    return fw_graph_connect(g, src_id, fw_find_output(s->m, out), dst_id, fw_find_input(d->m, in));
}

int fw_graph_disconnect(FwGraph* g, int dst_id, int dst_port) {
    for (int i = 0; i < g->n_cables; ++i)
        if (g->cable[i].dst_id == dst_id && g->cable[i].dst_port == dst_port) {
            g->cable[i] = g->cable[--g->n_cables];
            touch(g);
            return 0;
        }
    return -1;
}

FwNode* fw_graph_node(const FwGraph* g, int id) {
    const int i = node_index(g, id);
    return i >= 0 && g->node[i]->state == FW_NODE_LIVE ? g->node[i] : NULL;
}

FwNode* fw_graph_find_type(const FwGraph* g, const char* type) {
    for (int i = 0; i < g->n_nodes; ++i)
        if (g->node[i]->state == FW_NODE_LIVE && strcmp(g->node[i]->type->name, type) == 0) return g->node[i];
    return NULL;
}

const FwCable* fw_graph_cable_into(const FwGraph* g, int dst_id, int dst_port) {
    for (int i = 0; i < g->n_cables; ++i)
        if (g->cable[i].dst_id == dst_id && g->cable[i].dst_port == dst_port) return &g->cable[i];
    return NULL;
}

// ---------------------------------------------------------------- compile

// Execution order: Kahn's topological sort, taking ready modules in
// insertion order (deterministic). When only loops remain, the next module
// comes from a loop that nothing else unplaced feeds (a source strongly
// connected component of what is left): the one with the fewest unplaced
// inputs. Only the cables it cannot wait for become feedback cables, so a
// module downstream of a loop is never taken for part of it.

// reach[i*n + j]: j reachable from i through unplaced modules.
static void reachability(const FwGraph* g, const int* ci, int nc, const int* pos, int n, char* reach, int* stack) {
    memset(reach, 0, (size_t)n * (size_t)n);
    for (int i = 0; i < n; ++i) {
        if (pos[i] >= 0) continue;
        int top = 0;
        stack[top++] = i;
        while (top > 0) {
            const int u = stack[--top];
            for (int c = 0; c < nc; ++c) {
                if (ci[2 * c] != u) continue;
                const int v = ci[2 * c + 1];
                if (pos[v] >= 0 || reach[i * n + v]) continue;
                reach[i * n + v] = 1;
                stack[top++] = v;
            }
        }
    }
    (void)g;
}

FwPlan* fw_graph_compile(FwGraph* g) {
    const int n = g->n_nodes;
    const int nc = g->n_cables;
    int n_out = 0;
    for (int i = 0; i < n; ++i)
        if (g->node[i]->m->cls == &fw_output_class) ++n_out;
    const size_t bytes = sizeof(FwPlan) + (size_t)n * (sizeof(FwPlanEntry) + sizeof(FwRouteTarget)) +
                         (size_t)n_out * sizeof(FwModule*);
    char* mem = fw_alloc(bytes);
    // Scratch: in-degrees, positions, cable endpoints, a DFS stack, reachability.
    int* scratch = fw_alloc(sizeof(int) * (size_t)(3 * n + 2 * nc + 1) + (size_t)n * (size_t)n + 1);
    if (!mem || !scratch) {
        fw_free(mem);
        fw_free(scratch);
        return NULL;
    }
    FwPlan* p = (FwPlan*)mem;
    mem += sizeof(FwPlan);
    p->entry = (FwPlanEntry*)mem;
    mem += (size_t)n * sizeof(FwPlanEntry);
    p->route = (FwRouteTarget*)mem;
    mem += (size_t)n * sizeof(FwRouteTarget);
    p->outs = (FwModule**)mem;
    int* indeg = scratch;
    int* pos = indeg + n;
    int* ci = pos + n;     // 2 per cable: source, destination node index
    int* stack = ci + 2 * nc;
    char* reach = (char*)(stack + n + 1);
    p->n = n;

    for (int i = 0; i < n; ++i) {
        indeg[i] = 0;
        pos[i] = -1;
    }
    for (int c = 0; c < nc; ++c) {
        ci[2 * c] = node_index(g, g->cable[c].src_id);
        ci[2 * c + 1] = node_index(g, g->cable[c].dst_id);
        if (ci[2 * c] >= 0 && ci[2 * c + 1] >= 0 && ci[2 * c] != ci[2 * c + 1]) ++indeg[ci[2 * c + 1]];
    }
    for (int k = 0; k < n; ++k) {
        int pick = -1;
        for (int i = 0; i < n && pick < 0; ++i)
            if (pos[i] < 0 && indeg[i] == 0) pick = i;
        if (pick < 0) { // only loops left
            reachability(g, ci, nc, pos, n, reach, stack);
            for (int v = 0; v < n; ++v) {
                if (pos[v] >= 0) continue;
                int source = 1; // everything unplaced that reaches v, v reaches back
                for (int u = 0; u < n && source; ++u)
                    if (pos[u] < 0 && u != v && reach[u * n + v] && !reach[v * n + u]) source = 0;
                if (source && (pick < 0 || indeg[v] < indeg[pick])) pick = v;
            }
        }
        pos[pick] = k;
        for (int c = 0; c < nc; ++c)
            if (ci[2 * c] == pick && ci[2 * c + 1] >= 0 && ci[2 * c + 1] != pick && pos[ci[2 * c + 1]] < 0)
                --indeg[ci[2 * c + 1]];
    }

    for (int i = 0; i < n; ++i) {
        FwPlanEntry* e = &p->entry[pos[i]];
        e->node = g->node[i];
        for (int k = 0; k < FW_MAX_IN; ++k) e->bind[k] = (FwBinding){NULL, 0, NULL, NULL, -1, -1, NULL};
    }
    p->n_fb = 0;
    for (int c = 0; c < g->n_cables; ++c) {
        const FwCable* cb = &g->cable[c];
        const int s = node_index(g, cb->src_id), d = node_index(g, cb->dst_id);
        if (s < 0 || d < 0) continue;
        const int fb = pos[s] >= pos[d]; // the source runs later (or is the module itself)
        FwModule* sm = g->node[s]->m;
        p->entry[pos[d]].bind[cb->dst_port] =
            (FwBinding){sm->out[cb->src_port], fb, sm->poly_out[cb->src_port],
                        sm->poly_out[cb->src_port] ? &sm->out_ch[cb->src_port] : NULL, pos[s], cb->src_port, sm};
        p->n_fb += fb;
    }
    p->n_out = 0;
    for (int k = 0; k < n; ++k) {
        FwNode* nd = p->entry[k].node;
        p->route[k] = (FwRouteTarget){nd->id, nd->m};
        if (nd->m->cls == &fw_output_class) p->outs[p->n_out++] = nd->m;
    }
    fw_free(scratch);
    return p;
}

// ---------------------------------------------------------------- publish

static void unlink_plan(FwGraph* g, FwPlan* p) {
    for (FwPlan** q = &g->plans; *q; q = &(*q)->next)
        if (*q == p) {
            *q = p->next;
            return;
        }
}

uint64_t fw_graph_commit(FwGraph* g, int xfade) {
    if (!g->dirty) return g->seq;
    FwPlan* p = fw_graph_compile(g);
    if (!p) return 0;
    p->seq = ++g->seq;
    p->xfade = xfade;
    for (int i = 0; i < g->n_nodes; ++i)
        if (g->node[i]->state == FW_NODE_REMOVING && g->node[i]->mark == 0) g->node[i]->mark = p->seq;
    p->next = g->plans;
    g->plans = p;
    FwPlan* old = atomic_exchange(&g->bus->pending, p);
    if (old) { // never adopted: the audio thread has not seen it
        unlink_plan(g, old);
        fw_plan_free(old);
    }
    g->dirty = 0;
    return p->seq;
}

int fw_graph_busy(const FwGraph* g) {
    for (int i = 0; i < g->n_nodes; ++i)
        if (g->node[i]->state == FW_NODE_REMOVING) return 1;
    return 0;
}

void fw_graph_pump(FwGraph* g) {
    // Two-phase removals: once the plan that disconnected a module has been
    // playing long enough for its cables' fades to finish, drop the module.
    const uint64_t active = atomic_load(&g->bus->active_seq);
    const uint64_t since = atomic_load(&g->bus->active_since);
    const uint64_t samples = atomic_load(&g->bus->samples);
    for (int i = 0; i < g->n_nodes; ++i) {
        FwNode* n = g->node[i];
        if (n->state != FW_NODE_REMOVING || n->mark == 0 || active < n->mark) continue;
        if (samples - since < (uint64_t)(g->fade_samples + 2 * FW_BLOCK)) continue;
        if (bury(g, n) != 0) continue;
        memmove(&g->node[i], &g->node[i + 1], (size_t)(g->n_nodes - i - 1) * sizeof(FwNode*));
        --g->n_nodes;
        --i;
        touch(g);
    }
    if (g->dirty) fw_graph_commit(g, 0);

    // Free what the audio thread has let go of.
    const uint64_t in_use = atomic_load(&g->bus->in_use_min);
    for (FwPlan** q = &g->plans; *q;) {
        FwPlan* p = *q;
        if (p->seq < in_use) {
            *q = p->next;
            fw_plan_free(p);
        } else {
            q = &p->next;
        }
    }
    int k = 0;
    for (int i = 0; i < g->n_dead; ++i) {
        if (g->dead[i]->mark < in_use)
            node_free(g->dead[i]);
        else
            g->dead[k++] = g->dead[i];
    }
    g->n_dead = k;
}
