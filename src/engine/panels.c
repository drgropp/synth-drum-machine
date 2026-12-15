// Panel layouts of the 12 modules (see engine/panel.h). Indices are the
// modules' param / port order; test_panel_layouts checks that every param
// and port appears exactly once, inside the panel, and that no two widgets
// overlap.

#include "engine/panel.h"

#include "dsp/clock.h"
#include "dsp/kick.h"
#include "midi/midi_cv.h"
#include "midi/midi_trig.h"

#define KNOB(px, py, i) {.kind = FW_W_KNOB, .x = (px), .y = (py), .index = (i)}
#define SKNOB(px, py, i) {.kind = FW_W_KNOB_SMALL, .x = (px), .y = (py), .index = (i)}
#define SWITCH(px, py, i) {.kind = FW_W_SWITCH, .x = (px), .y = (py), .index = (i)}
#define IN(px, py, i) {.kind = FW_W_IN, .x = (px), .y = (py), .index = (i)}
#define OUT(px, py, i) {.kind = FW_W_OUT, .x = (px), .y = (py), .index = (i)}
#define LIGHT(px, py, t, fn, mode_, col)                                                                       \
    {.kind = FW_W_LIGHT, .x = (px), .y = (py), .index = -1, .text = (t), .light = (fn), .mode = (mode_),       \
     .color = (col)}
