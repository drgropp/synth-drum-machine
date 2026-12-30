#include "engine/registry.h"

#include <string.h>

#include "dsp/adsr.h"
#include "dsp/clock.h"
#include "dsp/clock_div.h"
#include "dsp/drum_seq.h"
#include "dsp/epiano.h"
#include "dsp/hat.h"
#include "dsp/kick.h"
#include "dsp/lfo.h"
#include "dsp/quantizer.h"
#include "dsp/free_pitch.h"
#include "dsp/free_time.h"
#include "dsp/pitch_readout.h"
#include "dsp/tuning_mod.h"
#include "dsp/sample_hold.h"
#include "dsp/snare.h"
#include "dsp/step_seq.h"
#include "dsp/mixbus.h"
#include "dsp/mixer.h"
#include "dsp/noise.h"
#include "dsp/output.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "dsp/ladder.h"
#include "dsp/chorus.h"
#include "dsp/crush.h"
#include "dsp/delay.h"
#include "dsp/drive.h"
#include "dsp/poly_utils.h"
#include "dsp/reverb.h"
#include "midi/midi_cv.h"
#include "midi/midi_trig.h"
#include "midi/pads.h"
#include "midi/gamepad.h"

static void i_midi_cv(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_midi_cv_init((FwMidiCv*)m, l, sr); }
static void i_midi_trig(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_midi_trig_init((FwMidiTrig*)m, l, sr); }
static void i_clock(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_clock_init((FwClock*)m, l, sr); }
static void i_vco(FwModule* m, const char* l, float sr, uint32_t s) { fw_vco_init((FwVco*)m, l, sr, s); }
static void i_noise(FwModule* m, const char* l, float sr, uint32_t s) { fw_noise_init((FwNoise*)m, l, sr, s); }
static void i_mixer(FwModule* m, const char* l, float sr, uint32_t s) {
    fw_mixer_init((FwMixer*)m, l, sr);
    fw_mixer_seed((FwMixer*)m, s);
}
static void i_adsr(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_adsr_init((FwAdsr*)m, l, sr); }
static void i_vcf(FwModule* m, const char* l, float sr, uint32_t s) {
    fw_vcf_init((FwVcf*)m, l, sr);
    fw_vcf_seed((FwVcf*)m, s);
}
static void i_ladder(FwModule* m, const char* l, float sr, uint32_t s) { fw_ladder_init((FwLadder*)m, l, sr, s); }
static void i_vca(FwModule* m, const char* l, float sr, uint32_t s) {
    fw_vca_init((FwVca*)m, l, sr);
    fw_vca_seed((FwVca*)m, s);
}
static void i_kick(FwModule* m, const char* l, float sr, uint32_t s) {
    fw_kick_init((FwKick*)m, l, sr, &fw_kick_model_classic, s);
}
static void i_delay(FwModule* m, const char* l, float sr, uint32_t s) { fw_delay_init((FwDelay*)m, l, sr, s); }
static void i_chorus(FwModule* m, const char* l, float sr, uint32_t s) { fw_chorus_init((FwChorus*)m, l, sr, s); }
static void i_reverb(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_reverb_init((FwReverb*)m, l, sr); }
static void i_drive(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_drive_init((FwDrive*)m, l, sr); }
static void i_crush(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_crush_init((FwCrush*)m, l, sr); }
static void i_gamepad(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_gamepad_init((FwGamepad*)m, l, sr); }
static void i_lfo(FwModule* m, const char* l, float sr, uint32_t s) { fw_lfo_init((FwLfo*)m, l, sr, s); }
static void i_cdiv(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_clock_div_init((FwClockDiv*)m, l, sr); }
static void i_sh(FwModule* m, const char* l, float sr, uint32_t s) { fw_sample_hold_init((FwSampleHold*)m, l, sr, s); }
static void i_quant(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_quantizer_init((FwQuantizer*)m, l, sr); }
static void i_tuning(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_tuning_mod_init((FwTuningMod*)m, l, sr); }
static void i_ftime(FwModule* m, const char* l, float sr, uint32_t s) { fw_free_time_init((FwFreeTime*)m, l, sr, s); }
static void i_fpitch(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_free_pitch_init((FwFreePitch*)m, l, sr); }
static void i_readout(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_pitch_readout_init((FwPitchReadout*)m, l, sr); }
static void i_sseq(FwModule* m, const char* l, float sr, uint32_t s) { fw_step_seq_init((FwStepSeq*)m, l, sr, s); }
static void i_dseq(FwModule* m, const char* l, float sr, uint32_t s) { fw_drum_seq_init((FwDrumSeq*)m, l, sr, s); }
static void i_snare(FwModule* m, const char* l, float sr, uint32_t s) { fw_snare_init((FwSnare*)m, l, sr, s); }
static void i_hat(FwModule* m, const char* l, float sr, uint32_t s) { fw_hat_init((FwHat*)m, l, sr, s); }
static void i_epiano(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_epiano_init((FwEpiano*)m, l, sr); }
static void i_pads(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_pads_init((FwPads*)m, l, sr); }
static void i_mix(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_mixbus_init((FwMixBus*)m, l, sr); }
static void i_merge(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_merge_init((FwMerge*)m, l, sr); }
static void i_split(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_split_init((FwSplit*)m, l, sr); }
static void i_psum(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_poly_sum_init((FwPolySum*)m, l, sr); }
static void i_output(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_output_init((FwOutput*)m, l, sr); }

