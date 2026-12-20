// Test runner: every test is listed here and run in order.
// fernwire_tests [word]: only the tests whose name contains the word.

#include <stdio.h>
#include <string.h>

#include "test.h"

int g_checks = 0;
int g_failures = 0;

#define TESTS(X)                          \
    X(test_fast_math)                     \
    X(test_param_mapping)                 \
    X(test_param_smoothing)               \
    X(test_param_format)                  \
    X(test_ring)                          \
    X(test_module_interface)              \
    X(test_rack)                          \
    X(test_drift)                         \
    X(test_vco_pitch)                     \
    X(test_vco_levels_and_shapes)         \
    X(test_vco_antialiasing)              \
    X(test_vco_sync)                      \
    X(test_vco_linear_fm)                 \
    X(test_analog_null)                   \
    X(test_analog_reaches_engine)         \
    X(test_analog_by_ear)                 \
    X(test_analog_tolerances_from_patch)  \
    X(test_analog_vco_tuning_and_drift)   \
    X(test_vcf_drive)                     \
    X(test_vca_mixer_saturation)          \
    X(test_oversampler_factors)           \
    X(test_ladder_self_osc_tracking)      \
    X(test_ladder_response)               \
    X(test_ladder_stability)              \
    X(test_ladder_drive_aliasing)         \
    X(test_cpu_per_module)                \
    X(test_6a_robustness)                 \
    X(test_vco_extremes)                  \
    X(test_vco_drift)                     \
    X(test_vcf_response)                  \
    X(test_vcf_resonance)                 \
    X(test_vcf_cutoff_cv)                 \
    X(test_vcf_stability)                 \
    X(test_adsr_stages)                   \
    X(test_adsr_retrigger)                \
    X(test_adsr_smoothed_sustain)         \
    X(test_vca)                           \
    X(test_mixer)                         \
    X(test_noise)                         \
    X(test_keyboard_last_note_priority)   \
    X(test_keyboard_octave_trig_glide)    \
    X(test_soft_limit_curve)              \
    X(test_oversampler)                   \
    X(test_output_stage)                  \
    X(test_output_limiter_aliasing)       \
    X(test_kick_pitch_envelope)           \
    X(test_kick_amp_shape)                \
    X(test_kick_accent)                   \
    X(test_kick_no_dc)                    \
    X(test_kick_no_clicks)                \
    X(test_kick_drive_aliasing)           \
    X(test_kick_level_in_patch)           \
    X(test_kick_cpu)                      \
    X(test_kick_model_interface)          \
    X(test_kick_models_pitch_envelope)    \
    X(test_kick_models_levels_and_dc)     \
    X(test_kick_models_click_free_retrigger) \
    X(test_kick_models_differ_by_ear)     \
    X(test_kick_colour)                   \
    X(test_kick_width)                    \
    X(test_vco_gate_new_strike)           \
    X(test_delay_time)                    \
    X(test_delay_sync)                    \
    X(test_delay_feedback_bounded)        \
    X(test_delay_ping_pong)               \
    X(test_reverb_decay)                  \
    X(test_reverb_stereo_no_dc)           \
    X(test_drive_curves_and_dc)           \
    X(test_fx_aliasing)                   \
    X(test_chorus_no_dc_and_modes)        \
    X(test_cpu_6b)                        \
    X(test_clock)                     \
    X(test_mixbus)                        \
    X(test_midi_parser)                   \
    X(test_midi_inbox_placement)          \
    X(test_keyboard_midi_cvs)             \
    X(test_vca_velocity_vcf_mod)          \
    X(test_tempo_tracker)                 \
    X(test_clock_external)            \
    X(test_midi_router)                   \
    X(test_midi_learn_settings)           \
    X(test_engine_event_placement)        \
    X(test_midi_full_patch)               \
    X(test_midi_conn_fake_device)         \
    X(test_wav_writer)                    \
    X(test_recorder)                      \
    X(test_patch_integration)            \
    X(test_null_m3)                      \
    X(test_registry)                     \
    X(test_graph_order)                  \
    X(test_graph_feedback)               \
    X(test_graph_normalling)             \
    X(test_graph_crossfade)              \
    X(test_graph_live_edits_no_clicks)   \
    X(test_graph_two_phase_remove)       \
    X(test_midi_trig)                    \
    X(test_patch_default_file)           \
    X(test_patch_keys_and_drums)         \
    X(test_patch_sync_lead)               \
    X(test_patch_list)                    \
    X(test_patch_round_trip)             \
    X(test_patch_malformed)              \
    X(test_patch_load_while_playing)     \
    X(test_graph_live_threads)           \
    X(test_graph_cpu)                 \
    X(test_panel_layouts)             \
    X(test_theme_setting)             \
    X(test_theme_layout)              \
    X(test_rack_hit_zoom)             \
    X(test_rack_zoom_step)            \
    X(test_rack_scroll_bars)          \
    X(test_rack_jack_tooltip)         \
    X(test_pads_velocity_and_keys)    \
    X(test_pads_midi_map_and_learn)   \
    X(test_pads_note_repeat)          \
    X(test_pads_live_record)          \
    X(test_pads_record_without_clock) \
    X(test_pads_record_pass_undo)     \
    X(test_pads_labels)               \
    X(test_null_7a) \
    X(test_null_8) \
    X(test_null_9) \
    X(test_poly_channel_propagation) \
    X(test_poly_noise_lfo_channels) \
    X(test_poly_vco_voices) \
    X(test_poly_analog_per_voice) \
    X(test_poly_summing) \
    X(test_poly_split_merge) \
    X(test_poly_midi_cv_alloc) \
    X(test_poly_steal_no_click) \
    X(test_poly_unison) \
    X(test_poly_sustain_bend_mod) \
    X(test_poly_builtin_patches) \
    X(test_poly_engine_rules) \
    X(test_poly_engine_live_edit) \
    X(test_poly_16_voices_no_alloc) \
    X(test_poly_ladder_simd) \
    X(test_poly_simd_ops) \
    X(test_poly_vco_simd) \
    X(test_poly_simd_math) \
    X(test_poly_voice_skip) \
    X(test_poly_voice_skip_rules) \
    X(test_poly_cpu_table) \
    X(test_gamepad_edges) \
    X(test_gamepad_hot_plug) \
    X(test_gamepad_triggers_untouched) \
    X(test_gamepad_actions) \
    X(test_gamepad_stick_math) \
    X(test_gamepad_quantize) \
    X(test_gamepad_accent) \
    X(test_gamepad_module) \
    X(test_gamepad_events_placed_like_midi) \
    X(test_gamepad_routing) \
    X(test_gamepad_settings_line) \
    X(test_gamepad_poll_stats) \
    X(test_epiano_pitch)              \
    X(test_epiano_velocity)           \
    X(test_epiano_sustain)            \
    X(test_epiano_voice_stealing)     \
    X(test_epiano_no_dc)              \
    X(test_epiano_tremolo)            \
    X(test_epiano_cpu)                \
    X(test_instrument_switching)      \
    X(test_epiano_models_differ)      \
    X(test_epiano_model_character)    \
    X(test_epiano_model_reaches_engine) \
    X(test_epiano_pitch_bend)         \
    X(test_epiano_mod_wheel)          \
    X(test_bend_mod_switching)        \
    X(test_rack_layout_no_overlap)    \
    X(test_window_top_bar)            \
    X(test_window_bottom_strip)       \
    X(test_window_geometry)           \
    X(test_tuning_standard_exact)     \
    X(test_tuning_cents_accuracy)     \
    X(test_tuning_reference_pitch)    \
    X(test_tuning_scl_parse)          \
    X(test_tuning_kbm_parse)          \
    X(test_tuning_midi_cv)            \
    X(test_tuning_module_override)    \
    X(test_tuning_epiano_quantizer)   \
    X(test_tuning_ji_ratios)          \
    X(test_tuning_ji_smooth)          \
    X(test_free_pitch)                \
    X(test_pitch_readout)             \
    X(test_tuning_patch_file)         \
    X(test_free_time_offsets)         \
    X(test_free_time_drift_jitter)    \
    X(test_free_time_ghosts)          \
    X(test_free_time_poly_and_reset)  \
    X(test_free_time_early_clipped)   \
    X(test_free_time_reseed_and_patch) \
    X(test_seq_micro_timing)          \
    X(test_seq_micro_timing_patch)    \
    X(test_pads_free_record)          \
    X(test_rack_cable_drag)           \
    X(test_rack_undo_sequences)       \
    X(test_rack_undo_while_playing)   \
    X(test_rack_browser_search)       \
    X(test_rack_positions_fwp)        \
    X(test_rack_pad_note)                 \
    X(test_lfo_frequency_and_shapes)      \
    X(test_lfo_sync)                      \
    X(test_clock_div_ratios)              \
    X(test_sample_hold)                   \
    X(test_quantizer_builtin)             \
    X(test_quantizer_scale_files)         \
    X(test_seq_timing_vs_clock)           \
    X(test_seq_swing)                     \
    X(test_seq_ratchet_and_slide)         \
    X(test_seq_probability)               \
    X(test_seq_pattern_switch)            \
    X(test_seq_lengths_and_directions)    \
    X(test_seq_midi_clock)                \
    X(test_snare_levels_and_dc)           \
    X(test_hat_levels_and_choke)          \
    X(test_patch_default_beat)            \
    X(test_steps_grid_edit_undo)

#define DECLARE(name) void name(void);
TESTS(DECLARE)

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0); // a crash still shows which test it was in
    int failed_tests = 0, total = 0;
    const char* only = argc > 1 ? argv[1] : NULL;
#define RUN(name)                                                     \
    do {                                                              \
        if (only && !strstr(#name, only)) break;                      \
        int before = g_failures;                                      \
        printf("%s\n", #name);                                        \
        name();                                                       \
        ++total;                                                      \
        if (g_failures != before) ++failed_tests;                     \
    } while (0);
    TESTS(RUN)
    printf("\n%d tests, %d checks, %d failed checks, %d failed tests\n", total, g_checks, g_failures,
           failed_tests);
    if (g_failures) {
        printf("FAILED\n");
        return 1;
    }
    printf("ALL TESTS PASSED\n");
    return 0;
}
