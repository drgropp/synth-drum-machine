// Milestone 7a null test: polyphony must not change how anything that
// existed before it sounds. Every built-in patch, the classic patch and
// every .fwp in patches/ and patches/mine/ is rendered (ECO and HIGH, a
// fixed MIDI scenario: overlapping notes, sustain, bend, wheel, drum notes,
// transport start) and the exact output bits are hashed. The hashes in
// tests/data/null_7a.txt were recorded with the code of commit 8602283
// (just before 7a); a render must match them bit for bit.
//
// FW_NULL_WRITE=1 rewrites the file (only ever at pre-7a code). A user
// patch whose text changed since the hash was recorded is reported, not
// failed (it is a different patch now).
//
// Milestone 8 (tuning) has its own reference, tests/data/null_8.txt, made
// the same way at commit 0a79bdc (just before 8) over every patch there was
// then, the poly ones too: 12-TET at A = 440 must sound exactly as before.
// FW_NULL8_WRITE=1 rewrites it (only ever at pre-8 code).
//
// Milestone 9 (FREE TIME, micro-timing, FREE recording): tests/data/null_9.txt,
// recorded at commit dd9e695 (just before 9). FW_NULL9_WRITE=1 rewrites it
// (only ever at pre-9 code).

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dsp/quality.h"
#include "engine/engine.h"
#include "engine/patch_file.h"
#include "midi/midi.h"
#include "test.h"
#include "tu_engine.h"

#define N7_SR 48000
#define N7_FRAMES 256
#define N7_TOTAL (N7_SR * 5 / 2)
#define N7_FILE "tests/data/null_7a.txt"
#define N7_MAX 64

static FwEngine g_n7;
static double g_n7_now;
static double n7_now(void) { return g_n7_now; }

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = (const unsigned char*)p;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
#define FNV0 14695981039346656037ull

static void n7_scenario(FwEngine* e) {
    const int d = FW_MIDI_SRC_DEVICE;
    fw_engine_send_at(e, d, 0.005, fw_midi_system(0xFA)); // Start (MIDI-synced clocks)
    fw_engine_send_at(e, d, 0.020, fw_midi_note_on(1, 48, 100));
    fw_engine_send_at(e, d, 0.030, fw_midi_note_on(1, 55, 90));
    fw_engine_send_at(e, d, 0.040, fw_midi_note_on(1, 60, 110));
    fw_engine_send_at(e, d, 0.050, fw_midi_note_on(1, 64, 70));
    fw_engine_send_at(e, d, 0.060, fw_midi_note_on(10, 36, 120));
    fw_engine_send_at(e, d, 0.200, fw_midi_cc(1, 1, 64));
    fw_engine_send_at(e, d, 0.300, fw_midi_note_off(1, 64));
    fw_engine_send_at(e, d, 0.350, fw_midi_cc(1, 64, 127)); // sustain down
    fw_engine_send_at(e, d, 0.400, fw_midi_note_off(1, 60));
    fw_engine_send_at(e, d, 0.450, fw_midi_bend(1, 0.4f));
    fw_engine_send_at(e, d, 0.500, fw_midi_note_on(10, 38, 100));
    fw_engine_send_at(e, d, 0.700, fw_midi_cc(1, 64, 0)); // sustain up
    fw_engine_send_at(e, d, 0.800, fw_midi_note_off(1, 55));
    fw_engine_send_at(e, d, 0.900, fw_midi_note_on(1, 67, 127));
    fw_engine_send_at(e, d, 1.000, fw_midi_note_on(10, 42, 80));
    fw_engine_send_at(e, d, 1.100, fw_midi_bend(1, 0.0f));
    fw_engine_send_at(e, d, 1.300, fw_midi_note_off(1, 48));
    fw_engine_send_at(e, d, 1.400, fw_midi_note_off(1, 67));
    fw_engine_send_at(e, d, 1.600, fw_midi_note_on(1, 72, 100));
    fw_engine_send_at(e, d, 1.650, fw_midi_note_on(1, 76, 100));
    fw_engine_send_at(e, d, 2.000, fw_midi_note_off(1, 72));
    fw_engine_send_at(e, d, 2.100, fw_midi_note_off(1, 76));
    fw_engine_send_at(e, d, 2.200, fw_midi_cc(1, 1, 0));
}