// Knob sizes (milestone 10): the main control of a few modules is LARGE.
static const FwKnobPick k_knobs_vco[] = {{FW_VCO_P_COARSE, FW_KNOB_LARGE}, {-1, FW_KNOB_AUTO}};
static const FwKnobPick k_knobs_vcf[] = {{FW_VCF_P_CUTOFF, FW_KNOB_LARGE}, {-1, FW_KNOB_AUTO}};
static const FwKnobPick k_knobs_ladder[] = {{FW_LAD_P_CUTOFF, FW_KNOB_LARGE}, {-1, FW_KNOB_AUTO}};
static const FwKnobPick k_knobs_output[] = {{0, FW_KNOB_LARGE}, {-1, FW_KNOB_AUTO}}; // LEVEL

static const FwModuleType k_types[] = {
    {"MIDI-CV", &fw_midi_cv_class, sizeof(FwMidiCv), i_midi_cv, 0, FW_CAT_MIDI, 0x7FB8E0, "MIDI-CV",
     "MIDI notes on a channel -> pitch, gate, retrigger, velocity, bend, mod wheel; up to 16 voices, unison", &fw_panel_midi_cv, FW_FAM_AUTO, NULL},
    {"MIDI-TRIG", &fw_midi_trig_class, sizeof(FwMidiTrig), i_midi_trig, 0, FW_CAT_MIDI, 0x7FB8E0, "MIDI-TRIG",
     "One MIDI note -> trigger + accent", &fw_panel_midi_trig, FW_FAM_AUTO, NULL},
    {"CLOCK", &fw_clock_class, sizeof(FwClock), i_clock, 0, FW_CAT_MOD, 0xE0B05A, "CLOCK",
     "Internal BPM or MIDI clock -> clock, reset, run, accent", &fw_panel_clock, FW_FAM_AUTO, NULL},
    {"CLOCK DIV", &fw_clock_div_class, sizeof(FwClockDiv), i_cdiv, 0, FW_CAT_MOD, 0xE0B05A, "DIV",
     "Clock divider and multiplier: /2 /3 /4 /8 /16, x2 x4", &fw_panel_clock_div, FW_FAM_AUTO, NULL},
    {"LFO", &fw_lfo_class, sizeof(FwLfo), i_lfo, 0x1F0u, FW_CAT_MOD, 0xE0B05A, "LFO",
     "Low-frequency oscillator, free or synced to the clock", &fw_panel_lfo, FW_FAM_AUTO, NULL},
    {"S&H", &fw_sample_hold_class, sizeof(FwSampleHold), i_sh, 0x5A4u, FW_CAT_MOD, 0xE0B05A, "S&H",
     "Sample and hold (noise when nothing is patched in)", &fw_panel_sample_hold, FW_FAM_AUTO, NULL},
    {"QUANTIZER", &fw_quantizer_class, sizeof(FwQuantizer), i_quant, 0, FW_CAT_MOD, 0xE0B05A, "QUANT",
     "Snaps pitch CV to a scale (built-in or a .scl file), or to the notes of the tuning", &fw_panel_quantizer, FW_FAM_UTILITY, NULL},
    {"TUNING", &fw_tuning_class, sizeof(FwTuningMod), i_tuning, 0, FW_CAT_MOD, 0xB79CE0, "TUNING",
     "A tuning of its own (Scala .scl + .kbm, concert A, root, adaptive just intonation) for what it is patched into",
     &fw_panel_tuning, FW_FAM_UTILITY, NULL},
    {"FREE PITCH", &fw_free_pitch_class, sizeof(FwFreePitch), i_fpitch, 0, FW_CAT_SOURCE, 0xB79CE0, "FREE",
     "Continuous pitch, no notes: knobs, CV, mod wheel and stick inputs, glide with curve, SNAP to the tuning 0-100%",
     &fw_panel_free_pitch, FW_FAM_AUTO, NULL},
    {"FREE TIME", &fw_free_time_class, sizeof(FwFreeTime), i_ftime, 0xF7Eu, FW_CAT_SEQ, 0x6FB7C8, "FEEL",
     "Moves triggers off the grid: 8 lanes of nudge, drift and jitter, feel, velocity and ghost notes, seeded (EARLY CLIPPED: raise LOOKAHEAD)",
     &fw_panel_free_time, FW_FAM_AUTO, NULL},
    {"PITCH READOUT", &fw_pitch_readout_class, sizeof(FwPitchReadout), i_readout, 0, FW_CAT_MOD, 0xB79CE0, "TUNER",
     "A tuner for pitch CVs: note name and cents, frequency, the degree in the tuning", &fw_panel_pitch_readout, FW_FAM_UTILITY, NULL},
    {"STEP SEQ", &fw_step_seq_class, sizeof(FwStepSeq), i_sseq, 0x5E0u, FW_CAT_SEQ, 0x6FB7C8, "SEQ",
     "16-step melody sequencer: pitch, gate, accent, slide, ratchet, probability", &fw_panel_step_seq, FW_FAM_AUTO, NULL},
    {"DRUM SEQ", &fw_drum_seq_class, sizeof(FwDrumSeq), i_dseq, 0xD5Eu, FW_CAT_SEQ, 0x6FB7C8, "DRUMS",
     "6-track drum sequencer with accents, swing and patterns", &fw_panel_drum_seq, FW_FAM_DRUM, NULL},
    {"VCO", &fw_vco_class, sizeof(FwVco), i_vco, 0xF3A11u, FW_CAT_SOURCE, 0xE07A5F, "VCO",
     "Oscillator: saw, pulse, triangle, sine", &fw_panel_vco, FW_FAM_AUTO, k_knobs_vco},
    {"NOISE", &fw_noise_class, sizeof(FwNoise), i_noise, 0x5EEDu, FW_CAT_SOURCE, 0xE07A5F, "NOISE", "White and pink noise", &fw_panel_noise, FW_FAM_AUTO, NULL},
    {"MIXER", &fw_mixer_class, sizeof(FwMixer), i_mixer, 0x313Cu, FW_CAT_SHAPE, 0x81B29A, "MIXER", "Four-input mixer", &fw_panel_mixer, FW_FAM_AUTO, NULL},
    {"ADSR", &fw_adsr_class, sizeof(FwAdsr), i_adsr, 0, FW_CAT_MOD, 0xE0B05A, "ENV", "Envelope generator", &fw_panel_adsr, FW_FAM_AUTO, NULL},
    {"VCF", &fw_vcf_class, sizeof(FwVcf), i_vcf, 0xF117u, FW_CAT_SHAPE, 0x81B29A, "VCF",
     "Resonant state-variable filter: low, band and high pass, with drive", &fw_panel_vcf, FW_FAM_FILTER, k_knobs_vcf},
    {"LADDER", &fw_ladder_class, sizeof(FwLadder), i_ladder, 0x1ADDu, FW_CAT_SHAPE, 0x81B29A, "LADDER",
     "4-pole transistor-ladder-style lowpass: drive, self-oscillation you can play, bass compensation", &fw_panel_ladder, FW_FAM_FILTER, k_knobs_ladder},
    {"VCA", &fw_vca_class, sizeof(FwVca), i_vca, 0x7CAu, FW_CAT_SHAPE, 0x81B29A, "VCA", "Amplifier with velocity", &fw_panel_vca, FW_FAM_AUTO, NULL},
    {"KICK", &fw_kick_class, sizeof(FwKick), i_kick, 0xB00Du, FW_CAT_DRUM, 0xD65A8C, "KICK",
     "Kick drum, five models: CLASSIC, ANALOG BOOM, PUNCH CLICK, FM, RUMBLE; colour, stereo width", &fw_panel_kick, FW_FAM_AUTO, NULL},
    {"SNARE", &fw_snare_class, sizeof(FwSnare), i_snare, 0x5A7Eu, FW_CAT_DRUM, 0xD65A8C, "SNARE", "Snare drum", &fw_panel_snare, FW_FAM_AUTO, NULL},
    {"HAT", &fw_hat_class, sizeof(FwHat), i_hat, 0x4A7u, FW_CAT_DRUM, 0xD65A8C, "HAT", "Closed and open hi-hat with choke",
     &fw_panel_hat, FW_FAM_AUTO, NULL},
    {"GAMEPAD", &fw_gamepad_class, sizeof(FwGamepad), i_gamepad, 0, FW_CAT_INSTRUMENT, 0x7FB8E0, "GAMEPAD",
     "Game controller (PS4-style): 8 buttons as trig + accent, sticks and L2 / R2 as CV, transport, PADS record, plays PADS",
     &fw_panel_gamepad, FW_FAM_AUTO, NULL},
    {"PADS", &fw_pads_class, sizeof(FwPads), i_pads, 0, FW_CAT_DRUM, 0xE39B4F, "PADS",
     "16 finger drum pads: mouse, numpad and MIDI, note repeat, live record into DRUM SEQ", &fw_panel_pads, FW_FAM_AUTO, NULL},
    {"EPIANO", &fw_epiano_class, sizeof(FwEpiano), i_epiano, 0, FW_CAT_INSTRUMENT, 0xC9A26B, "EPIANO",
     "Electric piano, physically modeled: REED (struck reed, electrostatic) or TINE (tine + tone bar), 12 voices",
     &fw_panel_epiano, FW_FAM_AUTO, NULL},
    {"DELAY", &fw_delay_class, sizeof(FwDelay), i_delay, 0xDE1Au, FW_CAT_FX, 0x7FA7C9, "DELAY",
     "Tape-style stereo delay: clock sync, saturated feedback, tone, wow and flutter, ping-pong", &fw_panel_delay, FW_FAM_AUTO, NULL},
    {"CHORUS", &fw_chorus_class, sizeof(FwChorus), i_chorus, 0xC405u, FW_CAT_FX, 0x7FA7C9, "CHORUS",
     "Bucket-brigade-style stereo chorus, two modes", &fw_panel_chorus, FW_FAM_AUTO, NULL},
    {"REVERB", &fw_reverb_class, sizeof(FwReverb), i_reverb, 0, FW_CAT_FX, 0x7FA7C9, "REVERB",
     "Algorithmic stereo reverb: plate or hall, size, decay, damping, pre-delay", &fw_panel_reverb, FW_FAM_AUTO, NULL},
    {"DRIVE", &fw_drive_class, sizeof(FwDrive), i_drive, 0, FW_CAT_FX, 0x7FA7C9, "DRIVE",
     "Stereo saturation / distortion: soft, hard, fold, tube; tone", &fw_panel_drive, FW_FAM_AUTO, NULL},
    {"CRUSH", &fw_crush_class, sizeof(FwCrush), i_crush, 0, FW_CAT_FX, 0x7FA7C9, "CRUSH",
     "Stereo bitcrusher: bit depth, sample rate, mix", &fw_panel_crush, FW_FAM_AUTO, NULL},
    {"MERGE", &fw_merge_class, sizeof(FwMerge), i_merge, 0, FW_CAT_POLY, 0xA48FD6, "MERGE",
     "Up to 16 mono cables -> one poly cable", &fw_panel_merge, FW_FAM_AUTO, NULL},
    {"SPLIT", &fw_split_class, sizeof(FwSplit), i_split, 0, FW_CAT_POLY, 0xA48FD6, "SPLIT",
     "One poly cable -> up to 16 mono outputs", &fw_panel_split, FW_FAM_AUTO, NULL},
    {"POLY SUM", &fw_poly_sum_class, sizeof(FwPolySum), i_psum, 0, FW_CAT_POLY, 0xA48FD6, "PSUM",
     "Poly cable -> mono and stereo, voices spread across the field", &fw_panel_poly_sum, FW_FAM_AUTO, NULL},
    {"MIX", &fw_mixbus_class, sizeof(FwMixBus), i_mix, 0, FW_CAT_OUT, 0xB8B8C8, "MIX", "Synth + kick mix bus", &fw_panel_mix, FW_FAM_AUTO, NULL},
    {"OUTPUT", &fw_output_class, sizeof(FwOutput), i_output, 0, FW_CAT_OUT, 0xB8B8C8, "OUTPUT",
     "To the speakers and the recorder", &fw_panel_output, FW_FAM_AUTO, k_knobs_output},
};

