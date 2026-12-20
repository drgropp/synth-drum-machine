#include "rack/steps.h"

#include <math.h>
#include <stdio.h>

#include "dsp/drum_seq.h"
#include "dsp/step_seq.h"
#include "midi/midi.h"
#include "midi/pads.h"
#include "rack/pads.h"

int rk_grid_rows(int kind) { return kind == FW_GRID_DRUM_SEQ ? FW_DSEQ_TRACKS : 4; }
int rk_grid_cols(int kind) { return kind == FW_GRID_PADS ? RK_PADS_COLS : RK_GRID_COLS; }

static float pitch_h(const FwPanelWidget* w) { return w->h - 3.0f * RK_STEP_TOGGLE_H; }

void rk_grid_cell_rect(const FwPanelWidget* w, int row, int col, float* x, float* y, float* wd, float* ht) {
    const float cw = w->w / rk_grid_cols(w->index);
    *x = w->x + col * cw;
    *wd = cw;
    if (w->index == FW_GRID_PADS) {
        const float rh = w->h / RK_PADS_ROWS;
        *y = w->y + row * rh;
        *ht = rh;
    } else if (w->index == FW_GRID_DRUM_SEQ) {
        const float rh = w->h / FW_DSEQ_TRACKS;
        *y = w->y + row * rh;
        *ht = rh;
    } else if (row == 0) {
        *y = w->y;
        *ht = pitch_h(w);
    } else {
        *y = w->y + pitch_h(w) + (row - 1) * RK_STEP_TOGGLE_H;
        *ht = RK_STEP_TOGGLE_H;
    }
}

int rk_grid_cell(const FwPanelWidget* w, float lx, float ly, int* row, int* col) {
    if (lx < w->x || ly < w->y || lx >= w->x + w->w || ly >= w->y + w->h) return 0;
    const int cols = rk_grid_cols(w->index);
    int c = (int)((lx - w->x) / (w->w / cols));
    if (c > cols - 1) c = cols - 1;
    int r;
    if (w->index == FW_GRID_PADS) {
        r = (int)((ly - w->y) / (w->h / RK_PADS_ROWS));
        if (r > RK_PADS_ROWS - 1) r = RK_PADS_ROWS - 1;
    } else if (w->index == FW_GRID_DRUM_SEQ) {
        r = (int)((ly - w->y) / (w->h / FW_DSEQ_TRACKS));
        if (r > FW_DSEQ_TRACKS - 1) r = FW_DSEQ_TRACKS - 1;
    } else {
        const float py = ly - w->y;
        r = py < pitch_h(w) ? 0 : 1 + (int)((py - pitch_h(w)) / RK_STEP_TOGGLE_H);
        if (r > 3) r = 3;
    }
    *row = r;
    *col = c;
    return 1;
}

int rk_grid_pitch_at(const FwPanelWidget* w, float ly) {
    const float h = pitch_h(w);
    const float t = (ly - w->y) / h; // 0 top .. 1 bottom
    int p = (int)lroundf((0.5f - t) * 2.0f * FW_STEP_PITCH_MAX);
    return p < FW_STEP_PITCH_MIN ? FW_STEP_PITCH_MIN : p > FW_STEP_PITCH_MAX ? FW_STEP_PITCH_MAX : p;
}

int rk_seq_pattern(const FwModule* m) {
    const int pi = m->cls == &fw_step_seq_class ? FW_SSEQ_P_PATTERN : FW_DSEQ_P_PATTERN;
    const int p = (int)lroundf(fw_param_target_value(&m->params[pi]));
    return p < 0 ? 0 : p >= FW_SEQ_PATTERNS ? FW_SEQ_PATTERNS - 1 : p;
}

static int step_index(const FwModule* m, int col) { return rk_seq_pattern(m) * FW_SEQ_STEPS + col; }
static int track_index(const FwModule* m, int row) { return rk_seq_pattern(m) * FW_DSEQ_TRACKS + row; }

