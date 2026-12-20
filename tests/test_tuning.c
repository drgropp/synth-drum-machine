// Milestone 8: tuning and free pitch. The tuning table (12-TET at A = 440
// exactly as before; cents across the keyboard for several tunings, the
// reference pitch and root), .scl / .kbm parsing, everything that turns
// notes into pitch following it (MIDI-CV mono and poly, EPIANO, QUANTIZER,
// a TUNING module overriding the global tuning, through the engine too),
// adaptive just intonation, FREE PITCH, PITCH READOUT, the patch file.
// (The null test, test_null_8, renders every older patch bit for bit.)

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dsp/epiano.h"
#include "dsp/free_pitch.h"
#include "dsp/pitch_readout.h"
#include "dsp/quantizer.h"
#include "dsp/tuning.h"
#include "dsp/tuning_mod.h"
#include "engine/alloc.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "io/scale_file.h"
#include "midi/midi.h"
#include "midi/midi_cv.h"
#include "test.h"
#include "tu_engine.h"

#define SR 48000
static const double k_c4 = 261.6255653005986; // 440 x 2^(-9/12)

static const char* const k_19 =
    "! 19-edo\n19-EDO\n 19\n!\n 63.157895\n 126.315789\n 189.473684\n 252.631579\n 315.789474\n 378.947368\n"
    " 442.105263\n 505.263158\n 568.421053\n 631.578947\n 694.736842\n 757.894737\n 821.052632\n 884.210526\n"
    " 947.368421\n 1010.526316\n 1073.684211\n 1136.842105\n 2/1\n";
static const char* const k_just = "Just major\n 7\n 9/8\n 5/4\n 4/3\n 3/2\n 5/3\n 15/8\n 2/1\n";
static const char* const k_bp = "Bohlen-Pierce\n 13\n 27/25\n 25/21\n 9/7\n 7/5\n 75/49\n 5/3\n 9/5\n 49/25\n 15/7\n 7/3\n"
                                " 63/25\n 25/9\n 3/1\n";
static const char* const k_white = "! white keys\n12\n0\n127\n60\n60\n261.625565\n7\n0\nx\n1\nx\n2\n3\nx\n4\nx\n5\nx\n6\n";

static FwScale scale_of(const char* text) {
    FwScale s;
    char err[96];
    if (fw_scale_parse(text, "x", &s, err, sizeof err) != 0) printf("    (scale: %s)\n", err);
    return s;
}

static FwTuningSpec spec_of(const char* scl, const char* kbm, float a, int root, int ji) {
    FwTuningSpec s;
    fw_tuning_spec_default(&s);
    if (scl) s.scale = scale_of(scl);
    if (kbm) {
        char err[96];
        s.has_kbm = fw_kbm_parse(kbm, "kbm", &s.kbm, err, sizeof err) == 0;
    }
    s.a_hz = a, s.root = root, s.adaptive = ji;
    return s;
}

static void reset_global(void) {
    FwTuningSpec d;
    fw_tuning_spec_default(&d);
    fw_tuning_set_global(&d);
}

static void set_param(FwModule* m, int i, float v) {
    fw_param_set_value(&m->params[i], v);
    fw_param_snap(&m->params[i]);
}

// ---------------------------------------------------------------- the table

void test_tuning_standard_exact(void) {
    FwTuningSpec d;
    fw_tuning_spec_default(&d);
    CHECK(fw_tuning_spec_is_default(&d) && strcmp(d.scale.name, "12-TET") == 0);
    FwTuning t;
    fw_tuning_build(&d, &t);
    int same = 1, deg = 1;
    for (int k = 0; k < 128; ++k) {
        const float old = (float)(k - 60) / 12.0f; // MIDI-CV's note_volts before milestone 8
        same &= memcmp(&t.volts[k], &old, sizeof old) == 0;
        deg &= t.degree[k] == k % 12;
    }
    CHECK(t.standard && same && deg && t.n_sorted == 128);
    // A 12-TET .scl file (cents written out) is the standard too; so is any ROOT.
    FwTuningSpec f = spec_of("12-TET\n 12\n 100.0\n 200.0\n 300.0\n 400.0\n 500.0\n 600.0\n 700.0\n 800.0\n 900.0\n"
                             " 1000.0\n 1100.0\n 2/1\n",
                             NULL, 440.0f, 5, 0);
    FwTuning tf;
    fw_tuning_build(&f, &tf);
    CHECK(tf.standard && memcmp(tf.volts, t.volts, sizeof t.volts) == 0 && tf.degree[65] == 0);
    // The instruments' own copy starts standard; the global one is the default until set.
    FwTuningKeys keys;
    fw_tuning_keys_init(&keys);
    CHECK(keys.standard && memcmp(keys.volts, t.volts, sizeof t.volts) == 0);
    reset_global();
    CHECK(fw_tuning_global()->standard && fw_tuning_keys_take(&keys, fw_tuning_global()) == 1);
    CHECK(fw_tuning_keys_take(&keys, fw_tuning_global()) == 0); // no change: no copy
    // Built tables get versions no copy has seen.
    FwTuning t2;
    fw_tuning_build(&d, &t2);
    CHECK(t2.version != t.version && t2.version != 0u);
}

// Worst error (cents) of a built tuning against expected cents above C4.
static double worst_cents(const FwTuning* t, double (*expect)(int key), int lo, int hi) {
    double w = 0;
    for (int k = lo; k <= hi; ++k) {
        if (t->degree[k] < 0) continue;
        const double e = fabs((double)t->volts[k] * 1200.0 - expect(k));
        if (e > w) w = e;
    }
    return w;
}
static double fdiv(int a, int b) { return floor((double)a / (double)b); }
static double e_432(int k) { return 1200.0 * log2(432.0 / 440.0) + 100.0 * (k - 60); }
static double e_19(int k) { return 1200.0 * (k - 60) / 19.0; }
static double e_19_d(int k) { return 200.0 + 1200.0 * (k - 62) / 19.0; } // ROOT D: D4 at its 12-TET pitch
static const double k_just_c[7] = {1, 9.0 / 8, 5.0 / 4, 4.0 / 3, 3.0 / 2, 5.0 / 3, 15.0 / 8};
static double e_just(int k) {
    const int d = k - 60, o = (int)fdiv(d, 7);
    return 1200.0 * o + 1200.0 * log2(k_just_c[d - 7 * o]);
}
static const double k_bp_r[13] = {1, 27.0 / 25, 25.0 / 21, 9.0 / 7, 7.0 / 5, 75.0 / 49, 5.0 / 3, 9.0 / 5, 49.0 / 25,
                                  15.0 / 7, 7.0 / 3, 63.0 / 25, 25.0 / 9};