FwFamily fw_family_of(const FwModuleType* t) {
    if (t->family != FW_FAM_AUTO) return t->family;
    switch (t->category) {
    case FW_CAT_SOURCE: return FW_FAM_OSC;
    case FW_CAT_MOD: return FW_FAM_ENV;
    case FW_CAT_DRUM: return FW_FAM_DRUM;
    case FW_CAT_INSTRUMENT: return FW_FAM_INSTRUMENT;
    case FW_CAT_FX: return FW_FAM_FX;
    default: return FW_FAM_UTILITY; // MIDI, SHAPE (amps, mixers), SEQ, POLY, OUT
    }
}

int fw_registry_count(void) { return (int)(sizeof k_types / sizeof k_types[0]); }

const FwModuleType* fw_registry_at(int i) { return i >= 0 && i < fw_registry_count() ? &k_types[i] : NULL; }

int fw_instrument_count(void) {
    int n = 0;
    for (int i = 0; i < fw_registry_count(); ++i) n += k_types[i].cls->instrument != NULL;
    return n;
}

const FwModuleType* fw_instrument_at(int i) {
    for (int k = 0; k < fw_registry_count(); ++k)
        if (k_types[k].cls->instrument && i-- == 0) return &k_types[k];
    return NULL;
}

int fw_instrument_index(const FwModuleClass* cls) {
    for (int i = 0, k = 0; k < fw_registry_count(); ++k) {
        if (!k_types[k].cls->instrument) continue;
        if (k_types[k].cls == cls) return i;
        ++i;
    }
    return -1;
}

const FwModuleType* fw_instrument_find(const char* name) {
    for (int k = 0; name && k < fw_registry_count(); ++k)
        if (k_types[k].cls->instrument && strcmp(k_types[k].cls->instrument, name) == 0) return &k_types[k];
    return NULL;
}

const FwModuleType* fw_registry_find(const char* name) {
    for (int i = 0; name && i < fw_registry_count(); ++i)
        if (strcmp(k_types[i].name, name) == 0) return &k_types[i];
    return NULL;
}

FwModule* fw_module_create(const FwModuleType* t, const char* label, float sample_rate, uint32_t seed) {
    FwModule* m = fw_alloc((size_t)t->size);
    if (m) t->init(m, label, sample_rate, seed);
    return m;
}

void fw_module_destroy(FwModule* m) { fw_free(m); }
