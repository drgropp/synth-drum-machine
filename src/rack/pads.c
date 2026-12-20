#include "rack/pads.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/drum_seq.h"
#include "rack/steps.h"

int rk_pads_pad_at(int row, int col) {
    if (row < 0 || row >= RK_PADS_ROWS || col < 0 || col >= RK_PADS_COLS) return -1;
    return (RK_PADS_ROWS - 1 - row) * RK_PADS_COLS + col;
}

void rk_pads_cell(int pad, int* row, int* col) {
    *row = RK_PADS_ROWS - 1 - pad / RK_PADS_COLS;
    *col = pad % RK_PADS_COLS;
}

int rk_pads_key_pad(RkNumKey key) {
    if ((int)key < 0 || key >= RK_NUM_KEYS) return -1;
    return rk_pads_pad_at((int)key / RK_PADS_COLS, (int)key % RK_PADS_COLS); // keys are in grid reading order
}

const char* rk_pads_key_label(int pad) {
    static const char* const labels[RK_NUM_KEYS] = {"7", "8", "9", "-", "4", "5", "6", "+",
                                                    "1", "2", "3", "Ent", "0", ".", "/", "*"};
    if (pad < 0 || pad >= FW_PADS_N) return "";
    int row, col;
    rk_pads_cell(pad, &row, &col);
    return labels[row * RK_PADS_COLS + col];
}

int rk_pads_click_velocity(float rel) {
    rel = rel < 0.0f ? 0.0f : rel > 1.0f ? 1.0f : rel;
    const int v = (int)lroundf(127.0f * (1.0f - 0.7f * rel));
    return v < 1 ? 1 : v > 127 ? 127 : v;
}

int rk_pads_key_velocity(float key_vel, int accent) {
    if (accent) return 127;
    const int v = (int)lroundf(key_vel);
    return v < 1 ? 1 : v > 127 ? 127 : v;
}

// When step k sounds, in steps: every second step of the bar is late by the swing.
static double step_time(int64_t k, double late) { return (double)k + (k % 2 == 1 ? late : 0.0); }

int64_t rk_pads_record_step(double pos, float swing, int quantize) {
    const double late = ((double)swing - 0.5) * 2.0;
    const int64_t base = (int64_t)floor(pos);
    int64_t best = base < 0 ? 0 : base;
    if (quantize) {
        double best_d = 1e30;
        for (int64_t k = base - 1; k <= base + 1; ++k) {
            if (k < 0) continue;
            const double d = fabs(pos - step_time(k, late));
            if (d < best_d - 1e-9) best_d = d, best = k; // a tie goes to the earlier step
        }
    } else {
        for (int64_t k = base + 1; k >= base - 1; --k) {
            if (k < 0) continue;
            if (step_time(k, late) <= pos + 1e-9) {
                best = k;
                break;
            }
        }
    }
    return best;
}

int rk_pads_record_nudge(double pos, int64_t k, float swing) {
    const double late = ((double)swing - 0.5) * 2.0;
    return fw_seq_nudge_clamp((int)lround((pos - step_time(k, late)) * FW_SEQ_NUDGE_ONE));
}

FwNode* rk_pads_drum_seq(const FwGraph* g) { return fw_graph_find_type(g, "DRUM SEQ"); }

const char* rk_pads_rec_reason_text(RkPadsRecReason r) {
    switch (r) {
    case RK_REC_WRITTEN: return "recorded";
    case RK_REC_NO_TRACK: return "this pad records into no track (right-click it: Record into)";
    case RK_REC_NO_SEQ: return "there is no DRUM SEQ in the patch";
    case RK_REC_NOT_RUNNING: return "the DRUM SEQ isn't running (patch its clock, CLOCK RUN on)";
    }
    return "";
}

static int fail(RkPadsRecorded* out, RkPadsRecReason r) {
    if (out) memset(out, 0, sizeof *out), out->reason = r;
    return 0;
}

