#include "engine/patch_file.h"

#include "dsp/tuning.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/alloc.h"
#include "engine/registry.h"

// ---------------------------------------------------------------- default

// The default patch (milestone 5): a working beat. A CLOCK drives a DRUM
// SEQ playing KICK, SNARE and HAT and a STEP SEQ playing a bass line
// through a QUANTIZER into the synth voice (VCO -> VCF -> VCA).
const char* const fw_default_patch_text =
    "fernwire-patch 2\n"
    "# Fernwire default patch: a working beat. CLOCK -> DRUM SEQ -> KICK, SNARE, HAT;\n"
    "# STEP SEQ -> QUANTIZER -> VCO -> VCF -> VCA. Press RUN on the CLOCK to stop/start.\n"
    "module 1 \"STEP SEQ\" 0 0 \"BASS SEQ\" seed=0x5E0\n"
    "module 2 QUANTIZER 26 0 \"QUANTIZER\"\n"
    "module 3 VCO 34 0 \"VCO\" seed=0xF3A11\n"
    "module 4 VCF 44 0 \"VCF\"\n"
    "module 5 ADSR 54 0 \"FILTER ENV\"\n"
    "module 6 ADSR 62 0 \"AMP ENV\"\n"
    "module 7 VCA 70 0 \"VCA\"\n"
    "module 8 CLOCK 0 1 \"CLOCK\"\n"
    "module 9 \"DRUM SEQ\" 8 1 \"DRUMS\" seed=0xD5E\n"
    "module 10 KICK 36 1 \"KICK\" seed=0xB00D\n"
    "module 11 SNARE 56 1 \"SNARE\" seed=0x5A7E\n"
    "module 12 HAT 66 1 \"HAT\" seed=0x4A7\n"
    "module 13 MIXER 76 1 \"DRUM MIX\"\n"
    "module 14 MIX 84 1 \"MIX\"\n"
    "module 15 OUTPUT 90 1 \"OUTPUT\"\n"
    "param 1 GATE 0.45\n"
    "param 1 SLIDE 0.07\n"
    "param 3 COARSE -24\n"
    "param 3 DRIFT 3\n"
    "param 4 CUTOFF 320\n"
    "param 4 RES 0.45\n"
    "param 4 \"CV AMT\" 0.5\n"
    "param 4 KEYTRK 0.5\n"
    "param 5 ATTACK 0.002\n"
    "param 5 DECAY 0.22\n"
    "param 5 SUSTAIN 0.1\n"
    "param 5 RELEASE 0.2\n"
    "param 6 ATTACK 0.003\n"
    "param 6 DECAY 0.3\n"
    "param 6 SUSTAIN 0.6\n"
    "param 6 RELEASE 0.12\n"
    "param 7 \"VEL AMT\" 0.3\n"
    "param 8 RUN 1\n"
    "param 8 BPM 124\n"
    "param 9 SWING 0.56\n"
    "param 11 LEVEL 0.75\n"
    "param 12 LEVEL 0.55\n"
    "param 13 \"LEVEL 1\" 1\n"
    "param 13 \"LEVEL 2\" 1\n"
    "param 13 \"LEVEL 3\" 0.8\n"
    "param 14 SYNTH 0.8\n"
    "param 14 KICK 1\n"
    "data 1 0 000641C0 00064040 000642CC 000640C0 000640C7 00064040 000640C0 000640C5\n"
    "data 1 8 000641C0 00064040 000642CC 000640C7 000640C4 00064040 000640C2 000644C0\n"
    "data 1 16 000641C0 00064040 00064043 000640CC 000642CA 000640C7 00064040 000641C5\n"
    "data 1 24 000640C0 000320CC 00064040 000642C7 000640C5 00064043 000648C2 000640BB\n"
    "data 1 32 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 1 40 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 1 48 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 1 56 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 9 0 00011111 00001010 04441555 00004000 00000000 00000000 01015911 10109010\n"
    "data 9 8 04443FFF 40004000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 9 16 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 9 24 0000640F 0000640F 0000640F 0000640F 0000640F 0000640F\n"
    "cable 8 16th 1 clock\n"
    "cable 8 reset 1 reset\n"
    "cable 8 16th 9 clock\n"
    "cable 8 reset 9 reset\n"
    "cable 1 pitch 2 in\n"
    "cable 2 out 3 pitch\n"
    "cable 1 gate 3 gate\n"
    "cable 2 out 4 pitch\n"
    "cable 3 saw 4 in\n"
    "cable 1 gate 5 gate\n"
    "cable 1 trig 5 trig\n"
    "cable 1 gate 6 gate\n"
    "cable 1 trig 6 trig\n"
    "cable 5 env 4 cv\n"
    "cable 4 lp 7 in\n"
    "cable 6 env 7 cv\n"
    "cable 1 accent 7 vel\n"
    "cable 9 trig1 10 trig\n"
    "cable 9 acc1 10 accent\n"
    "cable 9 trig2 11 trig\n"
    "cable 9 acc2 11 accent\n"
    "cable 9 trig3 12 closed\n"
    "cable 9 acc3 12 accent\n"
    "cable 9 trig4 12 open\n"
    "cable 11 out 13 in1\n"
    "cable 12 out 13 in2\n"
    "cable 7 out 13 in3\n"
    "cable 13 out 14 synth\n"
    "cable 10 out 14 kick\n"
    "cable 14 out 15 l\n";

