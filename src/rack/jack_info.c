#include "rack/jack_info.h"

#include <stdio.h>
#include <string.h>

int rk_jack_tip(const FwGraph* g, int node_id, int is_out, int port, RkJackTip* tip) {
    memset(tip, 0, sizeof *tip);
    const FwNode* n = fw_graph_node(g, node_id);
    if (!n || port < 0) return -1;
    const FwModuleClass* cls = n->m->cls;
    if (port >= (is_out ? cls->n_out : cls->n_in)) return -1;
    const char* name = is_out ? cls->outputs[port].name : cls->inputs[port].name;
    snprintf(tip->title, sizeof tip->title, "%.30s %.24s (%s)", n->label, name, is_out ? "output" : "input");
    int count = 0;
    for (int i = 0; i < g->n_cables; ++i) {
        const FwCable* c = &g->cable[i];
        const int mine = is_out ? (c->src_id == node_id && c->src_port == port) : (c->dst_id == node_id && c->dst_port == port);
        if (!mine) continue;
        const FwNode* o = fw_graph_node(g, is_out ? c->dst_id : c->src_id);
        if (!o) continue;
        const FwModuleClass* oc = o->m->cls;
        const char* jack = is_out ? oc->inputs[c->dst_port].name : oc->outputs[c->src_port].name;
        if (tip->n < RK_TIP_LINES)
            snprintf(tip->line[tip->n++], RK_TIP_TEXT, "%s %.30s %.24s", is_out ? "->" : "<-", o->label, jack);
        else
            ++tip->more;
        ++count;
    }
    return count;
}
