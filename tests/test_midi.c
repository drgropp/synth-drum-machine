// Milestone 3: MIDI parser, event placement, keyboard/VCA/VCF MIDI CVs,
// tempo tracking, external clock, router, MIDI learn + settings file, and a
// fake MIDI device driving the full patch.

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/clock.h"
#include "dsp/kick.h"
#include "dsp/output.h"
#include "dsp/tempo_tracker.h"
#include "dsp/vca.h"
#include "dsp/vcf.h"
#include "midi/midi_cv.h"
#include "midi/midi_trig.h"
#include "tu_engine.h"
#include "io/midi_settings.h"
#include "midi/midi_demo.h"
#include "midi/midi_parser.h"
#include "dsp/quality.h"
#include "test.h"
#include "test_util.h"

#define SR 48000

// Uniform in [-1, 1), deterministic.
static uint32_t g_rng = 12345u;
static double urand(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return (double)(g_rng >> 8) / 8388608.0 - 1.0;
}

static int parse_all(FwMidiParser* p, const uint8_t* bytes, int n, FwMidiMsg* out, int max) {
    int c = 0;
    for (int i = 0; i < n; ++i) {
        FwMidiMsg m;
        if (fw_midi_parse_byte(p, bytes[i], &m) && c < max) out[c++] = m;
    }
    return c;
}

static int same(FwMidiMsg a, FwMidiMsg b) {
    return a.status == b.status && a.d1 == b.d1 && a.d2 == b.d2 && a.len == b.len;
}

// ------------------------------------------------------------------ parser

void test_midi_parser(void) {
    FwMidiParser p;
    FwMidiMsg m[16];
    fw_midi_parser_reset(&p);

    // Note on / off, and note on with velocity 0 decodes as note off.
    const uint8_t a[] = {0x90, 60, 100, 0x80, 60, 64, 0x91, 62, 0};
    CHECK(parse_all(&p, a, sizeof a, m, 16) == 3);
    FwMidiEvent e = fw_midi_decode(m[0]);
    CHECK(e.type == FW_MIDI_EV_NOTE_ON && e.channel == 1 && e.a == 60 && e.b == 100);
    CHECK(fw_midi_decode(m[1]).type == FW_MIDI_EV_NOTE_OFF);
    e = fw_midi_decode(m[2]);
    CHECK(e.type == FW_MIDI_EV_NOTE_OFF && e.channel == 2 && e.a == 62);

    // Running status: one status byte, three notes (the last is vel-0 off).
    fw_midi_parser_reset(&p);
    const uint8_t rs[] = {0x9A, 36, 127, 38, 90, 36, 0};
    CHECK(parse_all(&p, rs, sizeof rs, m, 16) == 3);
    CHECK(same(m[1], fw_midi_note_on(11, 38, 90)));
    CHECK(fw_midi_decode(m[2]).type == FW_MIDI_EV_NOTE_OFF);

    // Realtime bytes inside a message: emitted at once, the message completes.
    fw_midi_parser_reset(&p);
    const uint8_t rt[] = {0x90, 64, 0xF8, 80, 0xFA, 65, 0xFE, 81, 0xFB, 0xFC};
    CHECK(parse_all(&p, rt, sizeof rt, m, 16) == 6);
    CHECK(fw_midi_decode(m[0]).type == FW_MIDI_EV_CLOCK);
    CHECK(same(m[1], fw_midi_note_on(1, 64, 80)));
    CHECK(fw_midi_decode(m[2]).type == FW_MIDI_EV_START);
    CHECK(same(m[3], fw_midi_note_on(1, 65, 81))); // running status across 0xFA / 0xFE
    CHECK(fw_midi_decode(m[4]).type == FW_MIDI_EV_CONTINUE);
    CHECK(fw_midi_decode(m[5]).type == FW_MIDI_EV_STOP);

    // CC, program change (one data byte) with running status, pitch bend.
    fw_midi_parser_reset(&p);
    const uint8_t cc[] = {0xB0, 1, 64, 74, 127, 0xC3, 5, 6, 0xE0, 0x00, 0x40, 0x00, 0x00, 0x7F, 0x7F};
    CHECK(parse_all(&p, cc, sizeof cc, m, 16) == 7);
    e = fw_midi_decode(m[0]);
    CHECK(e.type == FW_MIDI_EV_CC && e.a == 1 && e.b == 64);
    e = fw_midi_decode(m[1]);
    CHECK(e.type == FW_MIDI_EV_CC && e.a == 74 && e.b == 127);
    CHECK(m[2].status == 0xC3 && m[2].d1 == 5 && m[2].len == 2);
    CHECK(m[3].status == 0xC3 && m[3].d1 == 6);
    CHECK_NEAR(fw_midi_decode(m[4]).bend, 0.0, 1e-9);
    CHECK_NEAR(fw_midi_decode(m[5]).bend, -1.0, 1e-9);
    CHECK_NEAR(fw_midi_decode(m[6]).bend, 1.0, 1e-9);
    // The bend constructor round-trips.
    CHECK_NEAR(fw_midi_decode(fw_midi_bend(1, 0.5f)).bend, 0.5, 1e-3);
    CHECK_NEAR(fw_midi_decode(fw_midi_bend(1, -1.0f)).bend, -1.0, 1e-9);

    // Sysex is skipped whole (data bytes that look like notes included);
    // a clock inside it still comes through. Running status is cancelled.
    fw_midi_parser_reset(&p);
    const uint8_t sx[] = {0x90, 60, 100, 0xF0, 0x7D, 0x10, 60, 100, 0xF8, 0x20, 0xF7, 61, 100, 0x90, 62, 100};
    CHECK(parse_all(&p, sx, sizeof sx, m, 16) == 3);
    CHECK(same(m[0], fw_midi_note_on(1, 60, 100)));
    CHECK(fw_midi_decode(m[1]).type == FW_MIDI_EV_CLOCK);
    CHECK(same(m[2], fw_midi_note_on(1, 62, 100))); // "61 100" after F7 had no status: dropped
    // A sysex cut short by a new status byte.
    const uint8_t sx2[] = {0xF0, 0x01, 0x02, 0x92, 70, 90};
    CHECK(parse_all(&p, sx2, sizeof sx2, m, 16) == 1);
    CHECK(same(m[0], fw_midi_note_on(3, 70, 90)));

    // Stray data with no status, and system common cancelling running status.
    fw_midi_parser_reset(&p);
    const uint8_t st[] = {10, 20, 0x90, 60, 1, 0xF3, 4, 60, 100};
    CHECK(parse_all(&p, st, sizeof st, m, 16) == 2); // note, song select; then nothing
    CHECK(same(m[0], fw_midi_note_on(1, 60, 1)));
    CHECK(m[1].status == 0xF3 && fw_midi_decode(m[1]).type == FW_MIDI_EV_OTHER);

    // Windows packed short messages, including packed running status.
    fw_midi_parser_reset(&p);
    CHECK(fw_midi_parse_packed(&p, 0x00643C90u, m) == 1);
    CHECK(same(m[0], fw_midi_note_on(1, 60, 100)));
    CHECK(fw_midi_parse_packed(&p, 0x0000403Eu, m) == 1); // data only: running status
    CHECK(same(m[0], fw_midi_note_on(1, 62, 64)));
    CHECK(fw_midi_parse_packed(&p, 0x000000F8u, m) == 1);
    CHECK(fw_midi_decode(m[0]).type == FW_MIDI_EV_CLOCK);
    CHECK(fw_midi_parse_packed(&p, 0x000005C0u, m) == 1); // 2-byte message, no stray third byte
    CHECK(m[0].status == 0xC0 && m[0].d1 == 5);
    CHECK(fw_midi_parse_packed(&p, 0x000000F0u, m) == 0); // sysex never as a short message

    // Monitor text and note names.
    char buf[64];
    fw_midi_describe(fw_midi_note_on(10, 36, 127), buf, sizeof buf);
    CHECK(strcmp(buf, "ch10 Note On C2 127") == 0);
    fw_midi_describe(fw_midi_cc(1, 74, 5), buf, sizeof buf);
    CHECK(strcmp(buf, "ch1 CC74 = 5") == 0);
    fw_midi_note_name(61, buf, sizeof buf);
    CHECK(strcmp(buf, "C#4") == 0);
}