int rk_pads_record(RkEdit* e, int pads_id, const FwPadsEvent* ev, RkPadsRecorded* out) {
    FwNode* pn = fw_graph_node(e->g, pads_id);
    if (!pn || pn->m->cls != &fw_pads_class || ev->pad < 0 || ev->pad >= FW_PADS_N) return fail(out, RK_REC_NO_TRACK);
    const int track = fw_pads_track(fw_data_get(pn->m, ev->pad));
    FwNode* ds = rk_pads_drum_seq(e->g);
    if (!track) return fail(out, RK_REC_NO_TRACK);
    if (!ds) return fail(out, RK_REC_NO_SEQ);
    FwDrumSeq* d = (FwDrumSeq*)ds->m;
    int64_t steps, bar_step, fired;
    if (!fw_drum_seq_position(d, &steps, &bar_step, &fired)) return fail(out, RK_REC_NOT_RUNNING);
    double pos;
    int64_t live_bar;
    float live_frac;
    // The hit's own position counts only if PADS is clocked like the DRUM SEQ
    // (the same output into both clock inputs): else its bar steps mean nothing here.
    const FwCable* pc = fw_graph_cable_into(e->g, pads_id, FW_PADS_IN_CLOCK);
    const FwCable* dc = fw_graph_cable_into(e->g, ds->id, FW_DSEQ_IN_CLOCK);
    const int same_clock = pc && dc && pc->src_id == dc->src_id && pc->src_port == dc->src_port;
    if (ev->has_pos && same_clock) pos = (double)ev->step + (double)ev->frac;
    else if (fw_drum_seq_live(d, &live_bar, &live_frac)) pos = (double)live_bar + (double)live_frac; // no PADS clock
    else return fail(out, RK_REC_NOT_RUNNING);
    const float swing = fw_param_target_value(&ds->m->params[FW_DSEQ_P_SWING]);
    const int free_rec = fw_param_target_value(&pn->m->params[FW_PADS_P_FREE]) > 0.5f;
    const int quantize = free_rec || fw_param_target_value(&pn->m->params[FW_PADS_P_QUANTIZE]) > 0.5f;
    const int64_t k = rk_pads_record_step(pos, swing, quantize);
    const int nudge = free_rec ? rk_pads_record_nudge(pos, k, swing) : 0;
    int64_t at = k + (steps - bar_step); // the DRUM SEQ's own step count
    if (at < 0) at = 0;
    const int t = track - 1;
    const int len = fw_dseq_len(fw_data_get(ds->m, FW_DSEQ_SETTINGS + t));
    const int step = (int)(at % len);
    const int pattern = rk_seq_pattern(ds->m);
    const int index = pattern * FW_DSEQ_TRACKS + t;
    const int accent = ev->velocity >= RK_PADS_ACCENT_VEL;
    uint32_t w = fw_data_get(ds->m, index) | 1u << step;
    if (accent) w |= 1u << (16 + step);
    rk_edit_data_put(e, ds->id, index, w);
    if (free_rec) { // the hit's own timing: the step's nudge
        const int ni = fw_dseq_nudge_index(pattern, t, step);
        rk_edit_data_put(e, ds->id, ni, fw_dseq_nudge_put(fw_data_get(ds->m, ni), step, nudge));
    }
    // Written before the DRUM SEQ got there: it would play the hit a second time.
    const int skipped = at > fired && pattern == fw_drum_seq_pattern(d);
    if (skipped) fw_drum_seq_skip_once(d, t, at);
    if (out) *out = (RkPadsRecorded){RK_REC_WRITTEN, t, pattern, step, accent, skipped, nudge};
    return 1;
}