#define LABEL(px, py, t) {.kind = FW_W_LABEL, .x = (px), .y = (py), .index = -1, .text = (t)}
#define LAYOUT(name, hp_, tagfn)                                                                               \
    const FwPanelLayout name = {(hp_), (int)(sizeof name##_w / sizeof name##_w[0]), name##_w, (tagfn)}

void fw_panel_widget_rect(const FwPanelWidget* w, float* x, float* y, float* wd, float* ht) {
    float hw = 0, hh = 0;
    switch (w->kind) {
    case FW_W_KNOB: hw = hh = FW_KNOB_R; break;
    case FW_W_KNOB_SMALL: hw = hh = FW_KNOB_SMALL_R; break;
    case FW_W_SWITCH: hw = FW_SWITCH_W / 2, hh = FW_SWITCH_H / 2; break;
    case FW_W_IN: hw = hh = FW_JACK_R; break;
    case FW_W_OUT:
        *x = w->x - FW_OUT_BOX_W / 2, *y = w->y - FW_OUT_BOX_TOP;
        *wd = FW_OUT_BOX_W, *ht = FW_OUT_BOX_TOP + FW_OUT_BOX_BOTTOM;
        return;
    case FW_W_LIGHT: hw = hh = FW_LIGHT_R; break;
    case FW_W_LABEL: hw = 20, hh = 5; break;
    case FW_W_METER:
    case FW_W_PAD: *x = w->x, *y = w->y, *wd = w->w, *ht = w->h; return;
    }
    *x = w->x - hw, *y = w->y - hh, *wd = 2 * hw, *ht = 2 * hh;
}

// ---------------------------------------------------------------- lights

static float l_gate(const FwModule* m) { return fw_midi_cv_sounding((const FwMidiCv*)m) >= 0 ? 1.0f : 0.0f; }
static float l_trig_hits(const FwModule* m) { return (float)fw_midi_trig_hits((const FwMidiTrig*)m); }
static float l_beats(const FwModule* m) { return (float)fw_clock_beats((const FwClock*)m); }
static float l_sync(const FwModule* m) {
    const int st = fw_clock_ext_state((const FwClock*)m);
    return st == FW_CLOCK_EXT_RUNNING ? 1.0f : st == FW_CLOCK_EXT_STOPPED ? 0.35f : 0.0f;
}
static float l_kick_hits(const FwModule* m) { return (float)fw_kick_hits((const FwKick*)m); }

static const char* kick_tag(const FwModule* m) { return ((const FwKick*)m)->model->name; }

// ---------------------------------------------------------------- MIDI

static const FwPanelWidget fw_panel_midi_cv_w[] = {
    KNOB(34, 72, 0),  KNOB(86, 72, 1),     // OCTAVE, GLIDE
    KNOB(34, 140, 3), SKNOB(86, 140, 4),   // BEND, CHANNEL
    SWITCH(34, 200, 2),                    // RETRIG
    LIGHT(86, 200, "GATE", l_gate, FW_LIGHT_LEVEL, 0x9EE08A),
    OUT(34, 262, 0), OUT(86, 262, 1),      // pitch, gate
    OUT(34, 310, 2), OUT(86, 310, 3),      // retrig, vel
    OUT(34, 358, 4), OUT(86, 358, 5),      // mod, bend
};
LAYOUT(fw_panel_midi_cv, 8, NULL);

static const FwPanelWidget fw_panel_midi_trig_w[] = {
    SKNOB(45, 72, 0), SKNOB(45, 136, 1), // NOTE, CHANNEL
    LIGHT(45, 192, "HIT", l_trig_hits, FW_LIGHT_COUNT, 0xF0BA46),
    IN(27, 262, 0),   IN(63, 262, 1),    // trig, accent (thru)
    OUT(27, 340, 0),  OUT(63, 340, 1),
};
LAYOUT(fw_panel_midi_trig, 6, NULL);

static const FwPanelWidget fw_panel_clock_w[] = {
    KNOB(45, 74, 1),                         // BPM
    SWITCH(27, 140, 0), SWITCH(63, 140, 2),  // RUN, MIDI SYNC
    LIGHT(27, 192, "BEAT", l_beats, FW_LIGHT_COUNT, 0xF0BA46),
    LIGHT(63, 192, "EXT", l_sync, FW_LIGHT_LEVEL, 0x7FB8E0),
    OUT(27, 262, 0), OUT(63, 262, 1),        // clock, reset
    OUT(27, 340, 2), OUT(63, 340, 3),        // run, accent
};
LAYOUT(fw_panel_clock, 6, NULL);

// ---------------------------------------------------------------- sources

static const FwPanelWidget fw_panel_vco_w[] = {
    KNOB(28, 72, 0),   KNOB(75, 72, 1),   KNOB(122, 72, 2),  // COARSE, FINE, PW
    SKNOB(28, 142, 3), SKNOB(75, 142, 4), SKNOB(122, 142, 5), // PWM, FM, DRIFT
    IN(28, 230, 0),    IN(75, 230, 1),    IN(122, 230, 2),   // pitch, fm, pwm
    OUT(21, 340, 0),   OUT(57, 340, 1),   OUT(93, 340, 2),  OUT(129, 340, 3), // saw, pulse, tri, sine
};
LAYOUT(fw_panel_vco, 10, NULL);

static const FwPanelWidget fw_panel_noise_w[] = {
    SKNOB(30, 74, 0),
    OUT(30, 262, 0), OUT(30, 340, 1), // white, pink
};
LAYOUT(fw_panel_noise, 4, NULL);

// ---------------------------------------------------------------- shapers

static const FwPanelWidget fw_panel_mixer_w[] = {
    SKNOB(36, 66, 0),  IN(88, 66, 0),
    SKNOB(36, 122, 1), IN(88, 122, 1),
    SKNOB(36, 178, 2), IN(88, 178, 2),
    SKNOB(36, 234, 3), IN(88, 234, 3),
    KNOB(36, 316, 4),  OUT(88, 330, 0), // MASTER, out
};
LAYOUT(fw_panel_mixer, 8, NULL);

static const FwPanelWidget fw_panel_vcf_w[] = {
    KNOB(50, 76, 0),   KNOB(112, 76, 1),                      // CUTOFF, RES
    SKNOB(28, 150, 2), SKNOB(75, 150, 3), SKNOB(122, 150, 4), // CV AMT, KEYTRK, MOD AMT
    IN(22, 236, 0),    IN(58, 236, 1),    IN(94, 236, 2),  IN(130, 236, 3), // in, cv, pitch, mod
    OUT(28, 340, 0),   OUT(75, 340, 1),   OUT(122, 340, 2), // lp, bp, hp
};
LAYOUT(fw_panel_vcf, 10, NULL);

static const FwPanelWidget fw_panel_vca_w[] = {
    KNOB(45, 72, 0),                       // GAIN
    SKNOB(27, 140, 1), SKNOB(63, 140, 2),  // RESP, VEL AMT
    IN(27, 222, 0),    IN(63, 222, 1),     // in, cv
    IN(27, 284, 2),                        // vel
    OUT(45, 352, 0),
};
LAYOUT(fw_panel_vca, 6, NULL);

static const FwPanelWidget fw_panel_mix_w[] = {
    KNOB(45, 74, 0), KNOB(45, 146, 1), // SYNTH, KICK
    IN(27, 236, 0),  IN(63, 236, 1),
    OUT(45, 340, 0),
};
LAYOUT(fw_panel_mix, 6, NULL);

// ---------------------------------------------------------------- modulation

static const FwPanelWidget fw_panel_adsr_w[] = {
    KNOB(34, 72, 0),  KNOB(86, 72, 1),  // ATTACK, DECAY
    KNOB(34, 144, 2), KNOB(86, 144, 3), // SUSTAIN, RELEASE
    IN(34, 236, 0),   IN(86, 236, 1),   // gate, trig
    OUT(60, 340, 0),
};
LAYOUT(fw_panel_adsr, 8, NULL);

// ---------------------------------------------------------------- drums

static const FwPanelWidget fw_panel_kick_w[] = {
    KNOB(45, 66, 0),   KNOB(115, 66, 1),  KNOB(185, 66, 2),  KNOB(255, 66, 3),  // PITCH, P DEPTH, P CURVE, P DECAY
    KNOB(45, 126, 4),  KNOB(115, 126, 5), KNOB(185, 126, 6), KNOB(255, 126, 7), // ATTACK, HOLD, LENGTH, PHASE
    KNOB(45, 186, 8),  KNOB(115, 186, 9), KNOB(185, 186, 10), KNOB(255, 186, 11), // TRS LVL, TRS DEC, TRS TONE, DRIVE
    KNOB(45, 246, 12), KNOB(115, 246, 13),                                       // ACCENT, LEVEL
    {.kind = FW_W_PAD, .x = 152, .y = 224, .w = 136, .h = 48, .index = -1, .text = "HIT"},
    IN(45, 332, 0),    IN(105, 332, 1),   IN(165, 332, 2), // trig, accent, pitch
    LIGHT(210, 332, "HIT", l_kick_hits, FW_LIGHT_COUNT, 0xF0BA46),
    OUT(258, 340, 0),
};
LAYOUT(fw_panel_kick, 20, kick_tag);

// ---------------------------------------------------------------- output

static const FwPanelWidget fw_panel_output_w[] = {
    KNOB(60, 66, 0),
    {.kind = FW_W_METER, .x = 26, .y = 100, .w = 68, .h = 162, .index = -1},
    IN(34, 298, 0),  IN(86, 298, 1),  // l, r (r normalled to l)
    OUT(34, 352, 0), OUT(86, 352, 1),
};
LAYOUT(fw_panel_output, 8, NULL);