// ------------------------------------------------------------------ placement

void test_midi_inbox_placement(void) {
    static FwMidiInbox in;
    FwMidiPlaced out[64];
    const int frames = 480;
    const double P = frames / (double)SR;
    fw_midi_inbox_init(&in, SR);

    // No clock: everything at offset 0, in order.
    fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, 1.0, fw_midi_note_on(1, 60, 1));
    fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, 2.0, fw_midi_note_on(1, 61, 1));
    CHECK(fw_midi_inbox_collect(&in, -1.0, frames, out, 64) == 2);
    CHECK(out[0].offset == 0 && out[1].offset == 0 && out[1].msg.d1 == 61);

    // With a clock: the block at `now` covers [now - P, now).
    fw_midi_inbox_init(&in, SR);
    const double now0 = 10.0;
    const double t_a = now0 - P + 100.25 / SR, t_b = now0 - P + 379.9 / SR, t_late = now0 - 5 * P;
    const double t_next = now0 + 12.5 / SR; // belongs to the next block
    fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, t_late, fw_midi_cc(1, 1, 1));
    fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, t_b, fw_midi_cc(1, 1, 2));
    fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, t_next, fw_midi_cc(1, 1, 3));
    fw_midi_inbox_push(&in, FW_MIDI_SRC_UI, t_a, fw_midi_cc(1, 1, 4));
    fw_midi_inbox_push(&in, FW_MIDI_SRC_UI, t_b, fw_midi_cc(1, 1, 5));
    int n = fw_midi_inbox_collect(&in, now0, frames, out, 64);
    CHECK(n == 4);
    CHECK(out[0].offset == 0 && out[0].msg.d2 == 1);   // late: as soon as possible
    CHECK(out[1].offset == 100 && out[1].msg.d2 == 4); // UI event, sorted in
    CHECK(out[2].offset == 379 && out[2].msg.d2 == 2 && out[2].source == FW_MIDI_SRC_DEVICE);
    CHECK(out[3].offset == 379 && out[3].msg.d2 == 5); // tie: device first, then UI
    n = fw_midi_inbox_collect(&in, now0 + P, frames, out, 64);
    CHECK(n == 1 && out[0].offset == 12 && out[0].msg.d2 == 3); // waited for its block

    // Callback jitter (+/-1 ms) barely moves events: every event is placed
    // once, in order, within a fraction of the jitter of its ideal sample.
    fw_midi_inbox_init(&in, SR);
    const int blocks = 400;
    double t = 0.003;
    int pushed = 0, placed = 0, ordered = 1;
    double worst = 0.0;
    long last_abs = -1;
    for (int k = 0; k < blocks; ++k) {
        // Events for this period (pushed before the callback that renders them).
        while (t < (k + 1) * P && pushed < 4000) {
            fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, t, fw_midi_cc(1, 2, pushed & 127));
            ++pushed;
            t += 0.0007 + 0.003 * (0.5 + 0.5 * urand());
        }
        const double now = (k + 1) * P + 0.001 * urand();
        n = fw_midi_inbox_collect(&in, now, frames, out, 64);
        for (int i = 0; i < n; ++i) {
            const long abs_pos = (long)k * frames + out[i].offset;
            if (abs_pos < last_abs) ordered = 0;
            last_abs = abs_pos;
            ++placed;
        }
    }
    // Re-run to measure the error against the ideal positions.
    fw_midi_inbox_init(&in, SR);
    g_rng = 777u;
    t = 0.003;
    double times[4096];
    int nt = 0, idx = 0;
    for (int k = 0; k < blocks; ++k) {
        while (t < (k + 1) * P && nt < 4096) {
            times[nt] = t;
            fw_midi_inbox_push(&in, FW_MIDI_SRC_DEVICE, t, fw_midi_cc(1, 2, 0));
            ++nt;
            t += 0.0007 + 0.003 * (0.5 + 0.5 * urand());
        }
        const double now = (k + 1) * P + 0.001 * urand();
        n = fw_midi_inbox_collect(&in, now, frames, out, 64);
        for (int i = 0; i < n; ++i, ++idx) {
            const double ideal = times[idx] * SR; // sample, with a perfectly steady callback
            const double err = fabs((double)k * frames + out[i].offset - ideal);
            if (k > 40 && err > worst) worst = err; // after the block clock settled
        }
    }
    printf("    event placement with +/-1 ms callback jitter: worst %.1f samples (%.2f ms)\n", worst,
           worst * 1000.0 / SR);
    CHECK(placed == pushed);
    CHECK(ordered);
    CHECK(idx == nt);
    CHECK(worst < 0.4 * 48.0); // less than 40% of the raw callback jitter

    // A full ring refuses politely.
    fw_midi_inbox_init(&in, SR);
    int refused = 0;
    for (int i = 0; i < FW_MIDI_RING_CAP + 5; ++i) refused += fw_midi_inbox_push(&in, 1, 0.0, fw_midi_cc(1, 1, 1)) != 0;
    CHECK(refused == 5);
}

