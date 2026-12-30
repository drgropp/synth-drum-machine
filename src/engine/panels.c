// Panel layouts of the modules (see engine/panel.h). Indices are the
// modules' param / port order; test_panel_layouts checks that every param
// and port appears exactly once, inside the panel, and that no two widgets
// overlap.

#include "engine/panel.h"

#include <math.h>

#include "engine/registry.h"

#include "dsp/clock.h"
#include "dsp/drum_seq.h"
#include "dsp/hat.h"
#include "dsp/kick.h"
#include "midi/gamepad.h"
#include "dsp/drive.h"
#include "dsp/poly_utils.h"
#include "dsp/reverb.h"
#include "dsp/chorus.h"
#include "dsp/crush.h"
#include "dsp/delay.h"
#include "dsp/ladder.h"
#include "dsp/mixer.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"
#include "dsp/lfo.h"
#include "dsp/snare.h"
#include "dsp/step_seq.h"
#include "midi/midi_cv.h"
#include "midi/midi_trig.h"
#include "midi/pads.h"
#include "dsp/epiano.h"
#include "dsp/free_pitch.h"
#include "dsp/free_time.h"
#include "dsp/pitch_readout.h"
#include "dsp/quantizer.h"
#include "dsp/tuning_mod.h"

#define KNOB(px, py, i) {.kind = FW_W_KNOB, .x = (px), .y = (py), .index = (i)}
#define SKNOB(px, py, i) {.kind = FW_W_KNOB_SMALL, .x = (px), .y = (py), .index = (i)}
#define CHOICE(px, py, i) {.kind = FW_W_KNOB_SMALL, .x = (px), .y = (py), .index = (i), .show_choice = 1}
#define SWITCH(px, py, i) {.kind = FW_W_SWITCH, .x = (px), .y = (py), .index = (i)}
#define IN(px, py, i) {.kind = FW_W_IN, .x = (px), .y = (py), .index = (i)}
#define OUT(px, py, i) {.kind = FW_W_OUT, .x = (px), .y = (py), .index = (i)}
#define LIGHT(px, py, t, fn, mode_, col)                                                                       \
    {.kind = FW_W_LIGHT, .x = (px), .y = (py), .index = -1, .text = (t), .light = (fn), .mode = (mode_),       \
     .color = (col)}