static double e_bp(int k) {
    const int d = k - 60, o = (int)fdiv(d, 13);
    return 1200.0 * log2(pow(3.0, o) * k_bp_r[d - 13 * o]);
}
static double e_white(int k) { // just major on the white keys
    static const int deg_of[12] = {0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6};
    const int d = k - 60, o = (int)fdiv(d, 12);
    return 1200.0 * o + 1200.0 * log2(k_just_c[deg_of[d - 12 * o]]) + 1200.0 * log2(261.625565 / k_c4);
}
static double e_31(int k) { return 1200.0 * (k - 60) / 31.0; }

void test_tuning_cents_accuracy(void) {
    static const char* const k_31_head = "31-EDO\n 31\n";
    char t31[2048];
    int len = snprintf(t31, sizeof t31, "%s", k_31_head);
    for (int i = 1; i < 31; ++i) len += snprintf(t31 + len, sizeof t31 - (size_t)len, " %.6f\n", 1200.0 * i / 31.0);
    snprintf(t31 + len, sizeof t31 - (size_t)len, " 2/1\n");
    struct {
        const char* name;
        FwTuningSpec spec;
        double (*expect)(int);
    } cases[] = {
        {"12-TET at A = 432", spec_of(NULL, NULL, 432.0f, 0, 0), e_432},
        {"19-EDO", spec_of(k_19, NULL, 440.0f, 0, 0), e_19},
        {"19-EDO, ROOT D", spec_of(k_19, NULL, 440.0f, 2, 0), e_19_d},
        {"31-EDO", spec_of(t31, NULL, 440.0f, 0, 0), e_31},
        {"just major (linear)", spec_of(k_just, NULL, 440.0f, 0, 0), e_just},
        {"Bohlen-Pierce (period 3/1)", spec_of(k_bp, NULL, 440.0f, 0, 0), e_bp},
        {"just major on the white keys", spec_of(k_just, k_white, 440.0f, 0, 0), e_white},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        FwTuning t;
        fw_tuning_build(&cases[i].spec, &t);
        const double w = worst_cents(&t, cases[i].expect, 0, 127);
        printf("    %-30s worst error over 128 keys: %.5f cents\n", cases[i].name, w);
        CHECK(!t.standard);
        CHECK(w < 0.005);
    }
    // Spot checks: A = 432 puts key 69 at 432 Hz; 19-EDO's C4 stays at 261.63 Hz;
    // the white-keys mapping leaves the black keys silent and makes E a pure 5/4.
    FwTuning t;
    fw_tuning_build(&cases[0].spec, &t);
    CHECK_NEAR(k_c4 * pow(2.0, t.volts[69]), 432.0, 0.0005);
    fw_tuning_build(&cases[1].spec, &t);
    CHECK(fabsf(t.volts[60]) < 1e-7f && t.degree[61] == 1 && t.degree[79] == 0 && t.middle == 60);
    fw_tuning_build(&cases[6].spec, &t);
    CHECK(t.degree[61] < 0 && t.degree[63] < 0 && t.degree[64] == 2 && t.n_sorted == 75);
    CHECK_NEAR((t.volts[64] - t.volts[60]) * 1200.0, 1200.0 * log2(1.25), 0.001);
    // Nearest note: 19-EDO, 70 cents -> degree 1 (63.2 cents).
    fw_tuning_build(&cases[1].spec, &t);
    int key;
    CHECK_NEAR(fw_tuning_nearest(&t, 70.0f / 1200.0f, &key) * 1200.0f, 63.157895, 0.001);
    CHECK(key == 61);
}

void test_tuning_reference_pitch(void) {
    // A moves every key by the same interval; ROOT only says which key is degree 0.
    FwTuning a440, a432, r0, r7;
    FwTuningSpec s = spec_of(k_19, NULL, 440.0f, 0, 0);
    fw_tuning_build(&s, &a440);
    s.a_hz = 432.0f;
    fw_tuning_build(&s, &a432);
    double worst = 0;
    for (int k = 0; k < 128; ++k)
        worst = fmax(worst, fabs((a432.volts[k] - a440.volts[k]) * 1200.0 - 1200.0 * log2(432.0 / 440.0)));
    printf("    19-EDO, A 440 -> 432: every key moves %.3f cents (worst error %.5f)\n", 1200.0 * log2(432.0 / 440.0), worst);
    CHECK(worst < 0.005);
    // 12-TET: ROOT changes nothing you can hear (bit for bit), only the degrees.
    FwTuningSpec t12 = spec_of(NULL, NULL, 440.0f, 0, 0);
    fw_tuning_build(&t12, &r0);
    t12.root = 7;
    fw_tuning_build(&t12, &r7);
    CHECK(memcmp(r0.volts, r7.volts, sizeof r0.volts) == 0 && r7.degree[67] == 0 && r7.degree[60] == 5);
    // Just major, ROOT G: G4 at its 12-TET pitch, D5 a pure fifth above it.
    FwTuningSpec jg = spec_of(k_just, NULL, 440.0f, 7, 0);
    FwTuning tj;
    fw_tuning_build(&jg, &tj);
    CHECK_NEAR(tj.volts[67] * 1200.0, 700.0, 0.001);
    CHECK_NEAR((tj.volts[71] - tj.volts[67]) * 1200.0, 1200.0 * log2(1.5), 0.001); // 4 keys up = degree 4
    // A out of range falls back to 440; a mapping's reference scales with A.
    FwTuningSpec bad = spec_of(NULL, NULL, 10.0f, 0, 0);
    FwTuning tb;
    fw_tuning_build(&bad, &tb);
    CHECK(tb.standard);
    FwTuningSpec w = spec_of(k_just, k_white, 432.0f, 0, 0);
    FwTuning tw;
    fw_tuning_build(&w, &tw);
    CHECK_NEAR(k_c4 * pow(2.0, tw.volts[60]), 261.625565 * 432.0 / 440.0, 0.0005);
}