// The hard-wired patch of milestones 1-3, as a patch. Seeds keep the old
// random streams (oscillator drift, noise, kick), so it sounds the same to
// the sample. Positions are the old panel layout (row 1 moved right in
// milestone 5, when the CLOCK panel grew to 8 HP). Kept for the tests.
const char* const fw_classic_patch_text =
    "fernwire-patch 2\n"
    "# Fernwire default patch: saw bass/lead + kick\n"
    "module 1 MIDI-CV 0 0 \"KEYBOARD\"\n"
    "module 2 VCO 8 0 \"VCO\" seed=0xF3A11\n"
    "module 3 NOISE 18 0 \"NOISE\" seed=0x5EED\n"
    "module 4 MIXER 22 0 \"MIXER\"\n"
    "module 5 ADSR 40 0 \"FILTER ENV\"\n"
    "module 6 ADSR 48 0 \"AMP ENV\"\n"
    "module 7 VCF 30 0 \"VCF\"\n"
    "module 8 VCA 56 0 \"VCA\"\n"
    "module 9 CLOCK 0 1 \"CLOCK\"\n"
    "module 10 MIDI-TRIG 8 1 \"KICK NOTE\"\n"
    "module 11 KICK 14 1 \"KICK\" seed=0xB00D\n"
    "module 12 MIX 34 1 \"MIX\"\n"
    "module 13 OUTPUT 40 1 \"OUTPUT\"\n"
    "param 4 \"LEVEL 1\" 0.8\n"
    "param 7 CUTOFF 400\n"
    "param 7 RES 0.35\n"
    "param 7 \"CV AMT\" 0.45\n"
    "param 7 KEYTRK 0.5\n"
    "param 5 ATTACK 0.002\n"
    "param 5 DECAY 0.35\n"
    "param 5 SUSTAIN 0.15\n"
    "param 5 RELEASE 0.35\n"
    "param 6 ATTACK 0.003\n"
    "param 6 DECAY 0.5\n"
    "param 6 SUSTAIN 0.7\n"
    "param 6 RELEASE 0.3\n"
    "cable 1 pitch 2 pitch\n"
    "cable 1 gate 2 gate\n"
    "cable 1 pitch 7 pitch\n"
    "cable 1 vel 8 vel\n"
    "cable 1 mod 7 mod\n"
    "cable 2 saw 4 in1\n"
    "cable 2 pulse 4 in2\n"
    "cable 2 tri 4 in3\n"
    "cable 3 white 4 in4\n"
    "cable 4 out 7 in\n"
    "cable 1 gate 5 gate\n"
    "cable 1 retrig 5 trig\n"
    "cable 1 gate 6 gate\n"
    "cable 1 retrig 6 trig\n"
    "cable 5 env 7 cv\n"
    "cable 7 lp 8 in\n"
    "cable 6 env 8 cv\n"
    "cable 8 out 12 synth\n"
    "cable 9 clock 10 trig\n"
    "cable 9 accent 10 accent\n"
    "cable 10 trig 11 trig\n"
    "cable 10 accent 11 accent\n"
    "cable 11 out 12 kick\n"
    "cable 12 out 13 l\n";

// Milestone 6a's demo: the classic sync lead. A MASTER VCO's saw hard-syncs
// a SLAVE VCO an octave up whose pitch an LFO sweeps (the master sets the
// note, the slave's sweep the screaming timbre), into the LADDER with
// resonance and drive, into a VCA. Played from MIDI or the computer keys.
const char* const fw_sync_lead_patch_text =
    "fernwire-patch 3\n"
    "# Sync lead: MASTER VCO saw -> SLAVE VCO hard sync, its pitch swept by an LFO,\n"
    "# -> LADDER (resonance, drive) -> VCA. Play it from MIDI or the computer keys.\n"
    "play SYNTH\n"
    "module 1 MIDI-CV 0 0 \"KEYBOARD\"\n"
    "module 2 VCO 8 0 \"MASTER\" seed=0x5A17\n"
    "module 3 LFO 18 0 \"SWEEP\" seed=0x5EEB\n"
    "module 4 VCO 26 0 \"SLAVE\" seed=0x5A18\n"
    "module 5 LADDER 36 0 \"LADDER\" seed=0x1AD5\n"
    "module 6 ADSR 46 0 \"FILTER ENV\"\n"
    "module 7 ADSR 54 0 \"AMP ENV\"\n"
    "module 8 VCA 62 0 \"VCA\" seed=0x7CA5\n"
    "module 9 OUTPUT 0 1 \"OUTPUT\"\n"
    "param 1 GLIDE 0.03\n"
    "param 3 RATE 0.35\n"
    "param 3 SHAPE 1\n"
    "param 4 COARSE 12\n"
    "param 4 FM 0.25\n"
    "param 5 CUTOFF 700\n"
    "param 5 RES 0.62\n"
    "param 5 DRIVE 0.35\n"
    "param 5 BASS 1\n"
    "param 5 \"CV AMT\" 0.4\n"
    "param 5 KEYTRK 0.5\n"
    "param 6 ATTACK 0.002\n"
    "param 6 DECAY 0.45\n"
    "param 6 SUSTAIN 0.35\n"
    "param 6 RELEASE 0.3\n"
    "param 7 ATTACK 0.003\n"
    "param 7 DECAY 0.3\n"
    "param 7 SUSTAIN 0.8\n"
    "param 7 RELEASE 0.25\n"
    "param 8 \"VEL AMT\" 0.4\n"
    "param 9 LEVEL 0.75\n"
    "cable 1 pitch 2 pitch\n"
    "cable 1 gate 2 gate\n"
    "cable 1 pitch 4 pitch\n"
    "cable 1 gate 4 gate\n"
    "cable 2 saw 4 sync\n"
    "cable 3 out 4 fm\n"
    "cable 4 saw 5 in\n"
    "cable 1 pitch 5 pitch\n"
    "cable 6 env 5 cv\n"
    "cable 1 gate 6 gate\n"
    "cable 1 retrig 6 trig\n"
    "cable 1 gate 7 gate\n"
    "cable 1 retrig 7 trig\n"
    "cable 5 out 8 in\n"
    "cable 7 env 8 cv\n"
    "cable 1 vel 8 vel\n"
    "cable 8 out 9 l\n";

// ---------------------------------------------------------------- parsing

#define MAX_TOK 16 // a data line: "data", id, first, 8 words

// Split a line into tokens (quoted tokens keep their spaces; '#' outside
// quotes ends the line). Modifies the line. Returns the token count, -1 if
// a quote is not closed.
static int tokenize(char* s, char** tok) {
    int n = 0;
    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
        if (!*s || *s == '#') return n;
        if (n == MAX_TOK) return n; // extra tokens: ignored
        if (*s == '"') {
            char* end = strchr(s + 1, '"');
            if (!end) return -1;
            *end = '\0';
            tok[n++] = s + 1;
            s = end + 1;
            continue;
        }
        tok[n++] = s;
        while (*s && *s != ' ' && *s != '\t' && *s != '\r') ++s;
        if (*s) *s++ = '\0';
    }
}