// ------------------------------------------------------------------ keyboard / VCA / VCF

void test_keyboard_midi_cvs(void) {
    FwMidiCv k;
    fw_midi_cv_init(&k, NULL, (float)SR);
    fw_midi_cv_note_on(&k, 69, 0.5f); // A4, half velocity
    fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(k.m.out[FW_MCV_OUT_PITCH][0], 0.75, 1e-6);
    CHECK_NEAR(k.m.out[FW_MCV_OUT_VEL][0], 5.0, 1e-6);
    CHECK(fw_midi_cv_sounding(&k) == 69);

    // Bend: +/-2 semitones by default, glides (no step), range knob scales it.
    fw_midi_cv_bend(&k, 1.0f);
    fw_module_process(&k.m, FW_BLOCK);
    CHECK(k.m.out[FW_MCV_OUT_PITCH][0] < 0.75f + 0.02f); // smoothed: no jump on the first sample
    for (int i = 0; i < 40; ++i) fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(k.m.out[FW_MCV_OUT_PITCH][FW_BLOCK - 1], 0.75 + 2.0 / 12.0, 1e-4);
    fw_midi_cv_bend(&k, -1.0f);
    for (int i = 0; i < 40; ++i) fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(k.m.out[FW_MCV_OUT_PITCH][FW_BLOCK - 1], 0.75 - 2.0 / 12.0, 1e-4);
    fw_param_set_value(&k.m.params[FW_MCV_P_BEND], 12.0f);
    for (int i = 0; i < 4; ++i) fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(k.m.out[FW_MCV_OUT_PITCH][FW_BLOCK - 1], 0.75 - 1.0, 1e-4);
    fw_midi_cv_bend(&k, 0.0f);

    // Mod wheel: 0..10 V, smoothed.
    fw_midi_cv_mod(&k, 1.0f);
    fw_module_process(&k.m, FW_BLOCK);
    CHECK(k.m.out[FW_MCV_OUT_MOD][0] < 0.1f && k.m.out[FW_MCV_OUT_MOD][0] > 0.0f);
    for (int i = 0; i < 100; ++i) fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(k.m.out[FW_MCV_OUT_MOD][FW_BLOCK - 1], 10.0, 1e-3);

    // More held notes than slots: the oldest drop, the newest still sounds.
    for (int n = 30; n < 30 + FW_MCV_MAX_HELD + 4; ++n) fw_midi_cv_note_on(&k, n, 1.0f);
    CHECK(k.n_held == FW_MCV_MAX_HELD);
    CHECK(fw_midi_cv_sounding(&k) == 30 + FW_MCV_MAX_HELD + 3);
}

void test_vca_velocity_vcf_mod(void) {
    CHECK_NEAR(fw_vca_velocity(0.2f, 0.0f), 1.0, 1e-7);
    CHECK_NEAR(fw_vca_velocity(0.5f, 1.0f), 0.25, 1e-7);
    CHECK_NEAR(fw_vca_velocity(1.0f, 0.7f), 1.0, 1e-7);
    CHECK_NEAR(fw_vca_velocity(0.0f, 0.5f), 0.5, 1e-7);

    FwVca v;
    fw_vca_init(&v, NULL, SR);
    fw_param_set_value(&v.m.params[FW_VCA_P_ANALOG], 0.0f);
    fw_param_snap(&v.m.params[FW_VCA_P_ANALOG]);
    TestSrc in, cv, vel;
    tsrc_fill(&in, 1.0f);
    tsrc_fill(&cv, 10.0f);
    tsrc_fill(&vel, 5.0f);
    v.m.in[FW_VCA_IN_AUDIO] = in.buf;
    v.m.in[FW_VCA_IN_CV] = cv.buf;
    fw_module_process(&v.m, FW_BLOCK);
    CHECK_NEAR(v.m.out[0][FW_BLOCK - 1], 1.0, 1e-5); // vel unpatched: full level
    v.m.in[FW_VCA_IN_VEL] = vel.buf;
    fw_param_set_value(&v.m.params[FW_VCA_P_VEL_AMT], 1.0f);
    fw_param_snap(&v.m.params[FW_VCA_P_VEL_AMT]);
    fw_module_process(&v.m, FW_BLOCK);
    CHECK(v.m.out[0][0] > 0.9f); // velocity change is smoothed, not a step
    for (int i = 0; i < 50; ++i) fw_module_process(&v.m, FW_BLOCK);
    CHECK_NEAR(v.m.out[0][FW_BLOCK - 1], 0.25, 1e-4);

    // VCF mod input: full mod wheel (10 V) at MOD AMT 0.3 opens the filter
    // 3 octaves: a 2 kHz tone through a 400 Hz low-pass gets much louder.
    FwVcf f;
    fw_vcf_init(&f, NULL, SR);
    fw_param_set_value(&f.m.params[FW_VCF_P_CUTOFF], 400.0f);
    fw_param_snap(&f.m.params[FW_VCF_P_CUTOFF]);
    const double closed = tu_sine_gain(&f.m, FW_VCF_IN_AUDIO, FW_VCF_OUT_LP, 2000.0, 1.0f);
    TestSrc mod;
    tsrc_fill(&mod, 10.0f);
    f.m.in[FW_VCF_IN_MOD] = mod.buf;
    const double open = tu_sine_gain(&f.m, FW_VCF_IN_AUDIO, FW_VCF_OUT_LP, 2000.0, 1.0f);
    printf("    mod wheel opens VCF: 2 kHz gain %.3f -> %.3f\n", closed, open);
    CHECK(open > 8.0 * closed);
}