// ---------------------------------------------------------------- files

void test_tuning_scl_parse(void) {
    FwScale s;
    char err[96];
    // Comments anywhere, a blank description, CRLF, a pitch with words after it.
    CHECK(fw_scale_parse("! a\r\n!\r\n\r\n 3\r\n! between\r\n 200.0 the tone\r\n 5/4\r\n 2/1 octave\r\n", "fallback", &s, err,
                         sizeof err) == 0);
    CHECK(s.n == 3 && strcmp(s.name, "fallback") == 0 && fabsf(s.deg[2] - 386.3137f) < 0.001f && s.period == 1200.0f);
    // One pitch: just the period (an equal step); a whole number is a ratio.
    CHECK(fw_scale_parse("one step\n1\n3\n", "x", &s, err, sizeof err) == 0 && s.n == 1 &&
          fabsf(s.period - 1901.955f) < 0.001f);
    // 32 pitches is the most; 33 is refused.
    char big[4096];
    for (int count = 32; count <= 33; ++count) {
        int len = snprintf(big, sizeof big, "big\n %d\n", count);
        for (int i = 1; i <= count; ++i) len += snprintf(big + len, sizeof big - (size_t)len, " %d.0\n", 30 * i);
        const int r = fw_scale_parse(big, "x", &s, err, sizeof err);
        CHECK(count == 32 ? r == 0 && s.n == 32 : r != 0);
    }
    // Bad files: each refused with a reason.
    static const char* const bad[] = {
        "",                                // nothing
        "name only\n",                     // no count
        "x\n 0\n",                         // count 0
        "x\n 3\n 100.0\n 200.0\n",         // fewer pitches than the count
        "x\n 2\n 300.0\n 200.0\n",         // the period below a degree
        "x\n 2\n 100.0\n hello\n",         // not a pitch
        "x\n 2\n 0/4\n 2/1\n",             // a zero ratio
        "x\n 2\n 100.0\n -1200.0\n",       // a negative period
        "x\n 2\n 100.0\n 100.0\n",         // a degree equal to the period
    };
    int refused = 0, reasons = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        err[0] = '\0';
        refused += fw_scale_parse(bad[i], "x", &s, err, sizeof err) != 0;
        reasons += err[0] != '\0';
    }
    printf("    bad .scl texts refused: %d of %d, all with a reason: %s\n", refused, (int)(sizeof bad / sizeof bad[0]),
           reasons == refused ? "yes" : "no");
    CHECK(refused == (int)(sizeof bad / sizeof bad[0]) && reasons == refused);
    CHECK(fw_scale_load_file("tests/data/no-such-file.scl", &s, err, sizeof err) != 0);
    // Every file in scales/ loads.
    static const char* const files[] = {"01-12-tet", "02-just-major-5-limit", "05-19-tet", "06-24-tet", "07-31-tet",
                                        "08-bohlen-pierce", "13-bell", "22-edo", "bohlen-pierce-et", "harmonic-8-16",
                                        "werckmeister-iii", "just-chromatic-5-limit"};
    int loaded = 0;
    for (size_t i = 0; i < sizeof files / sizeof files[0]; ++i) {
        char path[96];
        snprintf(path, sizeof path, "scales/%s.scl", files[i]);
        loaded += fw_scale_load_file(path, &s, err, sizeof err) == 0;
    }
    CHECK(loaded == (int)(sizeof files / sizeof files[0]));
    CHECK(fw_scale_load_file("scales/06-24-tet.scl", &s, err, sizeof err) == 0 && s.n == 24 && s.deg[3] == 150.0f);
}

void test_tuning_kbm_parse(void) {
    FwKbm k;
    char err[96];
    CHECK(fw_kbm_parse(k_white, "white", &k, err, sizeof err) == 0);
    CHECK(k.size == 12 && k.first == 0 && k.last == 127 && k.middle == 60 && k.ref_key == 60 && k.octave_degree == 7);
    CHECK(k.map[0] == 0 && k.map[1] == -1 && k.map[11] == 6 && strcmp(k.name, "white") == 0);
    // Fewer entries than the size: the rest unmapped; trailing words after numbers ignored.
    CHECK(fw_kbm_parse("! short\n4 size\n10\n100\n60\n69\n440.0 Hz\n4\n0\n1\n", "s", &k, err, sizeof err) == 0);
    CHECK(k.size == 4 && k.map[1] == 1 && k.map[2] == -1 && k.map[3] == -1 && k.first == 10 && k.last == 100);
    // Size 0: linear, no entries.
    CHECK(fw_kbm_parse("0\n0\n127\n60\n69\n432.0\n0\n", "lin", &k, err, sizeof err) == 0 && k.size == 0 &&
          k.ref_hz == 432.0f);
    static const char* const bad[] = {
        "",                                     // nothing
        "12\n0\n127\n60\n69\n",                 // ends early
        "200\n0\n127\n60\n69\n440\n12\n",       // size too big
        "12\n100\n50\n60\n69\n440\n12\n",       // first above last
        "12\n0\n127\n60\n69\n0\n12\n",          // frequency 0
        "12\n0\n200\n60\n69\n440\n12\n",        // a key above 127
        "12\n0\n127\n60\n69\n440\n12\n0\nq\n",  // not a degree or x
        "1.5\n0\n127\n60\n69\n440\n12\n",       // not a whole size
    };
    int refused = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) refused += fw_kbm_parse(bad[i], "b", &k, err, sizeof err) != 0;
    CHECK(refused == (int)(sizeof bad / sizeof bad[0]));
    CHECK(fw_kbm_load_file("scales/white-keys-7.kbm", &k, err, sizeof err) == 0 && k.size == 12 && k.map[4] == 2);
    // Out of the first .. last keys: unmapped.
    FwTuningSpec s = spec_of(k_19, "0\n48\n72\n60\n60\n261.6255653\n0\n", 440.0f, 0, 0);
    FwTuning t;
    fw_tuning_build(&s, &t);
    CHECK(t.degree[47] < 0 && t.degree[48] >= 0 && t.degree[72] >= 0 && t.degree[73] < 0 && t.n_sorted == 25);
    // Words: scale + mapping round trip.
    uint32_t w[FW_TUNING_WORDS];
    FwTuningSpec ws = spec_of(k_just, k_white, 440.0f, 0, 0);
    fw_tuning_to_words(&ws.scale, &ws.kbm, w);
    FwScale s2;
    FwKbm k2;
    int has;
    CHECK(fw_tuning_from_words(w, &s2, &has, &k2) == 0 && has && s2.n == 7 && k2.size == 12 && k2.map[1] == -1 &&
          k2.map[11] == 6 && k2.ref_hz == ws.kbm.ref_hz && strcmp(k2.name, "kbm") == 0);
    fw_tuning_to_words(&ws.scale, NULL, w);
    CHECK(fw_tuning_from_words(w, &s2, &has, &k2) == 0 && !has);
}