static int parse_int(const char* s, long lo, long hi, int* out) {
    char* end;
    errno = 0;
    const long v = strtol(s, &end, 0);
    if (end == s || *end || errno || v < lo || v > hi) return -1;
    *out = (int)v;
    return 0;
}

static int parse_float(const char* s, float* out) {
    char* end;
    const float v = strtof(s, &end);
    if (end == s || *end || !isfinite(v)) return -1;
    *out = v;
    return 0;
}

static void skip(FwPatchLoadInfo* info, int line, const char* fmt, ...) {
    ++info->skipped;
    if (info->first_bad) return;
    info->first_bad = line;
    va_list ap;
    va_start(ap, fmt);
    char msg[128];
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    snprintf(info->problem, sizeof info->problem, "line %d: %s", line, msg);
}

static int is_blank(const char* s) {
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    return !*s || *s == '#';
}

// Calls fn for every line: (line number, tokens). Returns 0, -1 (no memory).
typedef void (*LineFn)(void* ctx, int line, char** tok, int n, int bad_quote);
static int for_lines(const char* text, LineFn fn, void* ctx) {
    const size_t len = strlen(text);
    char* buf = fw_alloc(len + 1);
    if (!buf) return -1;
    memcpy(buf, text, len + 1);
    int line = 0;
    for (char* s = buf; s;) {
        char* nl = strchr(s, '\n');
        if (nl) *nl = '\0';
        ++line;
        if (!is_blank(s)) {
            char* tok[MAX_TOK];
            const int n = tokenize(s, tok);
            fn(ctx, line, tok, n < 0 ? 0 : n, n < 0);
        }
        s = nl ? nl + 1 : NULL;
    }
    fw_free(buf);
    return 0;
}

typedef struct {
    FwEngine* e;
    FwPatchLoadInfo* info;
    int pass;
    int recognised; // header or module lines seen
    // The global tuning (milestone 8): "tuning" and "tuning_data" lines.
    int has_tuning;
    float tun_a;
    int tun_root, tun_ji;
    uint32_t tun_words[FW_TUNING_WORDS];
} LoadCtx;

static void line_pass1(void* vctx, int line, char** tok, int n, int bad_quote) {
    LoadCtx* c = vctx;
    (void)line;
    if (bad_quote || n < 1) return;
    if (strcmp(tok[0], "fernwire-patch") == 0 && n >= 2) {
        int v;
        if (parse_int(tok[1], 1, 1000000, &v) == 0) {
            c->info->version = v;
            ++c->recognised;
        }
    } else if (strcmp(tok[0], "module") == 0 && n >= 5) {
        ++c->recognised;
    }
}

static FwNode* node_or_skip(LoadCtx* c, int line, const char* id_tok) {
    int id;
    if (parse_int(id_tok, 1, 0x3FFFFFFF, &id) != 0) {
        skip(c->info, line, "bad module id \"%s\"", id_tok);
        return NULL;
    }
    FwNode* nd = fw_graph_node(&c->e->graph, id);
    if (!nd) skip(c->info, line, "no module %d", id);
    return nd;
}

static void do_module(LoadCtx* c, int line, char** tok, int n) {
    int id;
    float x, y;
    if (n < 5 || parse_int(tok[1], 1, 0x3FFFFFFF, &id) != 0 || parse_float(tok[3], &x) != 0 ||
        parse_float(tok[4], &y) != 0) {
        skip(c->info, line, "malformed module line");
        return;
    }
    if (!fw_registry_find(tok[2])) {
        skip(c->info, line, "unknown module type \"%s\"", tok[2]);
        return;
    }
    if (fw_graph_node(&c->e->graph, id)) {
        skip(c->info, line, "module id %d used twice", id);
        return;
    }
    const char* label = n >= 6 && strncmp(tok[5], "seed=", 5) != 0 ? tok[5] : NULL;
    uint32_t seed = 0;
    for (int k = 5; k < n; ++k)
        if (strncmp(tok[k], "seed=", 5) == 0) seed = (uint32_t)strtoul(tok[k] + 5, NULL, 0);
    if (fw_graph_add(&c->e->graph, tok[2], label, x, y, id, seed) < 0) {
        skip(c->info, line, "could not create module %d", id);
        return;
    }
    ++c->info->modules;
}

static void do_param(LoadCtx* c, int line, char** tok, int n) {
    if (n < 4) {
        skip(c->info, line, "malformed param line");
        return;
    }
    FwNode* nd = node_or_skip(c, line, tok[1]);
    if (!nd) return;
    const int pi = fw_find_param(nd->m, tok[2]);
    float v;
    if (pi < 0) {
        skip(c->info, line, "%s has no param \"%s\"", nd->label, tok[2]);
        return;
    }
    if (parse_float(tok[3], &v) != 0) {
        skip(c->info, line, "bad value \"%s\"", tok[3]);
        return;
    }
    fw_param_set_value(&nd->m->params[pi], v); // clamps to the knob's range
    fw_param_snap(&nd->m->params[pi]);         // a new module: no glide from the default
    ++c->info->params;
}

static void do_cable(LoadCtx* c, int line, char** tok, int n) {
    if (n < 5) {
        skip(c->info, line, "malformed cable line");
        return;
    }
    FwNode* s = node_or_skip(c, line, tok[1]);
    if (!s) return;
    FwNode* d = node_or_skip(c, line, tok[3]);
    if (!d) return;
    const int out = fw_find_output(s->m, tok[2]), in = fw_find_input(d->m, tok[4]);
    if (out < 0 || in < 0) {
        skip(c->info, line, out < 0 ? "%s has no output \"%s\"" : "%s has no input \"%s\"",
             out < 0 ? s->label : d->label, out < 0 ? tok[2] : tok[4]);
        return;
    }
    if (fw_graph_cable_into(&c->e->graph, d->id, in)) {
        skip(c->info, line, "input %s/%s already has a cable", d->label, tok[4]);
        return;
    }
    fw_graph_connect(&c->e->graph, s->id, out, d->id, in);
    ++c->info->cables;
}