// Hash of one render; -1 in *ok if the patch didn't load.
static uint64_t n7_render(const char* text, const char* path, FwQuality q, int* ok) {
    fw_quality_set(q);
    tu_engine_empty(&g_n7, N7_SR);
    FwPatchLoadInfo info;
    *ok = (text ? fw_patch_load_text(&g_n7, text, &info) : fw_patch_load_file(&g_n7, path, &info)) == 0;
    g_n7.now = n7_now;
    g_n7_now = 0.0;
    tu_adopt(&g_n7);
    n7_scenario(&g_n7);
    float st[2 * N7_FRAMES];
    uint64_t h = FNV0;
    for (int pos = 0; pos < N7_TOTAL; pos += N7_FRAMES) {
        g_n7_now = (double)(pos + N7_FRAMES) / N7_SR;
        fw_engine_render(&g_n7, st, N7_FRAMES);
        h = fnv(h, st, sizeof st);
    }
    return h;
}

typedef struct {
    char name[300];
    const char* text;  // built-in, or NULL
    char path[256];    // file, or ""
    uint64_t text_hash;
} N7Patch;

static int n7_patches(N7Patch* p) {
    int n = 0;
    snprintf(p[n].name, sizeof p[n].name, "builtin:classic");
    p[n].text = fw_classic_patch_text, p[n].path[0] = '\0', ++n;
    for (int i = 0; i < fw_patch_builtin_count() && n < N7_MAX; ++i) {
        snprintf(p[n].name, sizeof p[n].name, "builtin:%s", fw_patch_builtin_name(i));
        for (char* c = p[n].name; *c; ++c)
            if (*c == ' ') *c = '_';
        p[n].text = fw_patch_builtin_text(i), p[n].path[0] = '\0', ++n;
    }
    const char* dirs[] = {"patches", "patches/mine"};
    for (int k = 0; k < 2; ++k) {
        DIR* d = opendir(dirs[k]);
        if (!d) continue;
        // (sorted below, so the order doesn't depend on the directory)
        struct dirent* de;
        while ((de = readdir(d)) && n < N7_MAX) {
            const size_t len = strlen(de->d_name);
            if (len < 5 || strcmp(de->d_name + len - 4, ".fwp") != 0) continue;
            snprintf(p[n].path, sizeof p[n].path, "%s/%s", dirs[k], de->d_name);
            snprintf(p[n].name, sizeof p[n].name, "file:%s", p[n].path);
            for (char* c = p[n].name; *c; ++c)
                if (*c == ' ') *c = '_';
            p[n].text = NULL, ++n;
        }
        closedir(d);
    }
    for (int i = 0; i < n; ++i) { // hash of the patch text itself
        if (p[i].text) {
            p[i].text_hash = fnv(FNV0, p[i].text, strlen(p[i].text));
            continue;
        }
        p[i].text_hash = 0;
        FILE* f = fopen(p[i].path, "rb");
        if (!f) continue;
        uint64_t h = FNV0;
        char buf[4096];
        size_t got;
        while ((got = fread(buf, 1, sizeof buf, f)) > 0) {
            for (size_t j = 0; j < got; ++j) // line endings ignored (git may rewrite them)
                if (buf[j] != '\r') h = fnv(h, &buf[j], 1);
        }
        fclose(f);
        p[i].text_hash = h;
    }
    return n;
}