// ------------------------------------------------------------------ tempo

static double bpm_of(const FwTempoTracker* t) { return 60.0 * SR / (fw_tempo_period(t) * 24.0); }

void test_tempo_tracker(void) {
    FwTempoTracker t;
    fw_tempo_reset(&t);
    CHECK(fw_tempo_period(&t) == 0.0);
    g_rng = 99u;
    // 120 BPM with +/-2 ms of jitter on every tick.
    const double per120 = SR * 60.0 / (120.0 * 24.0);
    double worst_single = 0.0, prev = 0.0;
    for (int i = 0; i < 96; ++i) {
        const double tt = 1000.0 + i * per120 + 96.0 * urand();
        if (i > 0) {
            const double inst = 60.0 * SR / ((tt - prev) * 24.0);
            if (fabs(inst - 120.0) > worst_single) worst_single = fabs(inst - 120.0);
        }
        prev = tt;
        fw_tempo_tick(&t, tt);
    }
    printf("    MIDI clock with +/-2 ms jitter: tracked %.3f BPM (single-interval error up to %.0f BPM)\n",
           bpm_of(&t), worst_single);
    CHECK_NEAR(bpm_of(&t), 120.0, 0.1);

    // Tempo change to 140: settled within two beats.
    const double per140 = SR * 60.0 / (140.0 * 24.0);
    double base = prev;
    for (int i = 1; i <= 48; ++i) fw_tempo_tick(&t, base + i * per140 + 96.0 * urand());
    CHECK_NEAR(bpm_of(&t), 140.0, 0.2);

    // Dropout (clock stopped for 3 s), then 100 BPM: the old ticks are gone.
    base += 48 * per140 + 3.0 * SR;
    const double per100 = SR * 60.0 / (100.0 * 24.0);
    for (int i = 0; i < 12; ++i) fw_tempo_tick(&t, base + i * per100 + 48.0 * urand());
    CHECK_NEAR(bpm_of(&t), 100.0, 1.5);
}

// Drive a test clock with ticks at given samples; collect trigger onsets.
typedef struct {
    FwClock* c;
    long pos;
    long onsets[64];
    float accents[64];
    int n_on;
    int was_high;
} ClockRun;

static void clock_until(ClockRun* r, long until) {
    while (r->pos < until) {
        const int n = (int)(until - r->pos < FW_BLOCK ? until - r->pos : FW_BLOCK);
        fw_module_process(&r->c->m, n);
        for (int s = 0; s < n; ++s) {
            const int high = r->c->m.out[FW_CLOCK_OUT_CLOCK][s] > 5.0f;
            if (high && !r->was_high && r->n_on < 64) {
                r->onsets[r->n_on] = r->pos + s;
                r->accents[r->n_on++] = r->c->m.out[FW_CLOCK_OUT_ACCENT][s];
            }
            r->was_high = high;
        }
        r->pos += n;
    }
}

void test_clock_external(void) {
    static FwClock c;
    fw_clock_init(&c, NULL, SR);
    ClockRun r = {&c, 0, {0}, {0}, 0, 0};
    g_rng = 4242u;
    const long per = SR * 60 / (120 * 24); // 1000 samples per tick at 120 BPM
    const long t0 = 5000;

    clock_until(&r, 2000);
    fw_clock_ext_start(&c);
    CHECK(fw_clock_ext_state(&c) == FW_CLOCK_EXT_STOPPED); // armed: waits for the first tick
    for (int i = 0; i < 24 * 8; ++i) {
        const long tt = t0 + i * per + (long)(96.0 * urand()); // +/-2 ms jitter
        clock_until(&r, tt);
        fw_clock_ext_tick(&c);
    }
    clock_until(&r, t0 + 24 * 8 * per - 10);
    CHECK(fw_clock_ext_state(&c) == FW_CLOCK_EXT_RUNNING);
    CHECK_NEAR(fw_clock_ext_bpm(&c), 120.0, 0.2);
    CHECK(r.n_on == 8);
    CHECK(r.onsets[0] >= t0 - 96 && r.onsets[0] <= t0 + 96); // downbeat on the first tick
    CHECK(r.accents[0] == FW_CLOCK_ACCENT_DOWNBEAT && r.accents[1] == FW_CLOCK_ACCENT_BEAT);
    CHECK(r.accents[4] == FW_CLOCK_ACCENT_DOWNBEAT);
    double worst = 0.0;
    for (int i = 3; i < r.n_on; ++i) {
        const double d = fabs((double)(r.onsets[i] - r.onsets[i - 1]) - 24.0 * per);
        if (d > worst) worst = d;
    }
    printf("    external clock beats: worst interval error %.2f ms (tick jitter +/-2 ms)\n", worst * 1000.0 / SR);
    CHECK(worst < 0.5 * 96.0); // smoother than the ticks

    // Stop: no more beats while ticks continue. Continue: beats again.
    fw_clock_ext_stop(&c);
    long base = t0 + 24 * 8 * per;
    for (int i = 0; i < 48; ++i) {
        clock_until(&r, base + i * per);
        fw_clock_ext_tick(&c);
    }
    CHECK(r.n_on == 8);
    CHECK(fw_clock_ext_state(&c) == FW_CLOCK_EXT_STOPPED);
    fw_clock_ext_continue(&c);
    base += 48 * per;
    for (int i = 0; i < 48; ++i) {
        clock_until(&r, base + i * per);
        fw_clock_ext_tick(&c);
    }
    CHECK(r.n_on == 10);

    // The clock disappears. A beat due within 3 ticks of the last one still
    // plays; then silence; after 0.5 s back to internal (RUN on -> downbeat).
    const long last_tick = base + 47 * per;
    fw_param_set_value(&c.m.params[FW_CLOCK_P_RUN], 1.0f);
    clock_until(&r, r.pos + SR * 6 / 10);
    CHECK(fw_clock_ext_state(&c) == FW_CLOCK_EXT_OFF);
    CHECK(r.n_on == 12);
    CHECK(r.onsets[10] < last_tick + 3 * per);
    CHECK(r.onsets[11] >= last_tick + SR / 2 && r.onsets[11] < last_tick + SR / 2 + 2 * FW_BLOCK);
}