// data <id> <first> <word> <word> ...   (hex words: patterns, scales)
static void do_data(LoadCtx* c, int line, char** tok, int n) {
    int first;
    if (n < 4 || parse_int(tok[2], 0, 1 << 20, &first) != 0) {
        skip(c->info, line, "malformed data line");
        return;
    }
    FwNode* nd = node_or_skip(c, line, tok[1]);
    if (!nd) return;
    for (int k = 3; k < n; ++k) {
        char* end = NULL;
        const unsigned long v = strtoul(tok[k], &end, 16);
        const int idx = first + k - 3;
        if (!end || *end || idx >= fw_data_count(nd->m)) {
            skip(c->info, line, idx >= fw_data_count(nd->m) ? "%s has no data word %d" : "bad data word \"%s\"",
                 idx >= fw_data_count(nd->m) ? nd->label : tok[k], idx);
            return;
        }
        fw_data_set(nd->m, idx, (uint32_t)v);
    }
}

static void do_map(LoadCtx* c, int line, char** tok, int n) {
    int ch, cc;
    if (n < 5 || parse_int(tok[1], 1, 16, &ch) != 0 || parse_int(tok[2], 0, 127, &cc) != 0) {
        skip(c->info, line, "malformed map line");
        return;
    }
    if (strcmp(tok[3], "play") == 0) { // the PLAY buttons
        const int which = strcmp(tok[4], "NEXT") == 0 ? FW_LEARN_PLAY_NEXT : strcmp(tok[4], "PREV") == 0 ? FW_LEARN_PLAY_PREV : -1;
        if (which < 0 || fw_learn_set(&c->e->router.learn, FW_LEARN_ID_PLAY, which, ch, cc) != 0) {
            skip(c->info, line, "can't map play/%s", tok[4]);
            return;
        }
        ++c->info->maps;
        return;
    }
    FwNode* nd = node_or_skip(c, line, tok[3]);
    if (!nd) return;
    const int pi = fw_find_param(nd->m, tok[4]);
    if (pi < 0 || fw_learn_set(&c->e->router.learn, nd->id, pi, ch, cc) != 0) {
        skip(c->info, line, "can't map %s/%s", nd->label, tok[4]);
        return;
    }
    ++c->info->maps;
}

// tuning <A Hz> <root 0..11> <JI 0/1>
static void do_tuning(LoadCtx* c, int line, char** tok, int n) {
    int root, ji;
    char* end = NULL;
    const double a = n >= 2 ? strtod(tok[1], &end) : 0.0;
    if (n < 4 || !end || *end || !(a >= FW_TUNING_A_MIN && a <= FW_TUNING_A_MAX) || parse_int(tok[2], 0, 11, &root) != 0 ||
        parse_int(tok[3], 0, 1, &ji) != 0) {
        skip(c->info, line, "malformed tuning line");
        return;
    }
    c->has_tuning = 1;
    c->tun_a = (float)a, c->tun_root = root, c->tun_ji = ji;
}

// tuning_data <first word> <hex words...> (the scale and key mapping, dsp/tuning.h)
static void do_tuning_data(LoadCtx* c, int line, char** tok, int n) {
    int first;
    if (n < 3 || parse_int(tok[1], 0, FW_TUNING_WORDS - 1, &first) != 0) {
        skip(c->info, line, "malformed tuning_data line");
        return;
    }
    for (int k = 2; k < n; ++k) {
        char* end = NULL;
        const unsigned long v = strtoul(tok[k], &end, 16);
        const int idx = first + k - 2;
        if (!end || *end || idx >= FW_TUNING_WORDS) {
            skip(c->info, line, "bad tuning_data word \"%s\"", tok[k]);
            return;
        }
        c->tun_words[idx] = (uint32_t)v;
    }
}

static void do_play(LoadCtx* c, int line, char** tok, int n) {
    const FwModuleType* t = n >= 2 ? fw_instrument_find(tok[1]) : NULL;
    if (!t) {
        skip(c->info, line, "unknown instrument \"%s\"", n >= 2 ? tok[1] : "");
        return;
    }
    fw_midi_router_set_play(&c->e->router, t->cls);
}

static void line_pass2(void* vctx, int line, char** tok, int n, int bad_quote) {
    LoadCtx* c = vctx;
    if (bad_quote) {
        if (c->pass == 2) skip(c->info, line, "unclosed quote");
        return;
    }
    const char* k = tok[0];
    if (c->pass == 2) { // modules first, so other lines may refer to any of them
        if (strcmp(k, "module") == 0) do_module(c, line, tok, n);
        else if (strcmp(k, "fernwire-patch") != 0 && strcmp(k, "param") != 0 && strcmp(k, "cable") != 0 &&
                 strcmp(k, "map") != 0 && strcmp(k, "data") != 0 && strcmp(k, "play") != 0 &&
                 strcmp(k, "tuning") != 0 && strcmp(k, "tuning_data") != 0)
            skip(c->info, line, "unknown line \"%s\"", k);
        return;
    }
    if (strcmp(k, "param") == 0) do_param(c, line, tok, n);
    else if (strcmp(k, "cable") == 0) do_cable(c, line, tok, n);
    else if (strcmp(k, "map") == 0) do_map(c, line, tok, n);
    else if (strcmp(k, "data") == 0) do_data(c, line, tok, n);
    else if (strcmp(k, "play") == 0) do_play(c, line, tok, n);
    else if (strcmp(k, "tuning") == 0) do_tuning(c, line, tok, n);
    else if (strcmp(k, "tuning_data") == 0) do_tuning_data(c, line, tok, n);
}