int rk_pads_service(RkEdit* e, RkPadsTake* t, int pads_id, RkPadsRecorded* last, RkPadsRecorded* why, int* missed) {
    FwNode* pn = fw_graph_node(e->g, pads_id);
    if (missed) *missed = 0;
    if (!pn || pn->m->cls != &fw_pads_class) return 0;
    FwPads* p = (FwPads*)pn->m;
    if (t->id != pads_id) memset(t, 0, sizeof *t), t->id = pads_id;
    const int rec = fw_param_target_value(&pn->m->params[FW_PADS_P_RECORD]) > 0.5f;
    if (rec && !t->armed) ++t->pass; // armed: a new pass
    t->armed = rec;
    int wrote = 0, opened = 0;
    FwPadsEvent ev;
    while (fw_pads_next_event(p, &ev)) {
        if (!rec) continue;
        if (!e->data_open) {
            rk_edit_data_begin_group(e, "record pads", (uint64_t)(uint32_t)pads_id << 32 | t->pass);
            opened = 1;
        }
        RkPadsRecorded one;
        if (rk_pads_record(e, pads_id, &ev, &one)) {
            ++wrote;
            if (last) *last = one;
        } else {
            if (why) *why = one;
            if (missed) ++*missed;
        }
    }
    if (opened) rk_edit_data_end(e);
    return wrote;
}

int rk_pads_apply_learned(RkEdit* e, int pads_id, int* pad, int* note) {
    FwNode* pn = fw_graph_node(e->g, pads_id);
    if (!pn || pn->m->cls != &fw_pads_class) return 0;
    int p, n, ch;
    if (!fw_pads_take_learned((FwPads*)pn->m, &p, &n, &ch) || p < 0 || p >= FW_PADS_N) return 0;
    char what[40];
    snprintf(what, sizeof what, "MIDI learn pad %d", p + 1);
    rk_edit_data_begin(e, what);
    rk_edit_data_put(e, pads_id, p, fw_pads_word(n, fw_pads_track(fw_data_get(pn->m, p))));
    rk_edit_data_end(e);
    FwParam* chp = &pn->m->params[FW_PADS_P_CHANNEL];
    const int cur = (int)lroundf(fw_param_target_value(chp));
    if (cur != 0 && cur != ch && ch >= 1 && ch <= 16) {
        rk_edit_param_set(e, pads_id, FW_PADS_P_CHANNEL, fw_param_unmap(chp->desc, (float)ch));
    }
    if (pad) *pad = p;
    if (note) *note = n;
    return 1;
}

// The module (and input, unless it is a plain trig) the first cable from an
// output feeds, and how many more there are.
static int describe_out(const FwGraph* g, int id, int port, char* buf, int len) {
    int count = 0;
    const FwNode* first = NULL;
    int first_port = 0;
    for (int i = 0; i < g->n_cables; ++i) {
        const FwCable* c = &g->cable[i];
        if (c->src_id != id || c->src_port != port) continue;
        const FwNode* d = fw_graph_node(g, c->dst_id);
        if (!d) continue;
        if (!count) first = d, first_port = c->dst_port;
        ++count;
    }
    if (!count) return 0;
    const char* in = first->m->cls->inputs[first_port].name;
    char more[16] = "";
    if (count > 1) snprintf(more, sizeof more, " +%d", count - 1);
    if (strcmp(in, "trig") == 0)
        snprintf(buf, (size_t)len, "%.20s%s", first->label, more);
    else
        snprintf(buf, (size_t)len, "%.14s %.8s%s", first->label, in, more);
    return count;
}

void rk_pads_label(const FwGraph* g, int pads_id, int pad, char* buf, int len) {
    if (len <= 0) return;
    buf[0] = '\0';
    const FwNode* pn = fw_graph_node(g, pads_id);
    if (!pn || pad < 0 || pad >= FW_PADS_N) return;
    if (pad < FW_PADS_JACKS && describe_out(g, pads_id, FW_PADS_OUT_TRIG(pad), buf, len)) return;
    const int track = fw_pads_track(fw_data_get(pn->m, pad));
    const FwNode* ds = rk_pads_drum_seq(g);
    if (!track || !ds) return;
    char to[40];
    if (describe_out(g, ds->id, FW_DSEQ_OUT_TRIG(track - 1), to, sizeof to))
        snprintf(buf, (size_t)len, "T%d %s", track, to);
    else
        snprintf(buf, (size_t)len, "T%d", track);
}