RkCellView rk_grid_cell_view(const FwModule* m, int kind, int row, int col) {
    RkCellView v = {0, 0, 0, 1, 100, 0, 0, 1, 0};
    if (kind == FW_GRID_PADS) return v;
    if (kind == FW_GRID_STEP_SEQ) {
        const uint32_t w = fw_data_get(m, step_index(m, col));
        v.on = fw_step_gate(w);
        v.accent = fw_step_accent(w);
        v.slide = fw_step_slide(w);
        v.ratchet = fw_step_ratchet(w);
        v.prob = fw_step_prob(w);
        v.pitch = fw_step_pitch(w);
        v.nudge = fw_step_nudge(w);
        v.in_length = col < (int)lroundf(fw_param_target_value(&m->params[FW_SSEQ_P_LENGTH]));
    } else {
        const uint32_t w = fw_data_get(m, track_index(m, row));
        const uint32_t set = fw_data_get(m, FW_DSEQ_SETTINGS + row);
        v.on = (int)((w >> col) & 1u);
        v.accent = (int)((w >> (16 + col)) & 1u);
        v.prob = fw_dseq_prob(set);
        v.muted = fw_dseq_muted(set);
        v.in_length = col < fw_dseq_len(set);
        v.nudge = fw_drum_seq_nudge(m, rk_seq_pattern(m), row, col);
    }
    return v;
}

int rk_grid_playhead(const FwModule* m, int kind, int row) {
    if (kind == FW_GRID_PADS) return -1;
    if (kind == FW_GRID_STEP_SEQ) {
        int pat;
        const int s = fw_step_seq_current((const FwStepSeq*)m, &pat);
        return pat == rk_seq_pattern(m) ? s : -1;
    }
    const FwDrumSeq* d = (const FwDrumSeq*)m;
    return fw_drum_seq_pattern(d) == rk_seq_pattern(m) ? fw_drum_seq_pos(d, row) : -1;
}

// ---------------------------------------------------------------- mouse

static void set_cell(RkEdit* e, int id, const FwPanelWidget* w, int row, int col, float ly, int paint) {
    FwNode* n = fw_graph_node(e->g, id);
    if (!n || col < 0 || col >= RK_GRID_COLS || w->index == FW_GRID_PADS) return;
    const FwModule* m = n->m;
    if (w->index == FW_GRID_STEP_SEQ) {
        const int i = step_index(m, col);
        const uint32_t s = fw_data_get(m, i);
        int pitch = fw_step_pitch(s), gate = fw_step_gate(s), acc = fw_step_accent(s), sl = fw_step_slide(s);
        if (row == 0) pitch = rk_grid_pitch_at(w, ly);
        else if (row == 1) gate = paint;
        else if (row == 2) acc = paint;
        else sl = paint;
        rk_edit_data_put(e, id, i, fw_step_make(pitch, gate, acc, sl, fw_step_ratchet(s), fw_step_prob(s)) | (s & FW_STEP_NUDGE_MASK));
    } else {
        if (row < 0 || row >= FW_DSEQ_TRACKS) return;
        const int i = track_index(m, row);
        uint32_t t = fw_data_get(m, i);
        if (paint) t |= 1u << col;
        else t &= ~((1u << col) | (1u << (16 + col))); // off clears the accent too
        rk_edit_data_put(e, id, i, t);
    }
}

int rk_grid_press(RkEdit* e, int id, const FwPanelWidget* w, int row, int col, float ly) {
    FwNode* n = fw_graph_node(e->g, id);
    if (!n) return 0;
    const RkCellView v = rk_grid_cell_view(n->m, w->index, row, col);
    int paint = 1;
    if (w->index == FW_GRID_DRUM_SEQ || row == 1) paint = !v.on;
    else if (row == 2) paint = !v.accent;
    else if (row == 3) paint = !v.slide;
    rk_edit_data_begin(e, w->index == FW_GRID_DRUM_SEQ ? "edit drum steps" : row == 0 ? "set pitch" : "edit steps");
    set_cell(e, id, w, row, col, ly, paint);
    return paint;
}

void rk_grid_drag(RkEdit* e, int id, const FwPanelWidget* w, int row, int col, float ly, int paint) {
    set_cell(e, id, w, row, col, ly, paint);
}

void rk_grid_release(RkEdit* e) { rk_edit_data_end(e); }

// ---------------------------------------------------------------- menu

static int add(RkMenuItem* out, int n, int max, RkStepAction a, int value, int checked, const char* label) {
    if (n >= max) return n;
    snprintf(out[n].label, sizeof out[n].label, "%s", label);
    out[n].action = a;
    out[n].value = value;
    out[n].checked = checked;
    return n + 1;
}