int fw_patch_load_text(FwEngine* e, const char* text, FwPatchLoadInfo* info) {
    FwPatchLoadInfo dummy;
    if (!info) info = &dummy;
    memset(info, 0, sizeof *info);
    if (!text) return -1;
    LoadCtx c;
    memset(&c, 0, sizeof c);
    c.e = e, c.info = info, c.pass = 1;
    if (for_lines(text, line_pass1, &c) != 0 || c.recognised == 0) {
        snprintf(info->problem, sizeof info->problem, "not a Fernwire patch");
        return -1;
    }
    const int had_patch = e->graph.seq > 0;
    fw_graph_clear(&e->graph);
    fw_learn_cancel(&e->router.learn);
    fw_learn_clear_all(&e->router.learn);
    fw_midi_router_set_play(&e->router, NULL); // SYNTH unless the patch says otherwise
    c.pass = 2;
    for_lines(text, line_pass2, &c);
    if (info->version < 3) // made before the ANALOG knobs: keep it exact
        for (int i = 0; i < e->graph.n_nodes; ++i) {
            FwModule* m = e->graph.node[i]->m;
            for (int k = 0; m && k < m->cls->n_params; ++k)
                if (strcmp(m->cls->params[k].name, "ANALOG") == 0) {
                    fw_param_set_value(&m->params[k], 0.0f);
                    fw_param_snap(&m->params[k]);
                }
        }
    c.pass = 3;
    for_lines(text, line_pass2, &c);
    // The global tuning: the patch's, else 12-TET at A = 440 (every patch
    // from before milestone 8).
    FwTuningSpec ts;
    fw_tuning_spec_default(&ts);
    if (c.has_tuning) {
        FwScale sc;
        FwKbm kb;
        int hk;
        if (fw_tuning_from_words(c.tun_words, &sc, &hk, &kb) == 0) {
            ts.scale = sc, ts.has_kbm = hk;
            if (hk) ts.kbm = kb;
        } else {
            skip(c.info, 0, "the tuning's scale is unreadable: 12-TET instead");
        }
        ts.a_hz = c.tun_a, ts.root = c.tun_root, ts.adaptive = c.tun_ji;
    }
    fw_tuning_set_global(&ts);
    if (info->version > FW_PATCH_VERSION && !info->first_bad)
        snprintf(info->problem, sizeof info->problem, "made by a newer Fernwire (version %d)", info->version);
    fw_graph_commit(&e->graph, had_patch);
    return 0;
}

int fw_patch_load_file(FwEngine* e, const char* path, FwPatchLoadInfo* info) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        if (info) {
            memset(info, 0, sizeof *info);
            snprintf(info->problem, sizeof info->problem, "can't open %s", path);
        }
        return -1;
    }
    size_t cap = 4096, len = 0;
    char* buf = fw_alloc(cap);
    while (buf) {
        if (len + 1 >= cap) {
            if (cap > (8u << 20)) break; // 8 MB: not a patch
            char* bigger = fw_alloc(cap * 2);
            if (bigger) memcpy(bigger, buf, len);
            fw_free(buf);
            buf = bigger;
            cap *= 2;
            continue;
        }
        const size_t got = fread(buf + len, 1, cap - 1 - len, f);
        if (got == 0) break;
        len += got;
    }
    fclose(f);
    if (!buf) return -1;
    buf[len] = '\0';
    const int r = fw_patch_load_text(e, buf, info);
    fw_free(buf);
    return r;
}

int fw_patch_load_default(FwEngine* e) { return fw_patch_load_text(e, fw_default_patch_text, NULL); }
// patches/keys-and-drums.fwp, compacted like the default (comments and
// knobs at their default value dropped): the M5 beat with the bass voice
// played by a MIDI keyboard (MIDI-CV pitch / gate / retrig / vel) and the
// drums still run by the drum sequencer. The bass sequencer and quantizer
// stay in the rack, clocked but not patched to the voice.
const char* const fw_keys_drums_patch_text =
    "fernwire-patch 2\n"
    "module 1 \"STEP SEQ\" 0 0 \"BASS SEQ\" seed=0x5E0\n"
    "module 2 QUANTIZER 26 0 \"QUANTIZER\"\n"
    "module 3 VCO 34 0 \"VCO\" seed=0xF3A11\n"
    "module 4 VCF 44 0 \"VCF\"\n"
    "module 5 ADSR 54 0 \"FILTER ENV\"\n"
    "module 6 ADSR 62 0 \"AMP ENV\"\n"
    "module 7 VCA 70 0 \"VCA\"\n"
    "module 8 CLOCK 0 1 \"CLOCK\"\n"
    "module 9 \"DRUM SEQ\" 8 1 \"DRUMS\" seed=0xD5E\n"
    "module 10 KICK 36 1 \"KICK\" seed=0xB00D\n"
    "module 11 SNARE 56 1 \"SNARE\" seed=0x5A7E\n"
    "module 12 HAT 66 1 \"HAT\" seed=0x4A7\n"
    "module 13 MIXER 76 1 \"DRUM MIX\"\n"
    "module 14 MIX 84 1 \"MIX\"\n"
    "module 15 OUTPUT 90 1 \"OUTPUT\"\n"
    "module 21 MIDI-CV 76 0 \"MIDI-CV\"\n"
    "module 22 MIXER 84 0 \"MIXER\"\n"
    "param 1 \"GATE\" 0.45\n"
    "param 1 \"SLIDE\" 0.07\n"
    "data 1 0 000641C0 00064040 000642CC 000640C0 000640C7 00064040 000640C0 000640C5\n"
    "data 1 8 000641C0 00064040 000642CC 000640C7 000640C4 00064040 000640C2 000644C0\n"
    "data 1 16 000641C0 00064040 00064043 000640CC 000642CA 000640C7 00064040 000641C5\n"
    "data 1 24 000640C0 000320CC 00064040 000642C7 000640C5 00064043 000648C2 000640BB\n"
    "data 1 32 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 1 40 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 1 48 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 1 56 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0 000640C0\n"
    "data 2 0 00000007 44960000 00000000 43480000 43C80000 43FA0000 442F0000 44610000\n"
    "data 2 8 44898000 00000000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 2 16 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 2 24 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 2 32 00000000 00000000 6F6A616D 00000072 00000000 00000000 00000000 00000000\n"
    "data 2 40 00000000 00000000\n"
    "param 3 \"COARSE\" -24\n"
    "param 3 \"FINE\" -7.62939e-06\n"
    "param 4 \"CUTOFF\" 320\n"
    "param 4 \"RES\" 0.45\n"
    "param 4 \"CV AMT\" 0.5\n"
    "param 4 \"KEYTRK\" 0.5\n"
    "param 5 \"ATTACK\" 0.002\n"
    "param 5 \"DECAY\" 0.22\n"
    "param 5 \"SUSTAIN\" 0.1\n"
    "param 5 \"RELEASE\" 0.2\n"
    "param 6 \"ATTACK\" 0.003\n"
    "param 6 \"DECAY\" 0.3\n"
    "param 6 \"SUSTAIN\" 0.6\n"
    "param 6 \"RELEASE\" 0.12\n"
    "param 7 \"VEL AMT\" 0.3\n"
    "param 9 \"SWING\" 0.56\n"
    "data 9 0 00011111 00001010 04441555 00004000 00000000 00000000 01015911 10109010\n"
    "data 9 8 04443FFF 40004000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 9 16 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000\n"
    "data 9 24 0000640F 0000640F 0000640F 0000640F 0000640F 0000640F\n"
    "param 11 \"TUNE\" 121.211\n"
    "param 11 \"LEVEL\" 0.75\n"
    "param 12 \"LEVEL\" 0.55\n"
    "param 13 \"LEVEL 2\" 1\n"
    "param 13 \"LEVEL 3\" 0.8\n"
    "param 14 \"SYNTH\" 0.8\n"
    "param 22 \"LEVEL 1\" 0.163658\n"
    "param 22 \"LEVEL 2\" 0.190413\n"
    "cable 8 16th 1 clock\n"
    "cable 8 reset 1 reset\n"
    "cable 1 pitch 2 in\n"
    "cable 21 pitch 3 pitch\n"
    "cable 21 gate 3 gate\n"
    "cable 3 saw 4 in\n"
    "cable 5 env 4 cv\n"
    "cable 21 pitch 4 pitch\n"
    "cable 21 gate 5 gate\n"
    "cable 21 retrig 5 trig\n"
    "cable 21 gate 6 gate\n"
    "cable 21 retrig 6 trig\n"
    "cable 4 lp 7 in\n"
    "cable 6 env 7 cv\n"
    "cable 21 vel 7 vel\n"
    "cable 8 16th 9 clock\n"
    "cable 8 reset 9 reset\n"
    "cable 9 trig1 10 trig\n"
    "cable 9 acc1 10 accent\n"
    "cable 9 trig2 11 trig\n"
    "cable 9 acc2 11 accent\n"
    "cable 9 trig3 12 closed\n"
    "cable 9 trig4 12 open\n"
    "cable 9 acc3 12 accent\n"
    "cable 11 out 13 in1\n"
    "cable 12 out 13 in2\n"
    "cable 7 out 13 in3\n"
    "cable 13 out 14 synth\n"
    "cable 10 out 14 kick\n"
    "cable 22 out 15 l\n"
    "cable 14 out 22 in2\n";