// ------------------------------------------------------------------ router, learn, settings

static FwEngine g_mengine;

void test_midi_router(void) {
    FwEngine* e = &g_mengine;
    tu_engine_classic(e, SR);
    FwMidiCv* kb = (FwMidiCv*)tu_mod(e, "KEYBOARD");
    FwKick* kick = (FwKick*)tu_mod(e, "KICK");
    FwClock* clock = (FwClock*)tu_mod(e, "CLOCK");
    FwModule* trig = tu_mod(e, "KICK NOTE");
    FwMidiRouter* r = &e->router;
    float st[2 * FW_BLOCK];

    // MIDI-CV on channel 1: other channels ignored; omni (0) takes any.
    tu_route(e, fw_midi_note_on(2, 60, 100));
    CHECK(fw_midi_cv_sounding(kb) == -1);
    tu_route(e, fw_midi_note_on(1, 60, 100));
    CHECK(fw_midi_cv_sounding(kb) == 60);
    CHECK_NEAR(kb->vel, 100.0 / 127.0, 1e-6);
    tu_route(e, fw_midi_note_on(1, 60, 0)); // vel 0 = off
    CHECK(fw_midi_cv_sounding(kb) == -1);
    tu_set(&kb->m, "CHANNEL", 0.0f);
    tu_route(e, fw_midi_note_on(7, 62, 100));
    CHECK(fw_midi_cv_sounding(kb) == 62);
    tu_route(e, fw_midi_cc(7, 123, 0)); // all notes off
    CHECK(fw_midi_cv_sounding(kb) == -1);

    // MIDI-TRIG claims note 36 on channel 10: the kick hits, and the omni
    // MIDI-CV never hears it.
    const unsigned h0 = fw_kick_hits(kick);
    tu_route(e, fw_midi_note_on(10, 36, 127));
    fw_engine_render(e, st, FW_BLOCK);
    CHECK(fw_kick_hits(kick) == h0 + 1);
    CHECK(fw_midi_cv_sounding(kb) == -1);
    tu_route(e, fw_midi_note_on(10, 36, 0)); // its note off: nothing
    tu_route(e, fw_midi_note_on(10, 38, 127)); // other note: the omni synth plays it
    CHECK(fw_midi_cv_sounding(kb) == 38);
    tu_route(e, fw_midi_note_off(10, 38));
    tu_set(&kb->m, "CHANNEL", 1.0f);
    tu_route(e, fw_midi_note_on(1, 36, 127)); // note 36 on ch 1: synth
    fw_engine_render(e, st, FW_BLOCK);
    CHECK(fw_kick_hits(kick) == h0 + 1);
    CHECK(fw_midi_cv_sounding(kb) == 36);
    tu_route(e, fw_midi_note_off(1, 36));
    tu_set(trig, "NOTE", 38.0f);
    tu_route(e, fw_midi_note_on(10, 38, 127));
    fw_engine_render(e, st, FW_BLOCK);
    CHECK(fw_kick_hits(kick) == h0 + 2);
    // Velocity -> accent output (0..10 V) while the trigger is high.
    tu_route(e, fw_midi_note_on(10, 38, 64));
    fw_engine_render(e, st, FW_BLOCK);
    CHECK_NEAR(trig->out[FW_MTRIG_OUT_ACCENT][0], 64.0 / 127.0 * 10.0, 1e-5);
    CHECK(trig->out[FW_MTRIG_OUT_TRIG][0] > 5.0f);

    // Pitch bend and mod wheel reach the MIDI-CV.
    tu_route(e, fw_midi_bend(1, 0.5f));
    CHECK_NEAR(kb->bend, 0.5, 1e-3);
    tu_route(e, fw_midi_cc(1, 1, 127));
    CHECK_NEAR(kb->mod, 1.0, 1e-6);
    tu_route(e, fw_midi_cc(2, 1, 0)); // other channel: not this module's wheel
    CHECK_NEAR(kb->mod, 1.0, 1e-6);
    for (int i = 0; i < 20; ++i) fw_engine_render(e, st, FW_BLOCK);
    CHECK_NEAR(kb->m.out[FW_MCV_OUT_BEND][0], 2.5, 1e-3); // bend output: +/-5 V

    // CLOCK: MIDI SYNC off ignores MIDI clock; on follows it.
    tu_set(&clock->m, "MIDI SYNC", 0.0f);
    tu_route(e, fw_midi_system(0xFA));
    tu_route(e, fw_midi_system(0xF8));
    CHECK(fw_clock_ext_state(clock) == FW_CLOCK_EXT_OFF);
    tu_set(&clock->m, "MIDI SYNC", 1.0f);
    tu_route(e, fw_midi_system(0xFA));
    tu_route(e, fw_midi_system(0xF8));
    CHECK(fw_clock_ext_state(clock) == FW_CLOCK_EXT_RUNNING);
    tu_route(e, fw_midi_system(0xFC));
    CHECK(fw_clock_ext_state(clock) == FW_CLOCK_EXT_STOPPED);
    // Switching MIDI SYNC off hands the clock back on the next render.
    tu_set(&clock->m, "MIDI SYNC", 0.0f);
    fw_engine_render(e, st, FW_BLOCK);
    CHECK(fw_clock_ext_state(clock) == FW_CLOCK_EXT_OFF);

    // The monitor saw the messages, but not the clock ticks.
    FwMidiMonitorItem it;
    int n = 0, ticks = 0;
    while (fw_midi_monitor_read(r, &it)) {
        ++n;
        ticks += it.msg.status == 0xF8;
    }
    CHECK(n > 10 && ticks == 0);
}