static void null_run(const char* file, const char* write_env, const char* what, const char* header2, int min_builtins) {
    static N7Patch pt[N7_MAX];
    const int n = n7_patches(pt);
    const int write = getenv(write_env) != NULL;
    FILE* out = write ? fopen(file, "w") : NULL;
    if (write) {
        CHECK(out != NULL);
        if (!out) return;
        fprintf(out, "# Fernwire %s null reference: <name> <patch text hash> <ECO render hash> <HIGH render hash>\n", what);
        fprintf(out, "%s\n", header2);
    }
    // The reference, if reading.
    static char ref_name[N7_MAX][300];
    static uint64_t ref[N7_MAX][3];
    int n_ref = 0;
    if (!write) {
        FILE* f = fopen(file, "r");
        CHECK(f != NULL);
        if (!f) return;
        char line[512];
        while (fgets(line, sizeof line, f) && n_ref < N7_MAX) {
            if (line[0] == '#') continue;
            unsigned long long a, b, c;
            if (sscanf(line, "%299s %llx %llx %llx", ref_name[n_ref], &a, &b, &c) == 4) {
                ref[n_ref][0] = a, ref[n_ref][1] = b, ref[n_ref][2] = c;
                ++n_ref;
            }
        }
        fclose(f);
    }
    int same = 0, changed_text = 0, new_patch = 0, builtins_same = 0, builtins_ref = 0;
    for (int k = 0; k < n_ref; ++k) builtins_ref += strncmp(ref_name[k], "builtin:", 8) == 0;
    for (int i = 0; i < n; ++i) {
        int ok1, ok2;
        const uint64_t eco = n7_render(pt[i].text, pt[i].path[0] ? pt[i].path : NULL, FW_QUALITY_ECO, &ok1);
        const uint64_t high = n7_render(pt[i].text, pt[i].path[0] ? pt[i].path : NULL, FW_QUALITY_HIGH, &ok2);
        CHECK(ok1 && ok2);
        if (write) {
            int ok3;
            CHECK(n7_render(pt[i].text, pt[i].path[0] ? pt[i].path : NULL, FW_QUALITY_HIGH, &ok3) == high); // renders are repeatable
            fprintf(out, "%s %016llx %016llx %016llx\n", pt[i].name, (unsigned long long)pt[i].text_hash,
                    (unsigned long long)eco, (unsigned long long)high);
            continue;
        }
        int r = -1;
        for (int k = 0; k < n_ref; ++k)
            if (strcmp(ref_name[k], pt[i].name) == 0) r = k;
        if (r < 0) {
            ++new_patch; // a patch made after the reference: nothing to compare
            continue;
        }
        if (ref[r][0] != pt[i].text_hash) {
            printf("    %s: the patch itself changed since the reference (not compared)\n", pt[i].name);
            ++changed_text;
            continue;
        }
        const int match = ref[r][1] == eco && ref[r][2] == high;
        if (!match) printf("    %s: ECO %s, HIGH %s\n", pt[i].name, ref[r][1] == eco ? "same" : "DIFFERENT", ref[r][2] == high ? "same" : "DIFFERENT");
        CHECK(match);
        same += match;
        builtins_same += match && strncmp(pt[i].name, "builtin:", 8) == 0;
    }
    fw_quality_set(FW_QUALITY_HIGH);
    fw_engine_free(&g_n7);
    if (write) {
        fclose(out);
        printf("    wrote %s: %d patches\n", file, n);
        return;
    }
    printf("    %d of %d patches bit-identical to before %s at ECO and HIGH (%d changed since, %d new)\n", same, n, what,
           changed_text, new_patch);
    CHECK(builtins_ref >= min_builtins && builtins_same == builtins_ref); // every built-in from before
}

void test_null_7a(void) {
    null_run(N7_FILE, "FW_NULL_WRITE", "7a", "# Recorded at commit 8602283 (before polyphony). Do not regenerate after 7a.", 4);
}

void test_null_8(void) {
    null_run("tests/data/null_8.txt", "FW_NULL8_WRITE", "8",
             "# Recorded at commit 0a79bdc (before tuning). Do not regenerate after milestone 8.", 6);
}

void test_null_9(void) {
    null_run("tests/data/null_9.txt", "FW_NULL9_WRITE", "9",
             "# Recorded at commit dd9e695 (before FREE TIME). Do not regenerate after milestone 9.", 6);
}
