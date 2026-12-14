#ifndef FW_PATCH_H
#define FW_PATCH_H
// The hard-wired patch (milestones 1-3):
//
//   KEYBOARD.pitch -> VCO.pitch, VCF.pitch (keytrack)
//   KEYBOARD.vel -> VCA.vel      KEYBOARD.mod (mod wheel) -> VCF.mod
//   VCO.saw/pulse/tri + NOISE.white -> MIXER -> VCF.in
//   KEYBOARD.gate/trig -> FILTER ENV, AMP ENV
//   FILTER ENV -> VCF.cv        AMP ENV -> VCA.cv
//   VCF.lp -> VCA -> MIX.synth
//   TEST CLOCK.trig/accent -> KICK.trig/accent (plus manual hits from the UI)
//   KICK -> MIX.kick
//   MIX -> OUTPUT (mono, normalled to both sides)
//
// All modules live inside this struct: no allocation anywhere.

#include "dsp/adsr.h"
#include "dsp/keyboard.h"
#include "dsp/kick.h"
#include "dsp/mixbus.h"
#include "dsp/mixer.h"
#include "dsp/noise.h"
#include "dsp/output.h"
#include "dsp/rack.h"
#include "dsp/tempclock.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "dsp/vco.h"

typedef struct {
    float sample_rate;
    FwKeyboard kb;
    FwVco vco;
    FwNoise noise;
    FwMixer mixer;
    FwAdsr fenv, aenv;
    FwVcf vcf;
    FwVca vca;
    FwTempClock clock;
    FwKick kick;
    FwMixBus bus;
    FwOutput out;
    FwRack rack;
} FwPatch;

void fw_patch_init(FwPatch* p, float sample_rate);

// Audio thread: render `frames` stereo frames, interleaved L R L R ...
void fw_patch_render(FwPatch* p, float* interleaved, int frames);

#endif