void test_midi_learn_settings(void) {
    FwEngine* e = &g_mengine;
    tu_engine_classic(e, SR);
    FwMidiRouter* r = &e->router;
    FwMidiCv* kb = (FwMidiCv*)tu_mod(e, "KEYBOARD");
    FwModule* vcf = tu_mod(e, "VCF");
    const int vcf_id = tu_id(e, "VCF"), kick_id = tu_id(e, "KICK");
    FwParam* cutoff = &vcf->params[FW_VCF_P_CUTOFF];
    FwLearnTarget t;

    // Learn: arm CUTOFF, move CC 74 on channel 3: captured and applied.
    const unsigned v0 = fw_learn_version(&r->learn);
    fw_learn_arm(&r->learn, vcf_id, FW_VCF_P_CUTOFF);
    CHECK(fw_learn_armed(&r->learn, &t) && t.id == vcf_id && t.param == FW_VCF_P_CUTOFF);
    tu_route(e, fw_midi_cc(3, 74, 127));
    int ch = 0, cc = 0;
    CHECK(fw_learn_get(&r->learn, vcf_id, FW_VCF_P_CUTOFF, &ch, &cc) && ch == 3 && cc == 74);
    CHECK(!fw_learn_armed(&r->learn, NULL));
    CHECK(fw_learn_version(&r->learn) != v0);
    CHECK_NEAR(fw_param_get_norm(cutoff), 1.0, 1e-6);
    tu_route(e, fw_midi_cc(3, 74, 0));
    CHECK_NEAR(fw_param_get_norm(cutoff), 0.0, 1e-6);
    tu_route(e, fw_midi_cc(4, 74, 100)); // other channel: not this mapping
    CHECK_NEAR(fw_param_get_norm(cutoff), 0.0, 1e-6);

    // One controller, two knobs.
    fw_learn_arm(&r->learn, vcf_id, FW_VCF_P_RES);
    tu_route(e, fw_midi_cc(3, 74, 64));
    CHECK_NEAR(fw_param_get_norm(cutoff), 64.0 / 127.0, 1e-6);
    CHECK_NEAR(fw_param_get_norm(&vcf->params[FW_VCF_P_RES]), 64.0 / 127.0, 1e-6);

    // A knob that learned the mod wheel takes it over from MIDI-CV.
    fw_learn_arm(&r->learn, kick_id, FW_KICK_P_LEVEL);
    tu_route(e, fw_midi_cc(1, 1, 30)); // captured: does not move the wheel CV
    CHECK(kb->mod == 0.0f);
    tu_route(e, fw_midi_cc(1, 1, 90));
    CHECK(kb->mod == 0.0f);
    CHECK_NEAR(fw_param_get_norm(&tu_mod(e, "KICK")->params[FW_KICK_P_LEVEL]), 90.0 / 127.0, 1e-6);

    // Clear (right-click again): the knob no longer follows.
    fw_learn_clear(&r->learn, vcf_id, FW_VCF_P_RES);
    tu_route(e, fw_midi_cc(3, 74, 10));
    CHECK_NEAR(fw_param_get_norm(&vcf->params[FW_VCF_P_RES]), 64.0 / 127.0, 1e-6);

    // Keyed by module id: mappings follow the module wherever it moves, and
    // go away with it. Removing the KICK drops its mapping, not the VCF's.
    fw_graph_remove(&e->graph, kick_id);
    CHECK(!fw_learn_get(&r->learn, kick_id, FW_KICK_P_LEVEL, NULL, NULL));
    CHECK(fw_learn_get(&r->learn, vcf_id, FW_VCF_P_CUTOFF, NULL, NULL));
    // A table full of mappings refuses more, without breaking.
    fw_learn_clear_all(&r->learn);
    int ok = 0;
    for (int i = 0; i < FW_LEARN_MAX + 3; ++i) ok += fw_learn_set(&r->learn, 1000 + i, 0, 1, i & 127) == 0;
    CHECK(ok == FW_LEARN_MAX);
    CHECK(fw_learn_set(&r->learn, 5, 0, 17, 1) == -1 && fw_learn_set(&r->learn, 5, 0, 1, 128) == -1);

    // Settings file: the device and the quality (milestone 3 lines are ignored).
    CHECK(fw_midi_settings_save("build/test_midi_settings.txt", "My Keys 2", "ECO") == 0);
    char dev[128] = "x", qual[16] = "x";
    CHECK(fw_midi_settings_load("build/test_midi_settings.txt", dev, sizeof dev, qual, sizeof qual) == 0);
    CHECK(strcmp(dev, "My Keys 2") == 0 && strcmp(qual, "ECO") == 0);
    FwQuality q = FW_QUALITY_HIGH;
    CHECK(fw_quality_parse(qual, &q) == 0 && q == FW_QUALITY_ECO);
    CHECK(fw_quality_parse("high", &q) == 0 && q == FW_QUALITY_HIGH && fw_quality_parse("ultra", &q) == -1);
    CHECK(fw_midi_settings_save("build/test_midi_settings.txt", "My Keys 2", NULL) == 0); // no quality line
    CHECK(fw_midi_settings_load("build/test_midi_settings.txt", dev, sizeof dev, qual, sizeof qual) == 0 && qual[0] == 0);
    FILE* f = fopen("build/test_midi_junk.txt", "w");
    fprintf(f, "# hello\n\n  synth_channel 99  \nbogus line\nmap 1 7 NOPE / LEVEL\ndevice   Old Keys  # note\n"
               "devices nope\n");
    fclose(f);
    CHECK(fw_midi_settings_load("build/test_midi_junk.txt", dev, sizeof dev, NULL, 0) == 0);
    CHECK(strcmp(dev, "Old Keys") == 0);
    CHECK(fw_midi_settings_load("build/does-not-exist.txt", dev, sizeof dev, NULL, 0) == -1);
}

