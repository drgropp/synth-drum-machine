#include "dsp/drive.h"

#include <math.h>
#include <string.h>

#include "dsp/dsp_math.h"
#include "dsp/quality.h"
#include "dsp/shaper.h"

#define VOLTS_TO_UNIT 0.2f // +/-5 V <-> the curve's full level
#define DRIVE_DB 36.0f
#define TILT_HZ 800.0f
#define DC_HZ 10.0f

static const FwPortDesc k_in[FW_DRV_NUM_IN] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 1 + FW_DRV_IN_L}, // unpatched R copies L
};
static const FwPortDesc k_out[FW_DRV_NUM_OUT] = {
    {"l", FW_PORT_AUDIO, 0.0f, 0},
    {"r", FW_PORT_AUDIO, 0.0f, 0},
};
static const FwParamDesc k_params[FW_DRV_NUM_PARAMS] = {
    {"DRIVE", "%", 0.0f, 1.0f, 0.35f, FW_CURVE_LINEAR, 20.0f},
    {"CURVE", "|SOFT|HARD|FOLD|TUBE", 0.0f, 3.0f, 0.0f, FW_CURVE_STEP, 0.0f},
    {"TONE", "%", 0.0f, 1.0f, 0.5f, FW_CURVE_LINEAR, 20.0f},
    {"MIX", "%", 0.0f, 1.0f, 1.0f, FW_CURVE_LINEAR, 20.0f},
    {"LEVEL", "dB", 0.0f, 1.0f, 0.8f, FW_CURVE_SQUARE, 20.0f},
};

static void drive_reset(FwModule* m) {
    FwDrive* d = (FwDrive*)m;
    for (int c = 0; c < 2; ++c) {
        FwDriveChan* ch = &d->ch[c];
        fw_osn_init(&ch->os, fw_quality_os_factor(fw_quality()));
        ch->tone_lp = ch->dc_x1 = ch->dc_y1 = 0.0f;
        memset(ch->dry, 0, sizeof ch->dry);
    }
    d->dry_pos = 0;
}

static void drive_process(FwModule* m, int n) {
    FwDrive* d = (FwDrive*)m;
    const float sr = m->sample_rate;
    const int factor = d->force_1x ? 1 : fw_quality_os_factor(fw_quality());
    const FwShapeCurve curve = (FwShapeCurve)lroundf(fw_param_advance(&m->params[FW_DRV_P_CURVE], n));
    // The dry path waits as long as the oversampler (whole samples; the
    // half sample at 4x is below what MIX in between can comb).
    const int lag = factor > 1 ? (int)lroundf(fw_osn_latency(factor)) : 0;
    const float tilt_c = 1.0f - fw_expf(-FW_TWO_PI * TILT_HZ / sr);
    for (int c = 0; c < 2; ++c) {
        FwDriveChan* ch = &d->ch[c];
        if (factor > 1) fw_osn_set_factor(&ch->os, factor);
    }
    const float* in[2] = {m->in[FW_DRV_IN_L], m->in[FW_DRV_IN_R]};
    float* out[2] = {m->out[FW_DRV_OUT_L], m->out[FW_DRV_OUT_R]};
    for (int s = 0; s < n; ++s) {
        const float drive = fw_param_next(&m->params[FW_DRV_P_DRIVE]);
        const float tone = fw_param_next(&m->params[FW_DRV_P_TONE]);
        const float mix = fw_param_next(&m->params[FW_DRV_P_MIX]);
        const float level = fw_param_next(&m->params[FW_DRV_P_LEVEL]);
        const float gain = fw_exp2f(drive * (DRIVE_DB / 6.0206f)); // dB -> octaves of gain
        // Level: the curves top out at full scale (5 V), so a full-scale
        // input stays at about its level as DRIVE goes up (a gentle trim,
        // gain^-0.1, for the denser sound); quiet inputs come up (they are
        // being driven, after all). LEVEL sets the rest.
        const float makeup = fw_exp2f(-0.1f * drive * (DRIVE_DB / 6.0206f));
        const float gl = fw_minf(1.0f, 2.0f * (1.0f - tone)), gh = fw_minf(1.0f, 2.0f * tone);
        const int rd = (d->dry_pos - lag + FW_DRV_DRY_DELAY) & (FW_DRV_DRY_DELAY - 1);
        for (int c = 0; c < 2; ++c) {
            FwDriveChan* ch = &d->ch[c];
            const float x = in[c][s];
            ch->dry[d->dry_pos] = x;
            const float u = x * VOLTS_TO_UNIT * gain;
            float y;
            if (factor > 1) {
                float up[FW_OS_MAX_FACTOR];
                fw_osn_up(&ch->os, u, up);
                for (int j = 0; j < factor; ++j) up[j] = fw_shape(curve, up[j]);
                y = fw_osn_down(&ch->os, up);
            } else {
                y = fw_shape(curve, u);
            }
            y *= makeup * (1.0f / VOLTS_TO_UNIT);
            // DC blocker (TUBE's offset), then the tilt (flat at 50%: low + high = y).
            float h = y - ch->dc_x1 + d->dc_r * ch->dc_y1;
            if (fabsf(h) < 1e-20f) h = 0.0f;
            ch->dc_x1 = y;
            ch->dc_y1 = h;
            ch->tone_lp += tilt_c * (h - ch->tone_lp);
            const float wet = gl * ch->tone_lp + gh * (h - ch->tone_lp);
            out[c][s] = (ch->dry[rd] + mix * (wet - ch->dry[rd])) * level;
        }
        d->dry_pos = (d->dry_pos + 1) & (FW_DRV_DRY_DELAY - 1);
    }
}

const FwModuleClass fw_drive_class = {
    "DRIVE", FW_DRV_NUM_IN, FW_DRV_NUM_OUT, FW_DRV_NUM_PARAMS, k_in, k_out, k_params, drive_reset, drive_process,
    NULL, 0, NULL, 0, 0, NULL, 0, NULL,
};

void fw_drive_init(FwDrive* d, const char* label, float sample_rate) {
    d->force_1x = 0;
    d->dc_r = expf(-FW_TWO_PI * DC_HZ / sample_rate);
    (void)fw_osn_latency(2); // measured here, off the audio thread
    (void)fw_osn_latency(4);
    fw_module_init(&d->m, &fw_drive_class, label, sample_rate);
}
