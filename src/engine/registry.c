#include "engine/registry.h"

#include <string.h>

#include "dsp/adsr.h"
#include "dsp/clock.h"
#include "dsp/kick.h"
#include "dsp/mixbus.h"
#include "dsp/mixer.h"
#include "dsp/noise.h"
#include "dsp/output.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"
#include "engine/alloc.h"
#include "midi/midi_cv.h"
#include "midi/midi_trig.h"

static void i_midi_cv(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_midi_cv_init((FwMidiCv*)m, l, sr); }
static void i_midi_trig(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_midi_trig_init((FwMidiTrig*)m, l, sr); }
static void i_clock(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_clock_init((FwClock*)m, l, sr); }
static void i_vco(FwModule* m, const char* l, float sr, uint32_t s) { fw_vco_init((FwVco*)m, l, sr, s); }
static void i_noise(FwModule* m, const char* l, float sr, uint32_t s) { fw_noise_init((FwNoise*)m, l, sr, s); }
static void i_mixer(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_mixer_init((FwMixer*)m, l, sr); }
static void i_adsr(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_adsr_init((FwAdsr*)m, l, sr); }
static void i_vcf(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_vcf_init((FwVcf*)m, l, sr); }
static void i_vca(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_vca_init((FwVca*)m, l, sr); }
static void i_kick(FwModule* m, const char* l, float sr, uint32_t s) {
    fw_kick_init((FwKick*)m, l, sr, &fw_kick_model_classic, s);
}
static void i_mix(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_mixbus_init((FwMixBus*)m, l, sr); }
static void i_output(FwModule* m, const char* l, float sr, uint32_t s) { (void)s; fw_output_init((FwOutput*)m, l, sr); }

static const FwModuleType k_types[] = {
    {"MIDI-CV", &fw_midi_cv_class, sizeof(FwMidiCv), i_midi_cv, 0, FW_CAT_MIDI, 0x7FB8E0, "MIDI-CV",
     "MIDI notes on a channel -> pitch, gate, retrigger, velocity, bend, mod wheel", &fw_panel_midi_cv},
    {"MIDI-TRIG", &fw_midi_trig_class, sizeof(FwMidiTrig), i_midi_trig, 0, FW_CAT_MIDI, 0x7FB8E0, "MIDI-TRIG",
     "One MIDI note -> trigger + accent", &fw_panel_midi_trig},
    {"CLOCK", &fw_clock_class, sizeof(FwClock), i_clock, 0, FW_CAT_MOD, 0xE0B05A, "CLOCK",
     "Internal BPM or MIDI clock -> clock, reset, run, accent", &fw_panel_clock},
    {"VCO", &fw_vco_class, sizeof(FwVco), i_vco, 0xF3A11u, FW_CAT_SOURCE, 0xE07A5F, "VCO",
     "Oscillator: saw, pulse, triangle, sine", &fw_panel_vco},
    {"NOISE", &fw_noise_class, sizeof(FwNoise), i_noise, 0x5EEDu, FW_CAT_SOURCE, 0xE07A5F, "NOISE", "White and pink noise", &fw_panel_noise},
    {"MIXER", &fw_mixer_class, sizeof(FwMixer), i_mixer, 0, FW_CAT_SHAPE, 0x81B29A, "MIXER", "Four-input mixer", &fw_panel_mixer},
    {"ADSR", &fw_adsr_class, sizeof(FwAdsr), i_adsr, 0, FW_CAT_MOD, 0xE0B05A, "ENV", "Envelope generator", &fw_panel_adsr},
    {"VCF", &fw_vcf_class, sizeof(FwVcf), i_vcf, 0, FW_CAT_SHAPE, 0x81B29A, "VCF", "Resonant state-variable filter: low, band and high pass", &fw_panel_vcf},
    {"VCA", &fw_vca_class, sizeof(FwVca), i_vca, 0, FW_CAT_SHAPE, 0x81B29A, "VCA", "Amplifier with velocity", &fw_panel_vca},
    {"KICK", &fw_kick_class, sizeof(FwKick), i_kick, 0xB00Du, FW_CAT_DRUM, 0xD65A8C, "KICK", "Kick drum", &fw_panel_kick},
    {"MIX", &fw_mixbus_class, sizeof(FwMixBus), i_mix, 0, FW_CAT_OUT, 0xB8B8C8, "MIX", "Synth + kick mix bus", &fw_panel_mix},
    {"OUTPUT", &fw_output_class, sizeof(FwOutput), i_output, 0, FW_CAT_OUT, 0xB8B8C8, "OUTPUT",
     "To the speakers and the recorder", &fw_panel_output},
};

int fw_registry_count(void) { return (int)(sizeof k_types / sizeof k_types[0]); }

const FwModuleType* fw_registry_at(int i) { return i >= 0 && i < fw_registry_count() ? &k_types[i] : NULL; }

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