#define LABEL(px, py, t) {.kind = FW_W_LABEL, .x = (px), .y = (py), .index = -1, .text = (t)}
#define LAYOUT(name, hp_, tagfn)                                                                               \
    const FwPanelLayout name = {(hp_), (int)(sizeof name##_w / sizeof name##_w[0]), name##_w, (tagfn)}

FwKnobSize fw_panel_knob_size(const FwModuleType* t, const FwPanelWidget* w) {
    if (t && t->knobs)
        for (const FwKnobPick* k = t->knobs; k->param >= 0; ++k)
            if (k->param == w->index && k->size != FW_KNOB_AUTO) return k->size;
    return w->kind == FW_W_KNOB ? FW_KNOB_MEDIUM : FW_KNOB_TRIM;
}

float fw_panel_knob_r(FwKnobSize s) {
    return s == FW_KNOB_LARGE ? FW_KNOB_LARGE_R : s == FW_KNOB_TRIM ? FW_KNOB_SMALL_R : FW_KNOB_R;
}

void fw_panel_knob_ring(FwKnobSize s, float* t0, float* t1) {
    const float r = fw_panel_knob_r(s);
    // (MEDIUM and TRIM: as before milestone 10)
    *t0 = r + (s == FW_KNOB_TRIM ? 3.0f : s == FW_KNOB_LARGE ? 3.0f : 4.0f);
    *t1 = r + (s == FW_KNOB_TRIM ? 5.0f : s == FW_KNOB_LARGE ? 6.0f : 7.0f);
}

void fw_panel_widget_rect(const FwModuleType* t, const FwPanelWidget* w, float* x, float* y, float* wd, float* ht) {
    float hw = 0, hh = 0;
    switch (w->kind) {
    case FW_W_KNOB:
    case FW_W_KNOB_SMALL: hw = hh = fw_panel_knob_r(fw_panel_knob_size(t, w)); break;
    case FW_W_SWITCH: hw = FW_SWITCH_W / 2, hh = FW_SWITCH_H / 2; break;
    case FW_W_IN: hw = hh = FW_JACK_R; break;
    case FW_W_OUT:
        *x = w->x - FW_OUT_BOX_W / 2, *y = w->y - FW_OUT_BOX_TOP;
        *wd = FW_OUT_BOX_W, *ht = FW_OUT_BOX_TOP + FW_OUT_BOX_BOTTOM;
        return;
    case FW_W_LIGHT: hw = hh = FW_LIGHT_R; break;
    case FW_W_LABEL: hw = 20, hh = 5; break;
    case FW_W_METER:
    case FW_W_PAD:
    case FW_W_GRID:
    case FW_W_SCALE:
    case FW_W_READOUT:
    case FW_W_GAMEPAD: *x = w->x, *y = w->y, *wd = w->w, *ht = w->h; return;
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

static float l_lfo(const FwModule* m) { return fminf(fabsf(fw_lfo_level((const FwLfo*)m)) * 0.2f, 1.0f); }
static float l_snare_hits(const FwModule* m) { return (float)fw_snare_hits((const FwSnare*)m); }
static float l_hat_hits(const FwModule* m) { return (float)fw_hat_hits((const FwHat*)m); }

static const char* kick_tag(const FwModule* m) { return fw_kick_model((const FwKick*)m)->name; }

// ---------------------------------------------------------------- MIDI

static const FwPanelWidget fw_panel_midi_cv_w[] = {
    SKNOB(22, 66, FW_MCV_P_OCTAVE),    SKNOB(60, 66, FW_MCV_P_GLIDE),     SKNOB(98, 66, FW_MCV_P_BEND),
    SKNOB(22, 118, FW_MCV_P_CHANNEL),  SWITCH(60, 118, FW_MCV_P_RETRIG),  SWITCH(98, 118, FW_MCV_P_LISTEN),
    SKNOB(22, 168, FW_MCV_P_CHANNELS), CHOICE(60, 168, FW_MCV_P_ALLOC),   SKNOB(98, 168, FW_MCV_P_UNISON),
    SKNOB(40, 214, FW_MCV_P_DETUNE),   SKNOB(80, 214, FW_MCV_P_SPREAD), // (10 polish: their labels clear the outputs)
    LIGHT(100, 34, "GATE", l_gate, FW_LIGHT_LEVEL, 0x9EE08A),
    OUT(22, 268, FW_MCV_OUT_PITCH), OUT(60, 268, FW_MCV_OUT_GATE), OUT(98, 268, FW_MCV_OUT_TRIG),
    OUT(22, 313, FW_MCV_OUT_VEL),   OUT(60, 313, FW_MCV_OUT_MOD),  OUT(98, 313, FW_MCV_OUT_BEND),
    OUT(60, 358, FW_MCV_OUT_PAN),   IN(98, 358, FW_MCV_IN_TUNING),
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
    KNOB(60, 74, 1),                         // BPM
    SWITCH(36, 140, 0), SWITCH(84, 140, 2),  // RUN, MIDI SYNC
    LIGHT(36, 192, "BEAT", l_beats, FW_LIGHT_COUNT, 0xF0BA46),
    LIGHT(84, 192, "EXT", l_sync, FW_LIGHT_LEVEL, 0x7FB8E0),
    OUT(22, 262, 0), OUT(60, 262, 4), OUT(98, 262, 1), // clock, 16th, reset
    OUT(41, 340, 2), OUT(79, 340, 3),                  // run, accent
};
LAYOUT(fw_panel_clock, 8, NULL);

// ---------------------------------------------------------------- sources

static const FwPanelWidget fw_panel_vco_w[] = {
    KNOB(28, 64, FW_VCO_P_COARSE), KNOB(75, 64, FW_VCO_P_FINE), KNOB(122, 64, FW_VCO_P_PW),
    SKNOB(21, 124, FW_VCO_P_PWM),  SKNOB(57, 124, FW_VCO_P_FM),  SKNOB(93, 124, FW_VCO_P_LINFM),
    SKNOB(129, 124, FW_VCO_P_DRIFT),
    IN(21, 186, FW_VCO_IN_PITCH),  IN(57, 186, FW_VCO_IN_FM),    IN(93, 186, FW_VCO_IN_PWM),
    IN(129, 186, FW_VCO_IN_LIN),
    IN(21, 244, FW_VCO_IN_SYNC),   IN(57, 244, FW_VCO_IN_SOFT),  IN(93, 244, FW_VCO_IN_GATE),
    SKNOB(129, 244, FW_VCO_P_ANALOG),
    OUT(21, 340, 0),   OUT(57, 340, 1),   OUT(93, 340, 2),  OUT(129, 340, 3), // saw, pulse, tri, sine
};
LAYOUT(fw_panel_vco, 10, NULL);

static const FwPanelWidget fw_panel_noise_w[] = {
    SKNOB(30, 74, 0), SKNOB(30, 150, 1), // LEVEL, CHANNELS
    OUT(30, 262, 0), OUT(30, 340, 1), // white, pink
};
LAYOUT(fw_panel_noise, 4, NULL);

// ---------------------------------------------------------------- shapers

static const FwPanelWidget fw_panel_mixer_w[] = {
    SKNOB(36, 66, 0),  IN(88, 66, 0),
    SKNOB(36, 122, 1), IN(88, 122, 1),
    SKNOB(36, 178, 2), IN(88, 178, 2),
    SKNOB(36, 234, 3), IN(88, 234, 3),
    KNOB(36, 324, 4),  OUT(88, 340, 0), // MASTER, out
    SKNOB(88, 280, FW_MIX_P_ANALOG), SWITCH(36, 280, FW_MIX_P_MODE), // (10 polish: MODE's choice clear of LEVEL 4's label)
};
LAYOUT(fw_panel_mixer, 8, NULL);

static const FwPanelWidget fw_panel_vcf_w[] = {
    KNOB(28, 70, FW_VCF_P_CUTOFF), KNOB(75, 70, FW_VCF_P_RES), KNOB(122, 70, FW_VCF_P_DRIVE),
    SKNOB(21, 140, 2), SKNOB(57, 140, 3), SKNOB(93, 140, 4), SKNOB(129, 140, FW_VCF_P_ANALOG), // CV AMT, KEYTRK, MOD AMT
    IN(22, 230, 0),    IN(58, 230, 1),    IN(94, 230, 2),  IN(130, 230, 3), // in, cv, pitch, mod
    OUT(28, 340, 0),   OUT(75, 340, 1),   OUT(122, 340, 2), // lp, bp, hp
};
LAYOUT(fw_panel_vcf, 10, NULL);

static const FwPanelWidget fw_panel_crush_w[] = {
    KNOB(45, 72, FW_CRUSH_P_BITS),
    SKNOB(27, 140, FW_CRUSH_P_RATE), SKNOB(63, 140, FW_CRUSH_P_MIX),
    IN(27, 284, FW_CRUSH_IN_L),      IN(63, 284, FW_CRUSH_IN_R),
    OUT(27, 352, FW_CRUSH_OUT_L),    OUT(63, 352, FW_CRUSH_OUT_R),
};
LAYOUT(fw_panel_crush, 6, NULL);

static const FwPanelWidget fw_panel_vca_w[] = {
    KNOB(45, 72, 0),                       // GAIN
    SKNOB(27, 140, 1), SKNOB(63, 140, 2),  // RESP, VEL AMT
    IN(27, 222, 0),    IN(63, 222, 1),     // in, cv
    IN(27, 284, 2),    SKNOB(63, 280, FW_VCA_P_ANALOG), // vel, ANALOG
    OUT(45, 352, 0),
};

static const FwPanelWidget fw_panel_ladder_w[] = {
    KNOB(28, 64, FW_LAD_P_CUTOFF),     KNOB(75, 64, FW_LAD_P_RES),       KNOB(122, 64, FW_LAD_P_DRIVE),
    SKNOB(28, 128, FW_LAD_P_CV_AMT),   SKNOB(75, 128, FW_LAD_P_KEYTRACK), SKNOB(122, 128, FW_LAD_P_ANALOG),
    SWITCH(45, 186, FW_LAD_P_BASS),    SWITCH(105, 186, FW_LAD_P_POLES),
    IN(28, 250, FW_LAD_IN_AUDIO),      IN(75, 250, FW_LAD_IN_CV),        IN(122, 250, FW_LAD_IN_PITCH),
    OUT(75, 340, FW_LAD_OUT),
};
LAYOUT(fw_panel_ladder, 10, NULL);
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

static const FwPanelWidget fw_panel_lfo_w[] = {
    KNOB(34, 72, FW_LFO_P_RATE),     SKNOB(86, 72, FW_LFO_P_SHAPE),
    SWITCH(34, 132, FW_LFO_P_SYNC),  SKNOB(86, 132, FW_LFO_P_DIV),
    SKNOB(34, 186, FW_LFO_P_PHASE),  SWITCH(86, 186, FW_LFO_P_BIPOLAR),
    LIGHT(60, 222, "LFO", l_lfo, FW_LIGHT_LEVEL, 0),
    SKNOB(26, 232, FW_LFO_P_CHANNELS), SKNOB(90, 232, FW_LFO_P_POLY_PHASE), // (10 polish: labels inside the panel)
    IN(22, 286, 0), IN(60, 286, 1), IN(98, 286, 2), // clock, reset, rate (10: lower, clear of the labels above)
    OUT(60, 345, 0),
};
LAYOUT(fw_panel_lfo, 8, NULL);

static const FwPanelWidget fw_panel_clock_div_w[] = {
    IN(34, 72, 0), IN(86, 72, 1),                     // clock, reset
    OUT(22, 170, 0), OUT(60, 170, 1), OUT(98, 170, 2), // /2 /3 /4
    OUT(41, 250, 3), OUT(79, 250, 4),                  // /8 /16
    OUT(41, 335, 5), OUT(79, 335, 6),                  // x2 x4
};
LAYOUT(fw_panel_clock_div, 8, NULL);

static const FwPanelWidget fw_panel_sample_hold_w[] = {
    IN(30, 90, 0), IN(30, 170, 1), // in (noise when unpatched), trig
    OUT(30, 340, 0),
};
LAYOUT(fw_panel_sample_hold, 4, NULL);

static const FwPanelWidget fw_panel_quantizer_w[] = {
    {.kind = FW_W_SCALE, .x = 8, .y = 44, .w = 104, .h = 26, .index = -1},
    SKNOB(34, 112, 0), SKNOB(86, 112, 1), // ROOT, TRANSPOSE
    SWITCH(60, 160, FW_QUANT_P_NOTES),    // SCALE / TUNING
    IN(34, 210, 0), IN(86, 210, 1),       // in, trig
    IN(60, 270, FW_QUANT_IN_TUNING),
    OUT(34, 340, 0), OUT(86, 340, 1),     // out, changed
};
LAYOUT(fw_panel_quantizer, 8, NULL);

// ---------------------------------------------------------------- tuning (8)

static const FwPanelWidget fw_panel_tuning_w[] = {
    {.kind = FW_W_SCALE, .x = 8, .y = 44, .w = 104, .h = 26, .index = FW_SCW_SCALE},
    {.kind = FW_W_SCALE, .x = 8, .y = 96, .w = 104, .h = 26, .index = FW_SCW_KBM},
    KNOB(34, 172, FW_TUN_P_A), CHOICE(86, 176, FW_TUN_P_ROOT),
    SWITCH(60, 236, FW_TUN_P_JI),
    OUT(60, 340, FW_TUN_OUT),
};
LAYOUT(fw_panel_tuning, 8, NULL);

static const FwPanelWidget fw_panel_free_pitch_w[] = {
    KNOB(40, 72, FW_FP_P_PITCH),   KNOB(110, 72, FW_FP_P_FINE),
    SKNOB(30, 134, FW_FP_P_MOD),   SKNOB(75, 134, FW_FP_P_X),     SKNOB(120, 134, FW_FP_P_Y),
    SKNOB(30, 190, FW_FP_P_GLIDE), SKNOB(75, 190, FW_FP_P_CURVE), SKNOB(120, 190, FW_FP_P_SNAP),
    IN(30, 254, FW_FP_IN_CV),      IN(75, 254, FW_FP_IN_MOD),     IN(120, 254, FW_FP_IN_X),
    IN(30, 306, FW_FP_IN_Y),       IN(75, 306, FW_FP_IN_TUNING),
    OUT(120, 344, FW_FP_OUT_PITCH),
};
LAYOUT(fw_panel_free_pitch, 10, NULL);

static float l_ft_hits(const FwModule* m) { return (float)fw_free_time_hits((const FwFreeTime*)m); }

static const FwPanelWidget fw_panel_free_time_w[] = {
    IN(26, 50, FW_FT_IN(0)), IN(26, 98, FW_FT_IN_ACC(0)), SKNOB(26, 148, FW_FT_P_NUDGE(0)),
    SKNOB(26, 198, FW_FT_P_DRIFT(0)), SKNOB(26, 248, FW_FT_P_JITTER(0)), OUT(26, 300, FW_FT_OUT(0)),
    OUT(26, 350, FW_FT_OUT_VEL(0)),
    IN(74, 50, FW_FT_IN(1)), IN(74, 98, FW_FT_IN_ACC(1)), SKNOB(74, 148, FW_FT_P_NUDGE(1)),
    SKNOB(74, 198, FW_FT_P_DRIFT(1)), SKNOB(74, 248, FW_FT_P_JITTER(1)), OUT(74, 300, FW_FT_OUT(1)),
    OUT(74, 350, FW_FT_OUT_VEL(1)),
    IN(122, 50, FW_FT_IN(2)), IN(122, 98, FW_FT_IN_ACC(2)), SKNOB(122, 148, FW_FT_P_NUDGE(2)),
    SKNOB(122, 198, FW_FT_P_DRIFT(2)), SKNOB(122, 248, FW_FT_P_JITTER(2)), OUT(122, 300, FW_FT_OUT(2)),
    OUT(122, 350, FW_FT_OUT_VEL(2)),
    IN(170, 50, FW_FT_IN(3)), IN(170, 98, FW_FT_IN_ACC(3)), SKNOB(170, 148, FW_FT_P_NUDGE(3)),
    SKNOB(170, 198, FW_FT_P_DRIFT(3)), SKNOB(170, 248, FW_FT_P_JITTER(3)), OUT(170, 300, FW_FT_OUT(3)),
    OUT(170, 350, FW_FT_OUT_VEL(3)),
    IN(218, 50, FW_FT_IN(4)), IN(218, 98, FW_FT_IN_ACC(4)), SKNOB(218, 148, FW_FT_P_NUDGE(4)),
    SKNOB(218, 198, FW_FT_P_DRIFT(4)), SKNOB(218, 248, FW_FT_P_JITTER(4)), OUT(218, 300, FW_FT_OUT(4)),
    OUT(218, 350, FW_FT_OUT_VEL(4)),
    IN(266, 50, FW_FT_IN(5)), IN(266, 98, FW_FT_IN_ACC(5)), SKNOB(266, 148, FW_FT_P_NUDGE(5)),
    SKNOB(266, 198, FW_FT_P_DRIFT(5)), SKNOB(266, 248, FW_FT_P_JITTER(5)), OUT(266, 300, FW_FT_OUT(5)),
    OUT(266, 350, FW_FT_OUT_VEL(5)),
    IN(314, 50, FW_FT_IN(6)), IN(314, 98, FW_FT_IN_ACC(6)), SKNOB(314, 148, FW_FT_P_NUDGE(6)),
    SKNOB(314, 198, FW_FT_P_DRIFT(6)), SKNOB(314, 248, FW_FT_P_JITTER(6)), OUT(314, 300, FW_FT_OUT(6)),
    OUT(314, 350, FW_FT_OUT_VEL(6)),
    IN(362, 50, FW_FT_IN(7)), IN(362, 98, FW_FT_IN_ACC(7)), SKNOB(362, 148, FW_FT_P_NUDGE(7)),
    SKNOB(362, 198, FW_FT_P_DRIFT(7)), SKNOB(362, 248, FW_FT_P_JITTER(7)), OUT(362, 300, FW_FT_OUT(7)),
    OUT(362, 350, FW_FT_OUT_VEL(7)),
    KNOB(428, 66, FW_FT_P_FEEL),          KNOB(484, 66, FW_FT_P_LOOKAHEAD),
    SKNOB(428, 126, FW_FT_P_VELOCITY),    SKNOB(484, 126, FW_FT_P_GHOST_AT), // (10 polish: clear of GHOST SIDE's choice)
    SKNOB(428, 186, FW_FT_P_GHOST),       CHOICE(484, 186, FW_FT_P_GHOST_SIDE),
    SKNOB(428, 240, FW_FT_P_GHOST_LVL),   IN(484, 240, FW_FT_IN_RESET),
    {.kind = FW_W_READOUT, .x = 400, .y = 270, .w = 108, .h = 24, .index = -1},
    {.kind = FW_W_SCALE, .x = 400, .y = 298, .w = 64, .h = 20, .index = FW_SCW_RESEED},
    LIGHT(486, 308, "HIT", l_ft_hits, FW_LIGHT_COUNT, 0xF0BA46),
    OUT(428, 354, FW_FT_OUT_POLY),        OUT(484, 354, FW_FT_OUT_POLY_VEL), // (10 polish: clear of GROOVE)
};
LAYOUT(fw_panel_free_time, 34, NULL);

static const FwPanelWidget fw_panel_pitch_readout_w[] = {
    {.kind = FW_W_READOUT, .x = 8, .y = 44, .w = 104, .h = 150, .index = -1},
    IN(34, 300, FW_PR_IN_PITCH), IN(86, 300, FW_PR_IN_TUNING),
};
LAYOUT(fw_panel_pitch_readout, 8, NULL);

// ---------------------------------------------------------------- sequencers

static const FwPanelWidget fw_panel_step_seq_w[] = {
    {.kind = FW_W_GRID, .x = 19, .y = 40, .w = 352, .h = 164, .index = FW_GRID_STEP_SEQ},
    SKNOB(40, 238, 0), SKNOB(95, 238, 1), SKNOB(150, 238, 2), SKNOB(205, 238, 3), SKNOB(260, 238, 4),
    IN(40, 330, 0), IN(95, 330, 1), IN(150, 330, FW_SSEQ_IN_TUNING),     // clock, reset, tuning
    OUT(200, 340, 0), OUT(250, 340, 1), OUT(300, 340, 2), OUT(350, 340, 3), // pitch, gate, accent, trig
};
LAYOUT(fw_panel_step_seq, 26, NULL);

static const FwPanelWidget fw_panel_drum_seq_w[] = {
    LABEL(24, 51, "1"), LABEL(24, 73, "2"), LABEL(24, 95, "3"),
    LABEL(24, 117, "4"), LABEL(24, 139, "5"), LABEL(24, 161, "6"),
    {.kind = FW_W_GRID, .x = 48, .y = 40, .w = 352, .h = 132, .index = FW_GRID_DRUM_SEQ},
    KNOB(60, 216, 0), SKNOB(120, 216, 1), // SWING, PATTERN
    IN(190, 216, 0), IN(240, 216, 1),     // clock, reset
    OUT(45, 290, 0), OUT(111, 290, 2), OUT(177, 290, 4), OUT(243, 290, 6), OUT(309, 290, 8), OUT(375, 290, 10),
    OUT(45, 352, 1), OUT(111, 352, 3), OUT(177, 352, 5), OUT(243, 352, 7), OUT(309, 352, 9), OUT(375, 352, 11),
};
LAYOUT(fw_panel_drum_seq, 28, NULL);

// ---------------------------------------------------------------- drums

static const FwPanelWidget fw_panel_kick_w[] = {
    KNOB(45, 62, 0),   KNOB(115, 62, 1),  KNOB(185, 62, 2),  KNOB(255, 62, 3),  // PITCH, P DEPTH, P CURVE, P DECAY
    KNOB(45, 118, 4),  KNOB(115, 118, 5), KNOB(185, 118, 6), KNOB(255, 118, 7), // ATTACK, HOLD, LENGTH, PHASE
    KNOB(45, 174, 8),  KNOB(115, 174, 9), KNOB(185, 174, 10), KNOB(255, 174, 11), // TRS LVL, TRS DEC, TRS TONE, DRIVE
    KNOB(45, 230, 12), KNOB(115, 230, 13), KNOB(185, 230, FW_KICK_P_COLOUR), KNOB(255, 230, FW_KICK_P_WIDTH),
    CHOICE(45, 298, FW_KICK_P_MODEL),
    {.kind = FW_W_PAD, .x = 92, .y = 288, .w = 112, .h = 28, .index = -1, .text = "HIT"},
    LIGHT(232, 302, "HIT", l_kick_hits, FW_LIGHT_COUNT, 0xF0BA46),
    IN(40, 352, 0),    IN(90, 352, 1),   IN(140, 352, 2), // trig, accent, pitch
    OUT(210, 352, FW_KICK_OUT), OUT(262, 352, FW_KICK_OUT_R),
};
LAYOUT(fw_panel_kick, 20, kick_tag);

static const char* snare_tag(const FwModule* m) { return ((const FwSnare*)m)->host.model->name; }
static const char* hat_tag(const FwModule* m) { return ((const FwHat*)m)->host.model->name; }

static const FwPanelWidget fw_panel_snare_w[] = {
    KNOB(28, 72, 0),   KNOB(75, 72, 1),   KNOB(122, 72, 2),  // TUNE, TONE, BODY
    KNOB(28, 140, 3),  KNOB(75, 140, 4),  KNOB(122, 140, 5), // SNAP, COLOR, DRIVE
    SKNOB(28, 204, 6), SKNOB(75, 204, 7),                    // ACCENT, LEVEL
    {.kind = FW_W_PAD, .x = 100, .y = 188, .w = 44, .h = 32, .index = 0, .text = "HIT"},
    IN(28, 268, 0), IN(75, 268, 1), IN(122, 268, 2),        // trig, accent, pitch
    LIGHT(122, 318, "HIT", l_snare_hits, FW_LIGHT_COUNT, 0xF0BA46),
    OUT(75, 345, 0),
};
LAYOUT(fw_panel_snare, 10, snare_tag);

static const FwPanelWidget fw_panel_hat_w[] = {
    KNOB(28, 72, 0),   KNOB(75, 72, 1),   KNOB(122, 72, 4),  // TUNE, TONE, DRIVE
    KNOB(28, 140, 2),  KNOB(75, 140, 3),  KNOB(122, 140, 6), // CLOSED, OPEN, LEVEL
    SKNOB(24, 204, 5),                                       // ACCENT
    {.kind = FW_W_PAD, .x = 50, .y = 188, .w = 44, .h = 32, .index = 0, .text = "CH"},
    {.kind = FW_W_PAD, .x = 100, .y = 188, .w = 44, .h = 32, .index = 1, .text = "OH"},
    IN(28, 268, 0), IN(75, 268, 1), IN(122, 268, 2),        // closed, open, accent
    LIGHT(122, 318, "HIT", l_hat_hits, FW_LIGHT_COUNT, 0xF0BA46),
    OUT(75, 345, 0),
};
LAYOUT(fw_panel_hat, 10, hat_tag);

// ---------------------------------------------------------------- pads

static const FwPanelWidget fw_panel_pads_w[] = {
    {.kind = FW_W_GRID, .x = 12, .y = 40, .w = 216, .h = 216, .index = FW_GRID_PADS},
    SKNOB(270, 66, FW_PADS_P_CHANNEL), SKNOB(346, 66, FW_PADS_P_KEY_VEL),
    KNOB(270, 132, FW_PADS_P_REPEAT),
    SWITCH(346, 124, FW_PADS_P_RECORD), SWITCH(346, 180, FW_PADS_P_QUANTIZE), SWITCH(270, 190, FW_PADS_P_FREE),
    IN(260, 238, FW_PADS_IN_CLOCK), IN(310, 238, FW_PADS_IN_RESET),
    OUT(28, 300, 0),  OUT(76, 300, 2),  OUT(124, 300, 4),  OUT(172, 300, 6),
    OUT(220, 300, 8), OUT(268, 300, 10), OUT(316, 300, 12), OUT(364, 300, 14),
    OUT(28, 356, 1),  OUT(76, 356, 3),  OUT(124, 356, 5),  OUT(172, 356, 7),
    OUT(220, 356, 9), OUT(268, 356, 11), OUT(316, 356, 13), OUT(364, 356, 15),
};
LAYOUT(fw_panel_pads, 26, NULL);

// ---------------------------------------------------------------- epiano

static float l_ep_voices(const FwModule* m) { // lit while any voice sounds, brighter with more
    const int v = fw_epiano_voices((const FwEpiano*)m);
    return v ? 0.45f + 0.55f * (float)v / FW_EP_VOICES : 0.0f;
}
static const char* ep_tag(const FwModule* m) { return fw_epiano_model((const FwEpiano*)m)->name; }

static const FwPanelWidget fw_panel_epiano_w[] = {
    SWITCH(34, 76, FW_EP_P_MODEL), KNOB(101, 72, FW_EP_P_TONE), KNOB(168, 72, FW_EP_P_DRIVE), KNOB(235, 72, FW_EP_P_DECAY),
    KNOB(34, 140, FW_EP_P_HAMMER), KNOB(101, 140, FW_EP_P_SPREAD), KNOB(168, 140, FW_EP_P_TREM_RATE),
    KNOB(235, 140, FW_EP_P_TREM_DEPTH),
    KNOB(34, 208, FW_EP_P_LEVEL), SKNOB(101, 208, FW_EP_P_CHANNEL), SWITCH(168, 208, FW_EP_P_LISTEN),
    LIGHT(235, 208, "VOICES", l_ep_voices, FW_LIGHT_LEVEL, 0xC9A26B),
    SKNOB(34, 296, FW_EP_P_BEND), OUT(101, 310, FW_EP_OUT_L), OUT(168, 310, FW_EP_OUT_R),
    CHOICE(235, 296, FW_EP_P_MOD_DEST), IN(235, 352, FW_EP_IN_TUNING),
};
LAYOUT(fw_panel_epiano, 18, ep_tag);

// ---------------------------------------------------------------- GAMEPAD

static const char* gp_tag(const FwModule* m) { return ((const FwGamepad*)m)->status; }
#define GP_LIGHT_FN(b) \
    static float l_gp_##b(const FwModule* m) { return (fw_gamepad_held((const FwGamepad*)m) >> (b)) & 1u ? 1.0f : 0.0f; }
GP_LIGHT_FN(0)
GP_LIGHT_FN(1)
GP_LIGHT_FN(2)
GP_LIGHT_FN(3)
GP_LIGHT_FN(4)
GP_LIGHT_FN(5)
GP_LIGHT_FN(6)
GP_LIGHT_FN(7)
GP_LIGHT_FN(8)
GP_LIGHT_FN(9)
#define GP_DISPLAY(px, py, ww, hh, part) {.kind = FW_W_GAMEPAD, .x = (px), .y = (py), .w = (ww), .h = (hh), .index = (part)}
#define GP_OUT_X(i) (25 + 34 * (i))

static const FwPanelWidget fw_panel_gamepad_w[] = {
    GP_DISPLAY(10, 34, 370, 16, FW_GPW_NAME),
    GP_DISPLAY(12, 58, 72, 72, FW_GPW_LSTICK),
    GP_DISPLAY(92, 58, 10, 72, FW_GPW_L2),
    GP_DISPLAY(288, 58, 10, 72, FW_GPW_R2),
    GP_DISPLAY(306, 58, 72, 72, FW_GPW_RSTICK),
    LIGHT(140, 66, "UP", l_gp_4, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(122, 86, "LT", l_gp_6, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(158, 86, "RT", l_gp_7, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(140, 106, "DN", l_gp_5, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(182, 66, "SHARE", l_gp_9, FW_LIGHT_LEVEL, 0x7FB8E0),
    LIGHT(210, 66, "OPT", l_gp_8, FW_LIGHT_LEVEL, 0x7FB8E0),
    LIGHT(252, 66, "TRI", l_gp_0, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(234, 86, "SQR", l_gp_2, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(270, 86, "CIR", l_gp_1, FW_LIGHT_LEVEL, 0xF0BA46),
    LIGHT(252, 106, "X", l_gp_3, FW_LIGHT_LEVEL, 0xF0BA46),
    SKNOB(30, 164, FW_GP_P_L_DEAD),   SKNOB(75, 164, FW_GP_P_L_SLEW),   SKNOB(120, 164, FW_GP_P_L_RANGE),
    KNOB(195, 166, FW_GP_P_KEY_VEL),
    SKNOB(270, 164, FW_GP_P_R_DEAD),  SKNOB(315, 164, FW_GP_P_R_SLEW),  SKNOB(360, 164, FW_GP_P_R_RANGE),
    CHOICE(45, 226, FW_GP_P_L_INV),   CHOICE(100, 226, FW_GP_P_L_QUANT),
    SWITCH(155, 226, FW_GP_P_OPTIONS), SWITCH(195, 226, FW_GP_P_SHARE), SWITCH(235, 226, FW_GP_P_TO_PADS),
    CHOICE(290, 226, FW_GP_P_R_INV),  CHOICE(345, 226, FW_GP_P_R_QUANT),
    OUT(GP_OUT_X(0), 292, FW_GP_OUT_TRIG(0)), OUT(GP_OUT_X(1), 292, FW_GP_OUT_TRIG(1)),
    OUT(GP_OUT_X(2), 292, FW_GP_OUT_TRIG(2)), OUT(GP_OUT_X(3), 292, FW_GP_OUT_TRIG(3)),
    OUT(GP_OUT_X(4), 292, FW_GP_OUT_TRIG(4)), OUT(GP_OUT_X(5), 292, FW_GP_OUT_TRIG(5)),
    OUT(GP_OUT_X(6), 292, FW_GP_OUT_TRIG(6)), OUT(GP_OUT_X(7), 292, FW_GP_OUT_TRIG(7)),
    OUT(GP_OUT_X(8), 292, FW_GP_OUT_LX), OUT(GP_OUT_X(9), 292, FW_GP_OUT_LY), OUT(GP_OUT_X(10), 292, FW_GP_OUT_L2),
    OUT(GP_OUT_X(0), 347, FW_GP_OUT_ACC(0)), OUT(GP_OUT_X(1), 347, FW_GP_OUT_ACC(1)),
    OUT(GP_OUT_X(2), 347, FW_GP_OUT_ACC(2)), OUT(GP_OUT_X(3), 347, FW_GP_OUT_ACC(3)),
    OUT(GP_OUT_X(4), 347, FW_GP_OUT_ACC(4)), OUT(GP_OUT_X(5), 347, FW_GP_OUT_ACC(5)),
    OUT(GP_OUT_X(6), 347, FW_GP_OUT_ACC(6)), OUT(GP_OUT_X(7), 347, FW_GP_OUT_ACC(7)),
    OUT(GP_OUT_X(8), 347, FW_GP_OUT_RX), OUT(GP_OUT_X(9), 347, FW_GP_OUT_RY), OUT(GP_OUT_X(10), 347, FW_GP_OUT_R2),
};
LAYOUT(fw_panel_gamepad, 26, gp_tag);

// ---------------------------------------------------------------- effects

static const FwPanelWidget fw_panel_delay_w[] = {
    KNOB(40, 66, FW_DLY_P_TIME),      KNOB(90, 66, FW_DLY_P_FEEDBACK),  KNOB(140, 66, FW_DLY_P_MIX),
    SKNOB(30, 132, FW_DLY_P_TONE),    SKNOB(75, 132, FW_DLY_P_WOW),     CHOICE(130, 132, FW_DLY_P_DIV),
    SWITCH(55, 196, FW_DLY_P_SYNC),   SWITCH(125, 196, FW_DLY_P_PING),
    IN(30, 268, FW_DLY_IN_L),         IN(70, 268, FW_DLY_IN_R),         IN(110, 268, FW_DLY_IN_CLOCK),
    IN(150, 268, FW_DLY_IN_TIME),
    OUT(60, 345, FW_DLY_OUT_L),       OUT(120, 345, FW_DLY_OUT_R),
};
LAYOUT(fw_panel_delay, 12, NULL);

static const FwPanelWidget fw_panel_chorus_w[] = {
    KNOB(34, 70, FW_CHO_P_RATE),  KNOB(86, 70, FW_CHO_P_DEPTH),
    KNOB(34, 150, FW_CHO_P_MIX),  SWITCH(86, 154, FW_CHO_P_MODE),
    IN(34, 262, FW_CHO_IN_L),     IN(86, 262, FW_CHO_IN_R),
    OUT(34, 345, FW_CHO_OUT_L),   OUT(86, 345, FW_CHO_OUT_R),
};
LAYOUT(fw_panel_chorus, 8, NULL);

static const FwPanelWidget fw_panel_reverb_w[] = {
    KNOB(40, 66, FW_RVB_P_DECAY),      KNOB(90, 66, FW_RVB_P_SIZE),        KNOB(140, 66, FW_RVB_P_MIX),
    SKNOB(40, 136, FW_RVB_P_DAMPING),  SKNOB(90, 136, FW_RVB_P_PREDELAY),  SWITCH(140, 140, FW_RVB_P_MODE),
    IN(60, 262, FW_RVB_IN_L),          IN(120, 262, FW_RVB_IN_R),
    OUT(60, 345, FW_RVB_OUT_L),        OUT(120, 345, FW_RVB_OUT_R),
};
LAYOUT(fw_panel_reverb, 12, NULL);

static const FwPanelWidget fw_panel_drive_w[] = {
    KNOB(34, 70, FW_DRV_P_DRIVE),   KNOB(86, 70, FW_DRV_P_TONE),
    CHOICE(34, 140, FW_DRV_P_CURVE), SKNOB(86, 140, FW_DRV_P_MIX),
    SKNOB(60, 200, FW_DRV_P_LEVEL),
    IN(34, 262, FW_DRV_IN_L),       IN(86, 262, FW_DRV_IN_R),
    OUT(34, 345, FW_DRV_OUT_L),     OUT(86, 345, FW_DRV_OUT_R),
};
LAYOUT(fw_panel_drive, 8, NULL);

// ---------------------------------------------------------------- poly (7a)

static const FwPanelWidget fw_panel_merge_w[] = {
    SKNOB(60, 58, FW_MERGE_P_CHANNELS), // (10 polish: its label clear of the jacks' labels)
    IN(18, 112, 0),  IN(46, 112, 1),  IN(74, 112, 2),  IN(102, 112, 3),
    IN(18, 156, 4),  IN(46, 156, 5),  IN(74, 156, 6),  IN(102, 156, 7),
    IN(18, 200, 8),  IN(46, 200, 9),  IN(74, 200, 10), IN(102, 200, 11),
    IN(18, 244, 12), IN(46, 244, 13), IN(74, 244, 14), IN(102, 244, 15),
    OUT(60, 340, FW_MERGE_OUT),
};
LAYOUT(fw_panel_merge, 8, NULL);

static float l_split(const FwModule* m) { return (float)fw_split_channels((const FwSplit*)m); }
static float l_psum(const FwModule* m) { return (float)fw_poly_sum_channels((const FwPolySum*)m); }

static const FwPanelWidget fw_panel_split_w[] = {
    IN(75, 72, FW_SPLIT_IN),
    LIGHT(130, 40, "CH", l_split, FW_LIGHT_COUNT, 0x9EE08A),
    OUT(24, 140, 0),  OUT(58, 140, 1),  OUT(92, 140, 2),  OUT(126, 140, 3),
    OUT(24, 192, 4),  OUT(58, 192, 5),  OUT(92, 192, 6),  OUT(126, 192, 7),
    OUT(24, 244, 8),  OUT(58, 244, 9),  OUT(92, 244, 10), OUT(126, 244, 11),
    OUT(24, 296, 12), OUT(58, 296, 13), OUT(92, 296, 14), OUT(126, 296, 15),
};
LAYOUT(fw_panel_split, 10, NULL);

static const FwPanelWidget fw_panel_poly_sum_w[] = {
    KNOB(34, 74, FW_PSUM_P_LEVEL),  KNOB(86, 74, FW_PSUM_P_SPREAD),
    LIGHT(100, 36, "CH", l_psum, FW_LIGHT_COUNT, 0x9EE08A),
    IN(34, 190, FW_PSUM_IN),        IN(86, 190, FW_PSUM_IN_PAN),
    OUT(60, 280, FW_PSUM_OUT_MONO),
    OUT(34, 345, FW_PSUM_OUT_L),    OUT(86, 345, FW_PSUM_OUT_R),
};
LAYOUT(fw_panel_poly_sum, 8, NULL);

// ---------------------------------------------------------------- output

static const FwPanelWidget fw_panel_output_w[] = {
    KNOB(60, 66, 0),
    {.kind = FW_W_METER, .x = 26, .y = 104, .w = 68, .h = 158, .index = -1},
    IN(34, 298, 0),  IN(86, 298, 1),  // l, r (r normalled to l)
    OUT(34, 352, 0), OUT(86, 352, 1),
};
LAYOUT(fw_panel_output, 8, NULL);