// ---------------------------------------------------------------- the instruments

static float mcv_pitch(FwMidiCv* k, int ch) { return fw_out_c(&k->m, FW_MCV_OUT_PITCH, ch)[FW_BLOCK - 1]; }

void test_tuning_midi_cv(void) {
    FwTuningSpec s19 = spec_of(k_19, NULL, 440.0f, 0, 0);
    fw_tuning_set_global(&s19);
    static FwMidiCv k;
    fw_midi_cv_init(&k, NULL, (float)SR);
    fw_module_process(&k.m, FW_BLOCK); // takes the tuning
    fw_midi_cv_note_on(&k, 61, 1.0f);
    fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(mcv_pitch(&k, 0) * 1200.0, 1200.0 / 19.0, 0.001);
    // Poly too: each voice its key's pitch.
    set_param(&k.m, FW_MCV_P_CHANNELS, 4);
    fw_module_process(&k.m, FW_BLOCK);
    fw_midi_cv_note_on(&k, 60, 1.0f);
    fw_midi_cv_note_on(&k, 65, 1.0f);
    fw_midi_cv_note_on(&k, 79, 1.0f);
    fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(mcv_pitch(&k, 0) * 1200.0, 0.0, 0.001);
    CHECK_NEAR(mcv_pitch(&k, 1) * 1200.0, 5 * 1200.0 / 19.0, 0.001);
    CHECK_NEAR(mcv_pitch(&k, 2) * 1200.0, 1200.0, 0.001); // 19 keys up: the octave
    // The tuning changes under held notes: they follow (A 432 here).
    FwTuningSpec s432 = s19;
    s432.a_hz = 432.0f;
    fw_tuning_set_global(&s432);
    fw_module_process(&k.m, FW_BLOCK);
    CHECK_NEAR(mcv_pitch(&k, 1) * 1200.0, 5 * 1200.0 / 19.0 + 1200.0 * log2(432.0 / 440.0), 0.001);
    // Unmapped keys play nothing.
    FwTuningSpec sw = spec_of(k_just, k_white, 440.0f, 0, 0);
    fw_tuning_set_global(&sw);
    static FwMidiCv m;
    fw_midi_cv_init(&m, NULL, (float)SR);
    fw_module_process(&m.m, FW_BLOCK);
    fw_midi_cv_note_on(&m, 61, 1.0f); // C#: unmapped
    fw_module_process(&m.m, FW_BLOCK);
    CHECK(m.m.out[FW_MCV_OUT_GATE][FW_BLOCK - 1] == 0.0f);
    fw_midi_cv_note_on(&m, 64, 1.0f); // E: the pure third
    fw_module_process(&m.m, FW_BLOCK);
    CHECK(m.m.out[FW_MCV_OUT_GATE][FW_BLOCK - 1] > 5.0f);
    CHECK_NEAR(mcv_pitch(&m, 0) * 1200.0, 1200.0 * log2(1.25) + 1200.0 * log2(261.625565 / k_c4), 0.001);
    // BEND up to +/-48 semitones: four octaves at full bend.
    reset_global();
    static FwMidiCv b;
    fw_midi_cv_init(&b, NULL, (float)SR);
    set_param(&b.m, FW_MCV_P_BEND, 48);
    CHECK(fw_param_target_value(&b.m.params[FW_MCV_P_BEND]) == 48.0f);
    fw_midi_cv_note_on(&b, 60, 1.0f);
    fw_midi_cv_bend(&b, 1.0f);
    for (int i = 0; i < 200; ++i) fw_module_process(&b.m, FW_BLOCK);
    CHECK_NEAR(mcv_pitch(&b, 0), 4.0, 0.001);
    reset_global();
}

