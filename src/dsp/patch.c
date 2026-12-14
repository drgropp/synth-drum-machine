#include "dsp/patch.h"

static void set(FwModule* m, int param, float value) {
    fw_param_set_value(&m->params[param], value);
    fw_param_snap(&m->params[param]);
}

void fw_patch_init(FwPatch* p, float sample_rate) {
    p->sample_rate = sample_rate;
    fw_keyboard_init(&p->kb, "KEYBOARD", sample_rate);
    fw_vco_init(&p->vco, "VCO", sample_rate, 0xF3A11u);
    fw_noise_init(&p->noise, "NOISE", sample_rate, 0x5EEDu);
    fw_mixer_init(&p->mixer, "MIXER", sample_rate);
    fw_adsr_init(&p->fenv, "FILTER ENV", sample_rate);
    fw_adsr_init(&p->aenv, "AMP ENV", sample_rate);
    fw_vcf_init(&p->vcf, "VCF", sample_rate);
    fw_vca_init(&p->vca, "VCA", sample_rate);
    fw_tempclock_init(&p->clock, "TEST CLOCK", sample_rate);
    fw_kick_init(&p->kick, "KICK", sample_rate, &fw_kick_model_classic, 0xB00Du);
    fw_mixbus_init(&p->bus, "MIX", sample_rate);
    fw_output_init(&p->out, "OUTPUT", sample_rate);

    // Processing order follows the signal flow (no one-block delays).
    fw_rack_init(&p->rack);
    fw_rack_add(&p->rack, &p->kb.m);
    fw_rack_add(&p->rack, &p->vco.m);
    fw_rack_add(&p->rack, &p->noise.m);
    fw_rack_add(&p->rack, &p->mixer.m);
    fw_rack_add(&p->rack, &p->fenv.m);
    fw_rack_add(&p->rack, &p->aenv.m);
    fw_rack_add(&p->rack, &p->vcf.m);
    fw_rack_add(&p->rack, &p->vca.m);
    fw_rack_add(&p->rack, &p->clock.m);
    fw_rack_add(&p->rack, &p->kick.m);
    fw_rack_add(&p->rack, &p->bus.m);
    fw_rack_add(&p->rack, &p->out.m);

    fw_connect(&p->kb.m, FW_KB_OUT_PITCH, &p->vco.m, FW_VCO_IN_PITCH);
    fw_connect(&p->kb.m, FW_KB_OUT_PITCH, &p->vcf.m, FW_VCF_IN_PITCH);
    fw_connect(&p->kb.m, FW_KB_OUT_VEL, &p->vca.m, FW_VCA_IN_VEL);
    fw_connect(&p->kb.m, FW_KB_OUT_MOD, &p->vcf.m, FW_VCF_IN_MOD);
    fw_connect(&p->vco.m, FW_VCO_OUT_SAW, &p->mixer.m, FW_MIX_IN_1);
    fw_connect(&p->vco.m, FW_VCO_OUT_PULSE, &p->mixer.m, FW_MIX_IN_2);
    fw_connect(&p->vco.m, FW_VCO_OUT_TRI, &p->mixer.m, FW_MIX_IN_3);
    fw_connect(&p->noise.m, FW_NOISE_OUT_WHITE, &p->mixer.m, FW_MIX_IN_4);
    fw_connect(&p->mixer.m, FW_MIX_OUT, &p->vcf.m, FW_VCF_IN_AUDIO);
    fw_connect(&p->kb.m, FW_KB_OUT_GATE, &p->fenv.m, FW_ADSR_IN_GATE);
    fw_connect(&p->kb.m, FW_KB_OUT_TRIG, &p->fenv.m, FW_ADSR_IN_TRIG);
    fw_connect(&p->kb.m, FW_KB_OUT_GATE, &p->aenv.m, FW_ADSR_IN_GATE);
    fw_connect(&p->kb.m, FW_KB_OUT_TRIG, &p->aenv.m, FW_ADSR_IN_TRIG);
    fw_connect(&p->fenv.m, FW_ADSR_OUT_ENV, &p->vcf.m, FW_VCF_IN_CV);
    fw_connect(&p->vcf.m, FW_VCF_OUT_LP, &p->vca.m, FW_VCA_IN_AUDIO);
    fw_connect(&p->aenv.m, FW_ADSR_OUT_ENV, &p->vca.m, FW_VCA_IN_CV);
    fw_connect(&p->vca.m, FW_VCA_OUT_AUDIO, &p->bus.m, FW_BUS_IN_SYNTH);
    fw_connect(&p->clock.m, FW_CLOCK_OUT_TRIG, &p->kick.m, FW_KICK_IN_TRIG);
    fw_connect(&p->clock.m, FW_CLOCK_OUT_ACCENT, &p->kick.m, FW_KICK_IN_ACCENT);
    fw_connect(&p->kick.m, FW_KICK_OUT, &p->bus.m, FW_BUS_IN_KICK);
    fw_connect(&p->bus.m, FW_BUS_OUT, &p->out.m, FW_OUT_IN_L);

    // A playable starting sound: plucky saw bass/lead.
    set(&p->mixer.m, FW_MIX_P_L1, 0.8f);
    set(&p->vcf.m, FW_VCF_P_CUTOFF, 400.0f);
    set(&p->vcf.m, FW_VCF_P_RES, 0.35f);
    set(&p->vcf.m, FW_VCF_P_CV_AMT, 0.45f);
    set(&p->vcf.m, FW_VCF_P_KEYTRACK, 0.5f);
    set(&p->fenv.m, FW_ADSR_P_ATTACK, 0.002f);
    set(&p->fenv.m, FW_ADSR_P_DECAY, 0.35f);
    set(&p->fenv.m, FW_ADSR_P_SUSTAIN, 0.15f);
    set(&p->fenv.m, FW_ADSR_P_RELEASE, 0.35f);
    set(&p->aenv.m, FW_ADSR_P_ATTACK, 0.003f);
    set(&p->aenv.m, FW_ADSR_P_DECAY, 0.5f);
    set(&p->aenv.m, FW_ADSR_P_SUSTAIN, 0.7f);
    set(&p->aenv.m, FW_ADSR_P_RELEASE, 0.3f);
}

void fw_patch_render(FwPatch* p, float* interleaved, int frames) {
    while (frames > 0) {
        const int n = frames < FW_BLOCK ? frames : FW_BLOCK;
        fw_rack_process(&p->rack, n);
        const float* l = p->out.m.out[FW_OUT_OUT_L];
        const float* r = p->out.m.out[FW_OUT_OUT_R];
        for (int s = 0; s < n; ++s) {
            interleaved[2 * s] = l[s];
            interleaved[2 * s + 1] = r[s];
        }
        interleaved += 2 * n;
        frames -= n;
    }
}