// Milestone 7a: polyphony. POLY PAD: MIDI-CV with 8 voices -> two VCOs
// detuned +/-7 cents (each voice its own analog part) -> MIXER (POLY: voice
// by voice) -> LADDER -> ADSR / VCA per voice -> POLY SUM (voices across the
// stereo field) -> CHORUS -> REVERB.
const char* const fw_poly_pad_patch_text =
    "fernwire-patch 3\n"
    "# Poly pad: MIDI-CV (8 voices) -> VCO x2 detuned -> MIXER (POLY) -> LADDER\n"
    "# -> ADSR / VCA per voice -> POLY SUM -> CHORUS -> REVERB. Play chords.\n"
    "play SYNTH\n"
    "module 1 MIDI-CV 0 0 \"KEYBOARD\"\n"
    "module 2 VCO 8 0 \"VCO A\" seed=0x7A01\n"
    "module 3 VCO 18 0 \"VCO B\" seed=0x7A02\n"
    "module 4 MIXER 28 0 \"VOICE MIX\" seed=0x7A03\n"
    "module 5 LADDER 36 0 \"LADDER\" seed=0x7A04\n"
    "module 6 ADSR 46 0 \"FILTER ENV\"\n"
    "module 7 ADSR 54 0 \"AMP ENV\"\n"
    "module 8 VCA 62 0 \"VCA\" seed=0x7A05\n"
    "module 9 \"POLY SUM\" 0 1 \"POLY SUM\"\n"
    "module 10 CHORUS 8 1 \"CHORUS\" seed=0x7A06\n"
    "module 11 REVERB 16 1 \"REVERB\"\n"
    "module 12 OUTPUT 28 1 \"OUTPUT\"\n"
    "param 1 CHANNELS 8\n"
    "param 2 FINE -7\n"
    "param 2 ANALOG 0.35\n"
    "param 3 FINE 7\n"
    "param 3 ANALOG 0.35\n"
    "param 4 \"LEVEL 1\" 0.7\n"
    "param 4 \"LEVEL 2\" 0.7\n"
    "param 4 MODE 1\n"
    "param 5 CUTOFF 650\n"
    "param 5 RES 0.22\n"
    "param 5 DRIVE 0.15\n"
    "param 5 \"CV AMT\" 0.45\n"
    "param 5 KEYTRK 0.4\n"
    "param 6 ATTACK 0.6\n"
    "param 6 DECAY 1.8\n"
    "param 6 SUSTAIN 0.45\n"
    "param 6 RELEASE 1.6\n"
    "param 7 ATTACK 0.35\n"
    "param 7 DECAY 1\n"
    "param 7 SUSTAIN 0.85\n"
    "param 7 RELEASE 1.8\n"
    "param 8 \"VEL AMT\" 0.3\n"
    "param 9 LEVEL 0.5\n"
    "param 9 SPREAD 0.7\n"
    "param 10 RATE 0.35\n"
    "param 10 DEPTH 0.6\n"
    "param 10 MIX 0.5\n"
    "param 11 SIZE 0.7\n"
    "param 11 DECAY 4\n"
    "param 11 MIX 0.3\n"
    "param 12 LEVEL 0.75\n"
    "cable 1 pitch 2 pitch\n"
    "cable 1 gate 2 gate\n"
    "cable 1 pitch 3 pitch\n"
    "cable 1 gate 3 gate\n"
    "cable 2 saw 4 in1\n"
    "cable 3 saw 4 in2\n"
    "cable 4 out 5 in\n"
    "cable 1 pitch 5 pitch\n"
    "cable 6 env 5 cv\n"
    "cable 1 gate 6 gate\n"
    "cable 1 retrig 6 trig\n"
    "cable 1 gate 7 gate\n"
    "cable 1 retrig 7 trig\n"
    "cable 5 out 8 in\n"
    "cable 7 env 8 cv\n"
    "cable 1 vel 8 vel\n"
    "cable 8 out 9 in\n"
    "cable 9 l 10 l\n"
    "cable 9 r 10 r\n"
    "cable 10 l 11 l\n"
    "cable 10 r 11 r\n"
    "cable 11 l 12 l\n"
    "cable 11 r 12 r\n";

