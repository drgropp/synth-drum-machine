#ifndef FW_NULL_SCENARIO_H
#define FW_NULL_SCENARIO_H
// The fixed MIDI scenario of the patch-engine null test. Shared, unchanged,
// by tools/make_null_ref_m3.c (which rendered tests/data/null_ref_m3.f32
// with the milestone-3 hard-wired patch, commit 5e88ca3) and by the test
// that renders it through the milestone-4a patch graph.
//
// Needs, before inclusion: FwEngine, fw_engine_send_at(), FW_MIDI_SRC_DEVICE
// and the fw_midi_* constructors.

#define NULL_SR 48000
#define NULL_FRAMES 480                 // per audio callback
#define NULL_TOTAL (NULL_SR * 5 / 4)   // 1.25 s

static void null_scenario(FwEngine* e) {
    const int d = FW_MIDI_SRC_DEVICE;
    fw_engine_send_at(e, d, 0.010, fw_midi_note_on(1, 57, 100));
    fw_engine_send_at(e, d, 0.030, fw_midi_note_on(2, 70, 100)); // other channel: ignored
    fw_engine_send_at(e, d, 0.050, fw_midi_cc(1, 1, 90));        // mod wheel
    fw_engine_send_at(e, d, 0.120, fw_midi_bend(1, 0.5f));
    fw_engine_send_at(e, d, 0.200, fw_midi_note_on(1, 64, 60));
    fw_engine_send_at(e, d, 0.300, fw_midi_note_off(1, 57));
    fw_engine_send_at(e, d, 0.320, fw_midi_note_on(10, 36, 110)); // kick note
    fw_engine_send_at(e, d, 0.330, fw_midi_note_on(10, 36, 0));
    fw_engine_send_at(e, d, 0.400, fw_midi_system(0xFA));         // Start
    // MIDI clock at 120 BPM (1000 samples a tick) with +/-1 ms of jitter.
    unsigned rng = 2024u;
    for (int i = 0; i < 40; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const double jitter = ((double)(rng >> 8) / 8388608.0 - 1.0) * 0.001;
        fw_engine_send_at(e, d, 0.410 + i * (1000.0 / NULL_SR) + jitter, fw_midi_system(0xF8));
    }
    fw_engine_send_at(e, d, 0.700, fw_midi_note_off(1, 64));
    fw_engine_send_at(e, d, 0.800, fw_midi_note_on(1, 50, 127));
    fw_engine_send_at(e, d, 0.950, fw_midi_note_on(1, 36, 80));   // note 36 on the synth channel
    fw_engine_send_at(e, d, 1.000, fw_midi_bend(1, 0.0f));
    fw_engine_send_at(e, d, 1.000, fw_midi_cc(1, 1, 0));
    fw_engine_send_at(e, d, 1.100, fw_midi_note_off(1, 36));
}

#endif