// ------------------------------------------------------------------ engine: timing and full patch

static double g_fake_now;
static double fake_now(void) { return g_fake_now; }

// Render `seconds` of callbacks of `frames`, with now = end of each period.
static void render_cb(FwEngine* e, float* dst, int total_frames, int frames, long* stream_pos) {
    float st[2 * 1024];
    for (int done = 0; done < total_frames; done += frames) {
        g_fake_now = (double)(*stream_pos + frames) / SR;
        fw_engine_render(e, st, frames);
        if (dst)
            for (int s = 0; s < frames; ++s) dst[done + s] = st[2 * s];
        *stream_pos += frames;
    }
}

void test_engine_event_placement(void) {
    // A kick note at time t comes out at sample t * SR (inside a 480-frame
    // callback). Moving the note by 37 samples moves the whole hit by
    // exactly 37 samples.
    const int frames = 480, total = 4800;
    float* y1 = (float*)calloc(total, sizeof(float));
    float* y2 = (float*)calloc(total, sizeof(float));
    const double t1 = 0.0123;  // sample 590.4 -> 590
    for (int run = 0; run < 2; ++run) {
        tu_engine_classic(&g_mengine, SR);
        g_mengine.now = fake_now;
        fw_engine_send_at(&g_mengine, FW_MIDI_SRC_DEVICE, t1 + run * 37.0 / SR, fw_midi_note_on(10, 36, 127));
        long pos = 0;
        render_cb(&g_mengine, run ? y2 : y1, total, frames, &pos);
    }
    int first = -1;
    for (int s = 0; s < total && first < 0; ++s)
        if (y1[s] != 0.0f) first = s;
    printf("    kick note at sample 590: first output sample %d\n", first);
    CHECK(first >= 590 && first < 590 + 2 * FW_KICK_LATENCY);
    double worst = 0.0;
    for (int s = 0; s + 37 < total; ++s) worst = fmax(worst, fabs((double)y2[s + 37] - y1[s]));
    CHECK(worst < 1e-6);
    CHECK(tu_peak(y1, total) > 0.1f);
    free(y1);
    free(y2);
}

// Feed raw MIDI bytes through a parser into the engine as the device would.
static void device_bytes(FwEngine* e, FwMidiParser* p, double t, const uint8_t* b, int n) {
    for (int i = 0; i < n; ++i) {
        FwMidiMsg m;
        if (fw_midi_parse_byte(p, b[i], &m)) fw_engine_send_at(e, FW_MIDI_SRC_DEVICE, t, m);
    }
}