void test_tuning_module_override(void) {
    reset_global();
    static FwTuningMod tm;
    fw_tuning_mod_init(&tm, NULL, (float)SR);
    FwScale s19 = scale_of(k_19);
    fw_tuning_mod_set(&tm, &s19, NULL);
    fw_module_process(&tm.m, FW_BLOCK);
    CHECK(!tm.table.standard && tm.table.scale.n == 19);
    static FwMidiCv with, without;
    fw_midi_cv_init(&with, NULL, (float)SR);
    fw_midi_cv_init(&without, NULL, (float)SR);
    fw_connect_poly(&tm.m, FW_TUN_OUT, &with.m, FW_MCV_IN_TUNING);
    fw_midi_cv_note_on(&with, 62, 1.0f);
    fw_midi_cv_note_on(&without, 62, 1.0f);
    fw_module_process(&with.m, FW_BLOCK);
    fw_module_process(&without.m, FW_BLOCK);
    CHECK_NEAR(mcv_pitch(&with, 0) * 1200.0, 2 * 1200.0 / 19.0, 0.001); // the TUNING module's 19-EDO
    CHECK(mcv_pitch(&without, 0) == 2.0f / 12.0f);                        // the global 12-TET, exactly
    // The module's knobs: A and ROOT rebuild its table.
    set_param(&tm.m, FW_TUN_P_A, 432.0f);
    fw_module_process(&tm.m, FW_BLOCK);
    fw_module_process(&with.m, FW_BLOCK);
    CHECK_NEAR(mcv_pitch(&with, 0) * 1200.0, 2 * 1200.0 / 19.0 + 1200.0 * log2(432.0 / 440.0), 0.001);
    // Something else in the tuning input (not a TUNING module): the global tuning.
    static FwMidiCv other;
    fw_midi_cv_init(&other, NULL, (float)SR);
    fw_connect_poly(&with.m, FW_MCV_OUT_GATE, &other.m, FW_MCV_IN_TUNING);
    fw_midi_cv_note_on(&other, 62, 1.0f);
    fw_module_process(&other.m, FW_BLOCK);
    CHECK(mcv_pitch(&other, 0) == 2.0f / 12.0f);

    // Through the engine (it tells each input its source module).
    static FwEngine e;
    tu_engine_empty(&e, SR);
    char text[512];
    snprintf(text, sizeof text,
             "fernwire-patch %d\nmodule 1 TUNING 0 0 \"T\"\nmodule 2 MIDI-CV 8 0 \"K\"\nmodule 3 MIDI-CV 16 0 \"K2\"\n"
             "module 4 OUTPUT 24 0 \"O\"\ncable 1 tuning 2 tuning\n",
             FW_PATCH_VERSION);
    CHECK(fw_patch_load_text(&e, text, NULL) == 0);
    tu_adopt(&e);
    FwModule* t = tu_mod(&e, "T");
    CHECK(t && t->cls == &fw_tuning_class);
    if (t) fw_tuning_mod_set((FwTuningMod*)t, &s19, NULL);
    float st[2 * 256];
    fw_engine_render(&e, st, 256);
    tu_route(&e, fw_midi_note_on(1, 63, 100));
    fw_engine_render(&e, st, 256);
    FwModule* k1 = tu_mod(&e, "K");
    FwModule* k2 = tu_mod(&e, "K2");
    CHECK(k1 && k2);
    if (k1 && k2) {
        printf("    engine: MIDI-CV with the TUNING cable, key 63 -> %.3f cents; without -> %.3f cents\n",
               k1->out[FW_MCV_OUT_PITCH][0] * 1200.0, k2->out[FW_MCV_OUT_PITCH][0] * 1200.0);
        CHECK_NEAR(k1->out[FW_MCV_OUT_PITCH][0] * 1200.0, 3 * 1200.0 / 19.0, 0.001);
        CHECK(k2->out[FW_MCV_OUT_PITCH][0] == 3.0f / 12.0f);
    }
    fw_engine_free(&e);
    reset_global();
}

void test_tuning_epiano_quantizer(void) {
    FwTuningSpec s19 = spec_of(k_19, NULL, 440.0f, 0, 0);
    fw_tuning_set_global(&s19);
    static FwEpiano ep;
    fw_epiano_init(&ep, NULL, (float)SR);
    set_param(&ep.m, FW_EP_P_SPREAD, 0.0f);
    fw_module_process(&ep.m, FW_BLOCK);
    fw_epiano_note_on(&ep, 61, 100);
    float f = 0;
    for (int i = 0; i < FW_EP_SLOTS; ++i)
        if (ep.slot[i].active) f = ep.slot[i].v.freq;
    CHECK_NEAR(f, k_c4 * pow(2.0, 1.0 / 19.0), 0.01);
    reset_global();
    fw_module_process(&ep.m, FW_BLOCK);
    fw_epiano_note_on(&ep, 69, 100);
    float fa = 0;
    for (int i = 0; i < FW_EP_SLOTS; ++i)
        if (ep.slot[i].active && ep.slot[i].note == 69) fa = ep.slot[i].v.freq;
    CHECK(fa == 440.0f * exp2f((0.0f + fw_epiano_key_cents(69, 0.0f) * 0.01f) / 12.0f)); // standard: the old formula

    // QUANTIZER: its own scale at the tuning's A; NOTES = TUNING snaps to the tuning's keys.
    fw_tuning_set_global(&s19);
    static FwQuantizer q;
    fw_quantizer_init(&q, NULL, (float)SR);
    float in[FW_BLOCK];
    for (int s = 0; s < FW_BLOCK; ++s) in[s] = 130.0f / 1200.0f; // 130 cents
    fw_set_input(&q.m, FW_QUANT_IN, in);
    set_param(&q.m, FW_QUANT_P_NOTES, 1.0f);
    fw_module_process(&q.m, FW_BLOCK);
    CHECK_NEAR(q.m.out[FW_QUANT_OUT][FW_BLOCK - 1] * 1200.0, 2 * 1200.0 / 19.0, 0.001); // 126.3: 19-EDO degree 2
    set_param(&q.m, FW_QUANT_P_TRANSPOSE, 3.0f); // three keys of the tuning up
    fw_module_process(&q.m, FW_BLOCK);
    CHECK_NEAR(q.m.out[FW_QUANT_OUT][FW_BLOCK - 1] * 1200.0, 5 * 1200.0 / 19.0, 0.001);
    set_param(&q.m, FW_QUANT_P_NOTES, 0.0f); // back to its major scale: 130 ct -> D (200)
    set_param(&q.m, FW_QUANT_P_TRANSPOSE, 0.0f);
    fw_module_process(&q.m, FW_BLOCK);
    CHECK_NEAR(q.m.out[FW_QUANT_OUT][FW_BLOCK - 1] * 1200.0, 200.0, 0.001);
    FwTuningSpec s432 = spec_of(NULL, NULL, 432.0f, 0, 0);
    fw_tuning_set_global(&s432);
    fw_module_process(&q.m, FW_BLOCK);
    CHECK_NEAR(q.m.out[FW_QUANT_OUT][FW_BLOCK - 1] * 1200.0, 200.0 + 1200.0 * log2(432.0 / 440.0), 0.01);
    reset_global();
}