// UNISON LEAD: one note, 7 voices stacked on it (MIDI-CV UNISON), spread
// over +/-18 cents and across the stereo field -> VCO -> LADDER -> VCA:
// the big detuned-saw lead.
const char* const fw_unison_lead_patch_text =
    "fernwire-patch 3\n"
    "# Unison lead: 1 note x 7 unison voices (DETUNE, SPREAD) -> VCO -> LADDER\n"
    "# -> VCA -> POLY SUM (each voice placed by MIDI-CV's pan) -> OUTPUT.\n"
    "play SYNTH\n"
    "module 1 MIDI-CV 0 0 \"KEYBOARD\"\n"
    "module 2 VCO 8 0 \"VCO\" seed=0x7B01\n"
    "module 3 LADDER 18 0 \"LADDER\" seed=0x7B02\n"
    "module 4 ADSR 28 0 \"FILTER ENV\"\n"
    "module 5 ADSR 36 0 \"AMP ENV\"\n"
    "module 6 VCA 44 0 \"VCA\" seed=0x7B03\n"
    "module 7 \"POLY SUM\" 50 0 \"POLY SUM\"\n"
    "module 8 OUTPUT 58 0 \"OUTPUT\"\n"
    "param 1 GLIDE 0.04\n"
    "param 1 CHANNELS 7\n"
    "param 1 UNISON 7\n"
    "param 1 DETUNE 18\n"
    "param 1 SPREAD 0.85\n"
    "param 2 ANALOG 0.3\n"
    "param 3 CUTOFF 900\n"
    "param 3 RES 0.3\n"
    "param 3 DRIVE 0.3\n"
    "param 3 \"CV AMT\" 0.5\n"
    "param 3 KEYTRK 0.5\n"
    "param 4 ATTACK 0.005\n"
    "param 4 DECAY 0.5\n"
    "param 4 SUSTAIN 0.4\n"
    "param 4 RELEASE 0.35\n"
    "param 5 ATTACK 0.005\n"
    "param 5 DECAY 0.3\n"
    "param 5 SUSTAIN 0.85\n"
    "param 5 RELEASE 0.3\n"
    "param 6 \"VEL AMT\" 0.3\n"
    "param 7 LEVEL 0.45\n"
    "param 7 SPREAD 1\n"
    "param 8 LEVEL 0.75\n"
    "cable 1 pitch 2 pitch\n"
    "cable 1 gate 2 gate\n"
    "cable 2 saw 3 in\n"
    "cable 1 pitch 3 pitch\n"
    "cable 4 env 3 cv\n"
    "cable 1 gate 4 gate\n"
    "cable 1 retrig 4 trig\n"
    "cable 1 gate 5 gate\n"
    "cable 3 out 6 in\n"
    "cable 5 env 6 cv\n"
    "cable 1 vel 6 vel\n"
    "cable 6 out 7 in\n"
    "cable 1 pan 7 pan\n"
    "cable 7 l 8 l\n"
    "cable 7 r 8 r\n";

int fw_patch_load_classic(FwEngine* e) { return fw_patch_load_text(e, fw_classic_patch_text, NULL); }

static const struct {
    const char* name;
    const char* const* text;
} k_builtins[] = {
    {"default (the beat)", &fw_default_patch_text},
    {"keys and drums", &fw_keys_drums_patch_text},
    {"sync lead", &fw_sync_lead_patch_text},
    {"poly pad", &fw_poly_pad_patch_text},
    {"unison lead", &fw_unison_lead_patch_text},
};

int fw_patch_builtin_count(void) { return (int)(sizeof k_builtins / sizeof k_builtins[0]); }
const char* fw_patch_builtin_name(int i) { return i >= 0 && i < fw_patch_builtin_count() ? k_builtins[i].name : NULL; }
const char* fw_patch_builtin_text(int i) { return i >= 0 && i < fw_patch_builtin_count() ? *k_builtins[i].text : NULL; }

// ---------------------------------------------------------------- saving

typedef struct {
    char* s;
    size_t len, cap;
    int failed;
} Buf;

static void put(Buf* b, const char* fmt, ...) {
    if (b->failed) return;
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        const int n = vsnprintf(b->s ? b->s + b->len : NULL, b->s ? b->cap - b->len : 0, fmt, ap);
        va_end(ap);
        if (n < 0) {
            b->failed = 1;
            return;
        }
        if (b->s && b->len + (size_t)n < b->cap) {
            b->len += (size_t)n;
            return;
        }
        size_t cap = b->cap ? b->cap * 2 : 4096;
        while (cap <= b->len + (size_t)n) cap *= 2;
        char* p = fw_alloc(cap);
        if (!p) {
            b->failed = 1;
            return;
        }
        if (b->s) memcpy(p, b->s, b->len + 1);
        fw_free(b->s);
        b->s = p;
        b->cap = cap;
    }
}

// A name for a quoted token: no quotes, no line breaks.
static const char* clean(const char* s, char* buf, size_t n) {
    size_t k = 0;
    for (; *s && k + 1 < n; ++s) buf[k++] = *s == '"' ? '\'' : ((unsigned char)*s < 32 ? ' ' : *s);
    buf[k] = '\0';
    return buf;
}