void test_midi_full_patch(void) {
    FwEngine* e = &g_mengine;
    const int frames = 480;
    FwMidiParser parser;
    float pl, pr, pre;

    // 1) Velocity: the same note at velocity 127 and 40 (VEL AMT 50%).
    float peaks[2];
    for (int run = 0; run < 2; ++run) {
        tu_engine_classic(e, SR);
        e->now = fake_now;
        fw_midi_parser_reset(&parser);
        const uint8_t on[] = {0x90, 57, (uint8_t)(run ? 40 : 127)};
        device_bytes(e, &parser, 0.01, on, 3);
        long pos = 0;
        render_cb(e, NULL, SR / 2, frames, &pos);
        fw_output_take_peaks((FwOutput*)tu_mod(e, "OUTPUT"), &pl, &pr, &pre);
        peaks[run] = pre;
        CHECK_NEAR(tu_mod(e, "KEYBOARD")->out[FW_MCV_OUT_PITCH][0], -0.25, 1e-5); // A3
    }
    const double expect = fw_vca_velocity(40.0f / 127.0f, 0.5f);
    printf("    velocity 40 vs 127: level %.3f (expected %.3f)\n", peaks[1] / peaks[0], expect);
    CHECK_NEAR(peaks[1] / peaks[0], expect, 0.05 * expect);

    // 2) The built-in test player as a fake MIDI device: clock at 118 BPM
    //    with +/-1.5 ms jitter, Start, bass notes (running status, vel-0
    //    note-offs), mod wheel, sysex, extra kick notes. 4.5 s of it.
    tu_engine_classic(e, SR);
    e->now = fake_now;
    fw_midi_parser_reset(&parser);
    FwMidiCv* kb = (FwMidiCv*)tu_mod(e, "KEYBOARD");
    FwKick* kick = (FwKick*)tu_mod(e, "KICK");
    FwClock* clock = (FwClock*)tu_mod(e, "CLOCK");
    FwOutput* out = (FwOutput*)tu_mod(e, "OUTPUT");
    FwMidiDemo demo;
    fw_midi_demo_init(&demo);
    g_rng = 31337u;
    const double tick_s = 60.0 / (FW_MIDI_DEMO_BPM * 24.0), start = 0.05, total_s = 4.5;
    int ticks = 0;
    for (double t = start; t < total_s - 0.02; t += tick_s, ++ticks) {
        uint8_t b[64];
        const int n = fw_midi_demo_next(&demo, b, 64);
        device_bytes(e, &parser, t + 0.0015 * urand(), b, n);
    }
    const int total = (int)(total_s * SR) / frames * frames;
    float* y = (float*)malloc(sizeof(float) * total);
    long pos = 0;
    float worst_pre = 0.0f;
    int max_mod = 0, notes_seen = 0;
    for (int done = 0; done < total; done += frames) {
        render_cb(e, y + done, frames, frames, &pos);
        fw_output_take_peaks(out, &pl, &pr, &pre);
        worst_pre = fmaxf(worst_pre, pre);
        if (kb->mod * 127.0f > (float)max_mod) max_mod = (int)(kb->mod * 127.0f + 0.5f);
        notes_seen += fw_midi_cv_sounding(kb) >= 0;
    }
    const double beats = (total_s - start) / (60.0 / FW_MIDI_DEMO_BPM);
    const int expect_beats = (int)beats + 1; // downbeat at the start
    const int ghost_kicks = 2;               // last off-beat of bars 1 and 2
    printf("    fake device: %d ticks, tempo %.2f BPM, %u kick hits (%d beats + %d notes), peak %.1f dBFS\n", ticks,
           fw_clock_ext_bpm(clock), fw_kick_hits(kick), expect_beats, ghost_kicks,
           20.0 * log10(worst_pre));
    CHECK(fw_clock_ext_state(clock) == FW_CLOCK_EXT_RUNNING);
    CHECK_NEAR(fw_clock_ext_bpm(clock), FW_MIDI_DEMO_BPM, 0.2);
    CHECK(fw_kick_hits(kick) == (unsigned)(expect_beats + ghost_kicks));
    CHECK(notes_seen > 100);  // the bass line played (callbacks with a key down)
    CHECK(max_mod > 50);      // the mod wheel moved the filter CV
    CHECK(tu_all_finite(y, total));
    CHECK(tu_peak(y, total) > 0.1f && tu_peak(y, total) <= 1.0f);

    // The monitor shows notes, CCs and kick notes; never sysex or ticks.
    FwMidiMonitorItem it;
    int on = 0, kick_on = 0, ccs = 0, bad = 0;
    while (fw_midi_monitor_read(&e->router, &it)) {
        const FwMidiEvent ev = fw_midi_decode(it.msg);
        on += ev.type == FW_MIDI_EV_NOTE_ON && ev.channel == 1;
        kick_on += ev.type == FW_MIDI_EV_NOTE_ON && ev.channel == 10;
        ccs += ev.type == FW_MIDI_EV_CC;
        bad += it.msg.status == 0xF0 || it.msg.status == 0xF8 || it.msg.status == 0xF7;
    }
    CHECK(on > 10 && ccs > 10 && bad == 0);
    CHECK(kick_on >= 1); // (the 64-entry monitor ring fills: the UI drains it every frame)
    free(y);
}

void test_midi_trig(void) {
    FwMidiTrig t;
    fw_midi_trig_init(&t, NULL, (float)SR);
    TestSrc thru, acc;
    tsrc_fill(&thru, 0.0f);
    tsrc_fill(&acc, 3.0f);
    fw_set_input(&t.m, FW_MTRIG_IN_TRIG, thru.buf);
    fw_set_input(&t.m, FW_MTRIG_IN_ACCENT, acc.buf);
    const FwMidiMsg on = fw_midi_note_on(10, 36, 127);
    // Its note claims; other notes and channels pass.
    CHECK(fw_midi_trig_midi(&t.m, &on) == 1);
    const FwMidiMsg other = fw_midi_note_on(10, 37, 127), other_ch = fw_midi_note_on(9, 36, 127);
    CHECK(fw_midi_trig_midi(&t.m, &other) == 0 && fw_midi_trig_midi(&t.m, &other_ch) == 0);
    fw_module_process(&t.m, FW_BLOCK);
    fw_module_process(&t.m, FW_BLOCK); // 2 ms = 96 samples of trigger, velocity as accent
    CHECK(t.m.out[FW_MTRIG_OUT_TRIG][95 - FW_BLOCK] == 10.0f && t.m.out[FW_MTRIG_OUT_TRIG][96 - FW_BLOCK] == 0.0f);
    CHECK(t.m.out[FW_MTRIG_OUT_ACCENT][0] == 10.0f);
    CHECK(t.m.out[FW_MTRIG_OUT_ACCENT][96 - FW_BLOCK] == 3.0f); // then the thru accent
    // Thru: the input trigger passes when no MIDI hit sounds.
    tsrc_fill(&thru, 10.0f);
    fw_module_process(&t.m, FW_BLOCK);
    CHECK(t.m.out[FW_MTRIG_OUT_TRIG][0] == 10.0f);
    // A MIDI hit while the thru trigger is high: one low sample first, so
    // the drum sees a new edge.
    const FwMidiMsg soft = fw_midi_note_on(10, 36, 64);
    fw_midi_trig_midi(&t.m, &soft);
    fw_module_process(&t.m, FW_BLOCK);
    CHECK(t.m.out[FW_MTRIG_OUT_TRIG][0] == 0.0f && t.m.out[FW_MTRIG_OUT_TRIG][1] == 10.0f);
    CHECK_NEAR(t.m.out[FW_MTRIG_OUT_ACCENT][1], 64.0 / 127.0 * 10.0, 1e-5);
    // Omni.
    fw_param_set_value(&t.m.params[FW_MTRIG_P_CHANNEL], 0.0f);
    CHECK(fw_midi_trig_midi(&t.m, &other_ch) == 1);
}