// ---------------------------------------------------------------- adaptive JI

static void ji_chord(const char* name, const float* cents, int n, const double* want) {
    float off[8];
    fw_ji_offsets(cents, n, off);
    double worst = 0, sum = 0;
    for (int j = 0; j < n; ++j) sum += off[j];
    for (int j = 1; j < n; ++j) {
        const double got = (cents[j] + off[j]) - (cents[0] + off[0]);
        worst = fmax(worst, fabs(got - 1200.0 * log2(want[j])));
    }
    printf("    %-28s worst interval error %.4f cents, corrections sum %.5f\n", name, worst, sum);
    CHECK(worst < 0.01 && fabs(sum) < 1e-3);
}

void test_tuning_ji_ratios(void) {
    // Intervals from the first note listed, as ratios.
    const float maj[] = {0, 400, 700};            // C E G: 4:5:6
    const double maj_r[] = {1, 5.0 / 4, 3.0 / 2};
    const float mnr[] = {-300, 0, 400};           // A C E: 10:12:15
    const double mnr_r[] = {1, 6.0 / 5, 3.0 / 2};
    const float inv1[] = {400, 700, 1200};        // E G C: first inversion of C major
    const double inv1_r[] = {1, 6.0 / 5, 8.0 / 5};
    const float inv2[] = {700, 1200, 1600};       // G C E: second inversion
    const double inv2_r[] = {1, 4.0 / 3, 5.0 / 3};
    const float dom7[] = {0, 400, 700, 1000};     // C E G Bb: 20:25:30:36
    const double dom7_r[] = {1, 5.0 / 4, 3.0 / 2, 9.0 / 5};
    const float maj7[] = {0, 400, 700, 1100};     // C E G B: 8:10:12:15
    const double maj7_r[] = {1, 5.0 / 4, 3.0 / 2, 15.0 / 8};
    const float wide[] = {-1200, 0, 400, 700, 1600}; // C2-C3 E G E: octaves stay pure
    const double wide_r[] = {1, 2, 2.5, 3, 5};
    ji_chord("major triad (4:5:6)", maj, 3, maj_r);
    ji_chord("minor triad (10:12:15)", mnr, 3, mnr_r);
    ji_chord("major, 1st inversion", inv1, 3, inv1_r);
    ji_chord("major, 2nd inversion", inv2, 3, inv2_r);
    ji_chord("dominant 7th (20:25:30:36)", dom7, 4, dom7_r);
    ji_chord("major 7th (8:10:12:15)", maj7, 4, maj7_r);
    ji_chord("spread voicing over 3 octaves", wide, 5, wide_r);
    // One note, and an interval far from every pure ratio (a 3/4 tone): left alone.
    float one = 300, off1;
    fw_ji_offsets(&one, 1, &off1);
    const float qt[] = {0, 150};
    float offq[2];
    fw_ji_offsets(qt, 2, offq);
    CHECK(off1 == 0.0f && offq[0] == 0.0f && offq[1] == 0.0f);
}

void test_tuning_ji_smooth(void) {
    FwTuningSpec ji = spec_of(NULL, NULL, 440.0f, 0, 1);
    fw_tuning_set_global(&ji);
    static FwMidiCv k;
    fw_midi_cv_init(&k, NULL, (float)SR);
    set_param(&k.m, FW_MCV_P_CHANNELS, 4);
    const int notes[3] = {60, 64, 67};
    const int blocks = SR / FW_BLOCK; // one second
    float prev[3] = {0, 0, 0};
    int started[3] = {0, 0, 0};
    double worst_step = 0, first_step = 0;
    for (int b = 0; b < blocks; ++b) {
        for (int j = 0; j < 3; ++j)
            if (b == j * blocks / 5) fw_midi_cv_note_on(&k, notes[j], 1.0f), started[j] = -1;
        fw_module_process(&k.m, FW_BLOCK);
        for (int j = 0; j < 3; ++j) {
            const float* p = fw_out_c(&k.m, FW_MCV_OUT_PITCH, j);
            for (int s = 0; s < FW_BLOCK; ++s) {
                if (started[j] == 0) continue;
                if (started[j] == -1) { // its first sample: where its note belongs (no glide from silence)
                    first_step = fmax(first_step, fabs((p[s] - (notes[j] - 60) / 12.0) * 1200.0));
                    started[j] = 1;
                } else {
                    worst_step = fmax(worst_step, fabs((double)(p[s] - prev[j]) * 1200.0));
                }
                prev[j] = p[s];
            }
        }
    }
    const double third = (mcv_pitch(&k, 1) - mcv_pitch(&k, 0)) * 1200.0, fifth = (mcv_pitch(&k, 2) - mcv_pitch(&k, 0)) * 1200.0;
    printf("    MIDI-CV poly, C then E then G (JI on): third %.3f ct (5/4 = 386.314), fifth %.3f ct (3/2 = 701.955)\n", third,
           fifth);
    printf("    largest step of a held note while it retuned: %.4f cents per sample (a new note starts %.2f ct from 12-TET)\n",
           worst_step, first_step);
    CHECK_NEAR(third, 386.3137, 0.05);
    CHECK_NEAR(fifth, 701.955, 0.05);
    CHECK(worst_step < 0.05); // no jumps: the 13.7-cent move of E took tens of milliseconds
    CHECK(first_step < 20.0); // (a new note starts at its JI place, near its 12-TET key)

    // EPIANO the same: held notes glide, the chord ends pure.
    static FwEpiano ep;
    fw_epiano_init(&ep, NULL, (float)SR);
    float worst_ep = 0, last[3] = {0, 0, 0};
    int slot_of[3] = {-1, -1, -1};
    for (int b = 0; b < blocks; ++b) {
        for (int j = 0; j < 3; ++j)
            if (b == j * blocks / 5) {
                fw_epiano_note_on(&ep, notes[j], 90);
                for (int i = 0; i < FW_EP_SLOTS; ++i)
                    if (ep.slot[i].active && ep.slot[i].note == notes[j]) slot_of[j] = i;
            }
        fw_module_process(&ep.m, FW_BLOCK);
        for (int j = 0; j < 3; ++j) {
            if (slot_of[j] < 0) continue;
            const float now = ep.slot[slot_of[j]].ji_now;
            if (b > j * blocks / 5) worst_ep = fmaxf(worst_ep, fabsf(now - last[j]));
            last[j] = now;
        }
    }
    const double ep_third = 400.0 + last[1] - last[0], ep_fifth = 700.0 + last[2] - last[0];
    printf("    EPIANO: third %.3f ct, fifth %.3f ct; largest change of a held note %.3f ct per block\n", ep_third, ep_fifth,
           worst_ep);
    CHECK_NEAR(ep_third, 386.3137, 0.05);
    CHECK_NEAR(ep_fifth, 701.955, 0.05);
    CHECK(worst_ep < 1.0f);
    reset_global();
}