char* fw_patch_save_text(const FwEngine* e) {
    const FwGraph* g = &e->graph;
    Buf b = {0};
    char tmp[FW_LABEL_MAX + 8];
    put(&b, "fernwire-patch %d\n", FW_PATCH_VERSION);
    put(&b, "# Fernwire patch. Plain text: edit freely ('#' = comment).\n");
    put(&b, "# module <id> <TYPE> <x> <y> \"<label>\" [seed=<hex>]   (x = HP column, y = rack row)\n");
    put(&b, "# param <id> \"<PARAM>\" <value>\n# cable <from id> <output> <to id> <input>\n");
    put(&b, "# map <channel> <cc> <id> \"<PARAM>\"   (MIDI learn; id \"play\": the PLAY buttons NEXT / PREV)\n");
    put(&b, "# play <INSTRUMENT>   (what the keyboard plays: SYNTH, EPIANO ...)\n");
    put(&b, "# data <id> <first word> <hex words...>   (step patterns, scales; see the module's header)\n\n");
    const FwModuleClass* play = fw_midi_router_play(&e->router);
    put(&b, "play %s\n\n", play && play->instrument ? play->instrument : "SYNTH");
    const FwTuningSpec* ts = fw_tuning_global_spec();
    if (!fw_tuning_spec_is_default(ts)) { // (12-TET at A = 440 isn't written: the default)
        uint32_t w[FW_TUNING_WORDS];
        fw_tuning_to_words(&ts->scale, ts->has_kbm ? &ts->kbm : NULL, w);
        put(&b, "# tuning <A Hz> <root 0-11> <JI 0/1>, tuning_data <first word> <hex words...>   (the top bar's TUNING:\n");
        put(&b, "#   \"%s\"%s%s%s; scale and key mapping as in dsp/tuning.h)\n", ts->scale.name, ts->has_kbm ? ", mapping \"" : "",
            ts->has_kbm ? ts->kbm.name : "", ts->has_kbm ? "\"" : "");
        put(&b, "tuning %g %d %d\n", ts->a_hz, ts->root, ts->adaptive ? 1 : 0);
        int last = FW_TUNING_WORDS;
        while (last > 0 && w[last - 1] == 0) --last; // trailing zero words: not written
        for (int i = 0; i < last; i += 8) {
            put(&b, "tuning_data %d", i);
            for (int k = i; k < i + 8 && k < last; ++k) put(&b, " %08X", (unsigned)w[k]);
            put(&b, "\n");
        }
        put(&b, "\n");
    }
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE) continue;
        if (strchr(n->type->name, ' ')) // "STEP SEQ": quoted, like a label
            put(&b, "module %d \"%s\" %g %g \"%s\"", n->id, n->type->name, n->x, n->y, clean(n->label, tmp, sizeof tmp));
        else
            put(&b, "module %d %s %g %g \"%s\"", n->id, n->type->name, n->x, n->y, clean(n->label, tmp, sizeof tmp));
        if (n->seed) put(&b, " seed=0x%X", (unsigned)n->seed);
        put(&b, "\n");
    }
    for (int i = 0; i < g->n_nodes; ++i) {
        const FwNode* n = g->node[i];
        if (n->state != FW_NODE_LIVE || (n->m->cls->n_params == 0 && fw_data_count(n->m) == 0)) continue;
        put(&b, "\n# %s\n", clean(n->label, tmp, sizeof tmp));
        for (int k = 0; k < n->m->cls->n_params; ++k) {
            const FwParam* p = &n->m->params[k];
            put(&b, "param %d \"%s\" %.6g\n", n->id, p->desc->name, fw_param_target_value(p));
        }
        for (int k = 0; k < fw_data_count(n->m); k += 8) {
            put(&b, "data %d %d", n->id, k);
            for (int j = k; j < k + 8 && j < fw_data_count(n->m); ++j) put(&b, " %08X", (unsigned)fw_data_get(n->m, j));
            put(&b, "\n");
        }
    }
    put(&b, "\n");
    for (int i = 0; i < g->n_nodes; ++i) { // grouped by destination, in module order
        const FwNode* d = g->node[i];
        for (int k = 0; k < d->m->cls->n_in; ++k) {
            const FwCable* c = fw_graph_cable_into(g, d->id, k);
            const FwNode* s = c ? fw_graph_node(g, c->src_id) : NULL;
            if (s && d->state == FW_NODE_LIVE)
                put(&b, "cable %d %s %d %s\n", s->id, s->m->cls->outputs[c->src_port].name, d->id,
                    d->m->cls->inputs[k].name);
        }
    }
    int header = 0;
    for (int i = 0; i < FW_LEARN_MAX; ++i) {
        FwLearnTarget t;
        int ch, cc;
        if (!fw_learn_entry(&e->router.learn, i, &t, &ch, &cc)) continue;
        if (t.id == FW_LEARN_ID_PLAY) {
            if (!header++) put(&b, "\n");
            put(&b, "map %d %d play \"%s\"\n", ch, cc, t.param == FW_LEARN_PLAY_NEXT ? "NEXT" : "PREV");
            continue;
        }
        const FwNode* n = fw_graph_node(g, t.id);
        if (!n || t.param >= n->m->cls->n_params) continue;
        if (!header++) put(&b, "\n");
        put(&b, "map %d %d %d \"%s\"\n", ch, cc, n->id, n->m->params[t.param].desc->name);
    }
    if (b.failed) {
        fw_free(b.s);
        return NULL;
    }
    return b.s;
}

int fw_patch_save_file(const FwEngine* e, const char* path) {
    char* text = fw_patch_save_text(e);
    if (!text) return -1;
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = fopen(tmp, "wb");
    int ok = f != NULL;
    if (f) {
        const size_t len = strlen(text);
        ok = fwrite(text, 1, len, f) == len;
        ok = (fclose(f) == 0) && ok;
    }
    fw_free(text);
    if (!ok) {
        remove(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) { // Windows: rename does not replace
        remove(path);
        if (rename(tmp, path) != 0) {
            remove(tmp);
            return -1;
        }
    }
    return 0;
}