static int pads_menu(const FwModule* m, int row, int col, RkMenuItem* out, int max) {
    const int pad = rk_pads_pad_at(row, col);
    const uint32_t w = fw_data_get(m, pad);
    char buf[40], name[8];
    int n = 0;
    fw_midi_note_name(fw_pads_note(w), name, sizeof name);
    snprintf(buf, sizeof buf, "MIDI learn  (now %d %s)", fw_pads_note(w), name);
    n = add(out, n, max, RK_ACT_PAD_LEARN, 0, fw_pads_learning((const FwPads*)m) == pad, buf);
    const int def = fw_pads_note(fw_pads_default_word(pad));
    fw_midi_note_name(def, name, sizeof name);
    snprintf(buf, sizeof buf, "Default note  (%d %s)", def, name);
    n = add(out, n, max, RK_ACT_PAD_NOTE, def, fw_pads_note(w) == def, buf);
    n = add(out, n, max, RK_ACT_PAD_TRACK, 0, fw_pads_track(w) == 0, "Record into: no track");
    for (int t = 1; t <= FW_DSEQ_TRACKS; ++t) {
        snprintf(buf, sizeof buf, "Record into: DRUM SEQ track %d", t);
        n = add(out, n, max, RK_ACT_PAD_TRACK, t, fw_pads_track(w) == t, buf);
    }
    return n;
}

// The nudge as text: "+12.5%" (of a step; - early, + late) / "0".
static void nudge_text(int u, char* buf, int len) {
    if (u == 0) snprintf(buf, (size_t)len, "0");
    else snprintf(buf, (size_t)len, "%+.1f%%", u * 100.0 / FW_SEQ_NUDGE_ONE);
}

static int nudge_items(int nudge, RkMenuItem* out, int n, int max) {
    char now[12], buf[40];
    nudge_text(nudge, now, sizeof now);
    n = add(out, n, max, RK_ACT_NUDGE, -RK_NUDGE_STEP, 0, "Nudge early  (1/32 step)");
    n = add(out, n, max, RK_ACT_NUDGE, RK_NUDGE_STEP, 0, "Nudge late  (1/32 step)");
    snprintf(buf, sizeof buf, "On the grid  (now %s)", now);
    return add(out, n, max, RK_ACT_NUDGE, 0, nudge == 0, buf);
}

int rk_grid_menu(const FwModule* m, int kind, int row, int col, RkMenuItem* out, int max) {
    if (kind == FW_GRID_PADS) return pads_menu(m, row, col, out, max);
    const RkCellView v = rk_grid_cell_view(m, kind, row, col);
    static const int probs[4] = {100, 75, 50, 25};
    char buf[40];
    int n = 0;
    n = add(out, n, max, RK_ACT_ACCENT, 0, v.accent, "Accent");
    n = nudge_items(v.nudge, out, n, max);
    if (kind == FW_GRID_STEP_SEQ) {
        n = add(out, n, max, RK_ACT_SLIDE, 0, v.slide, "Slide into next step");
        for (int r = 1; r <= 4; ++r) {
            snprintf(buf, sizeof buf, "Ratchet x%d", r);
            n = add(out, n, max, RK_ACT_RATCHET, r, v.ratchet == r, buf);
        }
        for (int i = 0; i < 4; ++i) {
            snprintf(buf, sizeof buf, "Probability %d%%", probs[i]);
            n = add(out, n, max, RK_ACT_PROB, probs[i], v.prob == probs[i], buf);
        }
        n = add(out, n, max, RK_ACT_CLEAR, 0, 0, "Reset pattern");
    } else {
        snprintf(buf, sizeof buf, "Mute track %d", row + 1);
        n = add(out, n, max, RK_ACT_MUTE, 0, v.muted, buf);
        snprintf(buf, sizeof buf, "Track length: %d steps", col + 1);
        n = add(out, n, max, RK_ACT_LENGTH, col + 1, 0, buf);
        n = add(out, n, max, RK_ACT_LENGTH, 16, 0, "Track length: 16 steps");
        for (int i = 0; i < 4; ++i) {
            snprintf(buf, sizeof buf, "Track probability %d%%", probs[i]);
            n = add(out, n, max, RK_ACT_TRACK_PROB, probs[i], v.prob == probs[i], buf);
        }
        n = add(out, n, max, RK_ACT_CLEAR, 0, 0, "Clear track");
    }
    return n;
}