// ---------------------------------------------------------------- FREE PITCH

void test_free_pitch(void) {
    reset_global();
    static FwFreePitch f;
    fw_free_pitch_init(&f, NULL, (float)SR);
    // Continuous: a slow CV ramp comes out as a ramp, every sample higher than the last.
    float cv[FW_BLOCK];
    fw_set_input(&f.m, FW_FP_IN_CV, cv);
    float prev = -1;
    int rising = 1;
    double worst = 0;
    for (int b = 0; b < 750; ++b) { // 1 s, 0 -> 1 V
        for (int s = 0; s < FW_BLOCK; ++s) cv[s] = (float)(b * FW_BLOCK + s) / (float)SR;
        fw_module_process(&f.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) {
            const float y = f.m.out[FW_FP_OUT_PITCH][s];
            if (prev >= 0 && !(y > prev)) rising = 0;
            worst = fmax(worst, fabs(y - cv[s]));
            prev = y;
        }
    }
    CHECK(rising && worst < 1e-6);
    // A knob turn glides (smoothed per sample): no step bigger than a hair.
    fw_free_pitch_init(&f, NULL, (float)SR);
    fw_disconnect(&f.m, FW_FP_IN_CV);
    fw_module_process(&f.m, FW_BLOCK);
    fw_param_set_value(&f.m.params[FW_FP_P_PITCH], 12.0f);
    double big = 0;
    prev = f.m.out[FW_FP_OUT_PITCH][FW_BLOCK - 1];
    for (int b = 0; b < 400; ++b) { // (the 20 ms knob smoothing settles)
        fw_module_process(&f.m, FW_BLOCK);
        for (int s = 0; s < FW_BLOCK; ++s) big = fmax(big, fabs(f.m.out[FW_FP_OUT_PITCH][s] - prev)), prev = f.m.out[FW_FP_OUT_PITCH][s];
    }
    printf("    PITCH knob 0 -> +12 st: largest step %.4f cents per sample, ends at %.4f V\n", big * 1200.0, prev);
    CHECK(big * 1200.0 < 5.0 && fabsf(prev - 1.0f) < 1e-4f);

    // SNAP 0 / 50 / 100% against 12-TET and 19-EDO: 0.37 V (4.44 semitones).
    struct {
        const char* scl;
        double grid; // cents per step
    } tun[2] = {{NULL, 100.0}, {k_19, 1200.0 / 19.0}};
    for (int t = 0; t < 2; ++t) {
        FwTuningSpec s = spec_of(tun[t].scl, NULL, 440.0f, 0, 0);
        fw_tuning_set_global(&s);
        for (int k = 0; k <= 2; ++k) {
            fw_free_pitch_init(&f, NULL, (float)SR);
            set_param(&f.m, FW_FP_P_PITCH, 0.37f * 12.0f);
            set_param(&f.m, FW_FP_P_SNAP, 0.5f * (float)k);
            fw_module_process(&f.m, FW_BLOCK);
            const double free_c = 0.37 * 1200.0, note = floor(free_c / tun[t].grid + 0.5) * tun[t].grid;
            const double want = free_c + 0.5 * k * (note - free_c);
            CHECK_NEAR(f.m.out[FW_FP_OUT_PITCH][FW_BLOCK - 1] * 1200.0, want, 0.01);
        }
    }
    printf("    SNAP 0 / 50 / 100%%: 444 ct stays, goes halfway, lands on the note (12-TET 400, 19-EDO 442.1)\n");
    reset_global();

    // GLIDE timing: a 1-octave step.
    for (int c = 0; c <= 1; ++c) {
        fw_free_pitch_init(&f, NULL, (float)SR);
        set_param(&f.m, FW_FP_P_GLIDE, 1.0f);
        set_param(&f.m, FW_FP_P_CURVE, (float)c);
        fw_module_process(&f.m, FW_BLOCK); // settles at 0 V
        set_param(&f.m, FW_FP_P_PITCH, 12.0f);
        float at_half = 0, at_one = 0;
        int reached = -1;
        for (int i = 0; i < 2 * SR / FW_BLOCK; ++i) {
            fw_module_process(&f.m, FW_BLOCK);
            for (int s = 0; s < FW_BLOCK; ++s) {
                const int t = i * FW_BLOCK + s + 1;
                const float y = f.m.out[FW_FP_OUT_PITCH][s];
                if (t == SR / 2) at_half = y;
                if (t == SR) at_one = y;
                if (reached < 0 && y >= 0.9999f) reached = t;
            }
        }
        if (c == 0) {
            printf("    GLIDE 1 s, CURVE linear: %.3f V at 0.5 s, %.4f V at 1 s (reaches it at %.4f s)\n", at_half, at_one,
                   (double)reached / SR);
            CHECK_NEAR(at_half, 0.5, 0.001);
            CHECK(reached > 0 && fabs((double)reached / SR - 1.0) < 0.002);
        } else {
            printf("    GLIDE 1 s, CURVE exponential: %.3f V at 0.5 s, %.3f V at 1 s\n", at_half, at_one);
            CHECK_NEAR(at_one, 0.95, 0.01);
            CHECK(at_half > 0.7f && at_half < 0.8f);
        }
    }
}

// ---------------------------------------------------------------- PITCH READOUT

