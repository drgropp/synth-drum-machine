#include <math.h>

#include "dsp/keyboard.h"
#include "test.h"

#define SR 48000

static void run(FwKeyboard* k) { fw_module_process(&k->m, FW_BLOCK); }

static float pitch(FwKeyboard* k) { return k->m.out[FW_KB_OUT_PITCH][FW_BLOCK - 1]; }
static float gate(FwKeyboard* k) { return k->m.out[FW_KB_OUT_GATE][FW_BLOCK - 1]; }

static int trig_samples(FwKeyboard* k) {
    int c = 0;
    for (int i = 0; i < FW_BLOCK; ++i) c += k->m.out[FW_KB_OUT_TRIG][i] > 5.0f;
    return c;
}

void test_keyboard_last_note_priority(void) {
    FwKeyboard k;
    fw_keyboard_init(&k, NULL, (float)SR);
    run(&k);
    CHECK(gate(&k) == 0.0f);
    CHECK(fw_keyboard_sounding(&k) == -1);

    fw_keyboard_note_on(&k, 12); // C4
    run(&k);
    CHECK(gate(&k) == 10.0f);
    CHECK_NEAR(pitch(&k), 0.0, 1e-6);
    CHECK(fw_keyboard_sounding(&k) == 12);

    fw_keyboard_note_on(&k, 16); // E4, newest wins
    run(&k);
    CHECK_NEAR(pitch(&k), 4.0 / 12.0, 1e-6);

    fw_keyboard_note_on(&k, 19); // G4
    run(&k);
    CHECK_NEAR(pitch(&k), 7.0 / 12.0, 1e-6);

    fw_keyboard_note_off(&k, 16); // releasing an older key changes nothing
    run(&k);
    CHECK_NEAR(pitch(&k), 7.0 / 12.0, 1e-6);

    fw_keyboard_note_off(&k, 19); // newest released: back to the newest held (C4)
    run(&k);
    CHECK_NEAR(pitch(&k), 0.0, 1e-6);
    CHECK(gate(&k) == 10.0f);

    fw_keyboard_note_off(&k, 12);
    run(&k);
    CHECK(gate(&k) == 0.0f);
    CHECK_NEAR(pitch(&k), 0.0, 1e-6); // pitch holds after release (for the release tail)

    // Range: lowest key C3 = -1 V, highest C5 = +1 V.
    fw_keyboard_note_on(&k, 0);
    run(&k);
    CHECK_NEAR(pitch(&k), -1.0, 1e-6);
    fw_keyboard_note_on(&k, 24);
    run(&k);
    CHECK_NEAR(pitch(&k), 1.0, 1e-6);
    fw_keyboard_all_off(&k);
    run(&k);
    CHECK(gate(&k) == 0.0f);

    // Out-of-range notes are ignored.
    fw_keyboard_note_on(&k, 25);
    fw_keyboard_note_on(&k, -1);
    run(&k);
    CHECK(gate(&k) == 0.0f);
}

void test_keyboard_octave_trig_glide(void) {
    FwKeyboard k;
    fw_keyboard_init(&k, NULL, (float)SR);
    fw_param_set_value(&k.m.params[FW_KB_P_OCTAVE], -2.0f);
    fw_keyboard_note_on(&k, 21); // A4 shifted down 2 octaves -> A2 = -1.25 V
    run(&k);
    CHECK_NEAR(pitch(&k), 0.75 - 2.0, 1e-6);
    // 2 ms trigger at note start.
    CHECK(trig_samples(&k) == FW_BLOCK); // 96 samples > one block
    run(&k);
    CHECK(trig_samples(&k) == 96 - FW_BLOCK);
    run(&k);
    CHECK(trig_samples(&k) == 0);

    // RETRIG on: a legato note re-triggers. Off: it doesn't.
    fw_keyboard_note_on(&k, 23);
    run(&k);
    CHECK(trig_samples(&k) > 0);
    run(&k);
    run(&k);
    fw_param_set_value(&k.m.params[FW_KB_P_RETRIG], 0.0f);
    fw_keyboard_note_on(&k, 12);
    run(&k);
    CHECK(trig_samples(&k) == 0);
    CHECK(gate(&k) == 10.0f);
    fw_keyboard_all_off(&k);
    run(&k);

    // Glide: pitch moves smoothly to a new note.
    fw_param_set_value(&k.m.params[FW_KB_P_OCTAVE], 0.0f);
    fw_param_set_value(&k.m.params[FW_KB_P_GLIDE], 0.2f);
    fw_param_snap(&k.m.params[FW_KB_P_GLIDE]);
    fw_param_snap(&k.m.params[FW_KB_P_OCTAVE]);
    fw_keyboard_note_on(&k, 0); // first note: no glide from silence
    run(&k);
    CHECK_NEAR(pitch(&k), -1.0, 1e-6);
    fw_keyboard_note_on(&k, 24);
    run(&k);
    float p1 = pitch(&k);
    CHECK(p1 > -1.0f && p1 < 0.0f); // on its way
    for (int i = 0; i < SR / FW_BLOCK; ++i) run(&k);
    CHECK_NEAR(pitch(&k), 1.0, 1e-3); // arrived within a second
}