void rk_grid_menu_apply(RkEdit* e, int id, int kind, int row, int col, const RkMenuItem* it) {
    FwNode* n = fw_graph_node(e->g, id);
    if (!n) return;
    const FwModule* m = n->m;
    if (kind == FW_GRID_PADS) {
        const int pad = rk_pads_pad_at(row, col);
        const uint32_t w = fw_data_get(m, pad);
        if (it->action == RK_ACT_PAD_LEARN) {
            FwPads* p = (FwPads*)n->m;
            fw_pads_learn_arm(p, fw_pads_learning(p) == pad ? -1 : pad); // again: cancel
        } else if (it->action == RK_ACT_PAD_TRACK) {
            rk_edit_data_begin(e, it->label);
            rk_edit_data_put(e, id, pad, fw_pads_word(fw_pads_note(w), it->value));
            rk_edit_data_end(e);
        } else if (it->action == RK_ACT_PAD_NOTE) {
            rk_edit_data_begin(e, "pad note to default");
            rk_edit_data_put(e, id, pad, fw_pads_word(it->value, fw_pads_track(w)));
            rk_edit_data_end(e);
        }
        return;
    }
    rk_edit_data_begin(e, it->label);
    if (kind == FW_GRID_STEP_SEQ) {
        const int i = step_index(m, col);
        const uint32_t s = fw_data_get(m, i);
        int acc = fw_step_accent(s), sl = fw_step_slide(s), rat = fw_step_ratchet(s), prob = fw_step_prob(s);
        switch (it->action) {
        case RK_ACT_ACCENT: acc = !acc; break;
        case RK_ACT_SLIDE: sl = !sl; break;
        case RK_ACT_RATCHET: rat = it->value; break;
        case RK_ACT_PROB: prob = it->value; break;
        case RK_ACT_NUDGE:
            rk_edit_data_put(e, id, i, fw_step_with_nudge(s, it->value ? fw_step_nudge(s) + it->value : 0));
            rk_edit_data_end(e);
            return;
        case RK_ACT_CLEAR:
            for (int k = 0; k < FW_SEQ_STEPS; ++k) rk_edit_data_put(e, id, step_index(m, k), FW_STEP_DEFAULT);
            rk_edit_data_end(e);
            return;
        default: break;
        }
        rk_edit_data_put(e, id, i, fw_step_make(fw_step_pitch(s), fw_step_gate(s), acc, sl, rat, prob) | (s & FW_STEP_NUDGE_MASK));
    } else {
        const int ti = track_index(m, row), si = FW_DSEQ_SETTINGS + row;
        const uint32_t t = fw_data_get(m, ti), set = fw_data_get(m, si);
        switch (it->action) {
        case RK_ACT_ACCENT: {
            const uint32_t bit = 1u << (16 + col);
            // Accenting a step turns it on.
            rk_edit_data_put(e, id, ti, t & bit ? t & ~bit : t | bit | 1u << col);
            break;
        }
        case RK_ACT_MUTE: rk_edit_data_put(e, id, si, fw_dseq_settings(fw_dseq_len(set), !fw_dseq_muted(set), fw_dseq_prob(set))); break;
        case RK_ACT_LENGTH: rk_edit_data_put(e, id, si, fw_dseq_settings(it->value, fw_dseq_muted(set), fw_dseq_prob(set))); break;
        case RK_ACT_TRACK_PROB: rk_edit_data_put(e, id, si, fw_dseq_settings(fw_dseq_len(set), fw_dseq_muted(set), it->value)); break;
        case RK_ACT_CLEAR: // its hits and their micro-timing
            rk_edit_data_put(e, id, ti, 0u);
            for (int q = 0; q < FW_SEQ_STEPS / 4; ++q) rk_edit_data_put(e, id, fw_dseq_nudge_index(rk_seq_pattern(m), row, 4 * q), 0u);
            break;
        case RK_ACT_NUDGE: {
            const int ni = fw_dseq_nudge_index(rk_seq_pattern(m), row, col);
            const int u = fw_drum_seq_nudge(m, rk_seq_pattern(m), row, col);
            rk_edit_data_put(e, id, ni, fw_dseq_nudge_put(fw_data_get(m, ni), col, it->value ? u + it->value : 0));
            break;
        }
        default: break;
        }
    }
    rk_edit_data_end(e);
}