void test_pitch_readout(void) {
    char name[16];
    float c;
    fw_pitch_name(0.75f, 440.0f, name, sizeof name, &c); // A4
    CHECK(strcmp(name, "A4") == 0 && fabsf(c) < 0.01f);
    fw_pitch_name(0.0f, 440.0f, name, sizeof name, &c);
    CHECK(strcmp(name, "C4") == 0 && fabsf(c) < 0.01f);
    fw_pitch_name((float)log2(445.0 / k_c4), 440.0f, name, sizeof name, &c); // 445 Hz: A4 +19.56
    CHECK(strcmp(name, "A4") == 0 && fabsf(c - 19.56f) < 0.02f);
    fw_pitch_name((float)log2(432.0 / k_c4), 432.0f, name, sizeof name, &c); // at A = 432, 432 Hz is A4 +0
    CHECK(strcmp(name, "A4") == 0 && fabsf(c) < 0.01f);
    fw_pitch_name(-3.0f + 1.0f / 12.0f, 440.0f, name, sizeof name, &c);
    CHECK(strcmp(name, "C#1") == 0);
    fw_pitch_name(-5.0f, 440.0f, name, sizeof name, &c);
    CHECK(strcmp(name, "C-1") == 0);
    CHECK_NEAR(fw_pitch_hz(1.0f), 2 * k_c4, 0.001);
    // The module: a 19-EDO degree, 3 cents sharp.
    FwTuningSpec s19 = spec_of(k_19, NULL, 440.0f, 0, 0);
    fw_tuning_set_global(&s19);
    static FwPitchReadout pr;
    fw_pitch_readout_init(&pr, NULL, (float)SR);
    float in[FW_BLOCK];
    for (int s = 0; s < FW_BLOCK; ++s) in[s] = (float)((5 * 1200.0 / 19.0 + 3.0) / 1200.0);
    fw_set_input(&pr.m, FW_PR_IN_PITCH, in);
    for (int b = 0; b < 100; ++b) fw_module_process(&pr.m, FW_BLOCK);
    const FwPitchReading r = fw_pitch_readout_get(&pr);
    fw_pitch_name(r.volts, r.a_hz, name, sizeof name, &c);
    printf("    PITCH READOUT, 19-EDO degree 5 + 3 ct: %s %+.1f ct, degree %d of %d, %+.2f ct off it\n", name, c, r.degree,
           r.n_degrees, r.deg_cents);
    CHECK(r.patched && r.degree == 5 && r.n_degrees == 19 && fabsf(r.deg_cents - 3.0f) < 0.01f);
    CHECK(strcmp(name, "D#4") == 0); // 318.8 cents: D# +18.8
    reset_global();
}

// ---------------------------------------------------------------- the patch file

void test_tuning_patch_file(void) {
    static FwEngine e;
    tu_engine_classic(&e, SR);
    // The standard tuning isn't written: patches save as they always did.
    char* text = fw_patch_save_text(&e);
    CHECK(text && !strstr(text, "\ntuning"));
    fw_free(text);
    // A tuning round trip: scale, mapping, A, root, JI.
    FwTuningSpec s = spec_of(k_just, k_white, 432.5f, 2, 1);
    snprintf(s.scale.name, sizeof s.scale.name, "Just major");
    fw_tuning_set_global(&s);
    text = fw_patch_save_text(&e);
    CHECK(text && strstr(text, "\ntuning 432.5 2 1\n") && strstr(text, "\ntuning_data 0 "));
    reset_global();
    FwPatchLoadInfo info;
    CHECK(text && fw_patch_load_text(&e, text, &info) == 0 && info.skipped == 0);
    const FwTuningSpec* g = fw_tuning_global_spec();
    CHECK(g->a_hz == 432.5f && g->root == 2 && g->adaptive == 1 && g->has_kbm && g->kbm.size == 12 &&
          g->kbm.map[4] == 2 && g->scale.n == 7 && strcmp(g->scale.name, "Just major") == 0);
    fw_free(text);
    // A patch without a tuning line: back to the standard.
    tu_engine_classic(&e, SR);
    CHECK(fw_tuning_global_spec()->a_hz == 440.0f && fw_tuning_global_ui()->standard);
    // Malformed tuning lines are skipped with a reason; the rest loads.
    char bad[256];
    snprintf(bad, sizeof bad, "fernwire-patch %d\nmodule 1 OUTPUT 0 0 \"O\"\ntuning 9999 0 0\ntuning_data x 1\n",
             FW_PATCH_VERSION);
    CHECK(fw_patch_load_text(&e, bad, &info) == 0 && info.skipped == 2);
    // A TUNING module's scale and mapping are data words: saved and loaded with it.
    tu_engine_empty(&e, SR);
    char mod[256];
    snprintf(mod, sizeof mod, "fernwire-patch %d\nmodule 1 TUNING 0 0 \"T\"\nparam 1 A 432\nparam 1 JI 1\n", FW_PATCH_VERSION);
    CHECK(fw_patch_load_text(&e, mod, NULL) == 0);
    FwTuningMod* tm = (FwTuningMod*)tu_mod(&e, "T");
    CHECK(tm != NULL);
    if (tm) {
        FwScale s19 = scale_of(k_19);
        FwKbm kb;
        char err[96];
        fw_kbm_parse(k_white, "white", &kb, err, sizeof err);
        fw_tuning_mod_set(tm, &s19, &kb);
        char* t2 = fw_patch_save_text(&e);
        tu_engine_empty(&e, SR);
        CHECK(t2 && fw_patch_load_text(&e, t2, NULL) == 0);
        fw_free(t2);
        FwTuningMod* tm2 = (FwTuningMod*)tu_mod(&e, "T");
        FwTuningSpec sp;
        CHECK(tm2 != NULL);
        if (tm2) {
            fw_tuning_mod_spec(tm2, &sp);
            CHECK(sp.scale.n == 19 && sp.has_kbm && sp.kbm.size == 12 && sp.a_hz == 432.0f && sp.adaptive);
        }
    }
    fw_engine_free(&e);
    reset_global();
}
