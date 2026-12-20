#include "dsp/tuning.h"

#include <math.h>
#include <string.h>

static atomic_uint g_version = 1u; // fw_tuning_build: unique table versions

int fw_scale_is_12tet(const FwScale* s) {
    if (s->n != 12 || s->period != 1200.0f) return 0;
    for (int i = 0; i < 12; ++i)
        if (s->deg[i] != 100.0f * (float)i) return 0;
    return 1;
}

void fw_kbm_default(FwKbm* k) {
    memset(k, 0, sizeof *k);
    k->size = 0;
    k->first = 0, k->last = 127;
    k->middle = 60;
    k->ref_key = 69, k->ref_hz = 440.0f;
    k->octave_degree = 0;
}

void fw_tuning_spec_default(FwTuningSpec* s) {
    memset(s, 0, sizeof *s);
    s->scale = *fw_scale_builtin(0); // chromatic
    memset(s->scale.name, 0, sizeof s->scale.name);
    memcpy(s->scale.name, "12-TET", 7);
    fw_kbm_default(&s->kbm);
    s->a_hz = 440.0f;
}

int fw_tuning_spec_is_default(const FwTuningSpec* s) {
    return fw_scale_is_12tet(&s->scale) && !s->has_kbm && s->a_hz == 440.0f && !s->adaptive && s->root == 0;
}

static int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}
static int64_t pos_mod(int64_t a, int64_t b) {
    const int64_t r = a % b;
    return r < 0 ? r + b : r;
}

// Cents of scale degree d (any integer: periods above and below).
static double degree_cents(const FwScale* s, int64_t d) {
    return (double)floor_div(d, s->n) * s->period + s->deg[pos_mod(d, s->n)];
}

// The degree (unwrapped) a key plays, or 0 with *mapped = 0.
static int64_t key_degree(const FwTuningSpec* s, int middle, int key, int check, int* mapped) {
    *mapped = 1;
    const int64_t off = key - middle;
    if (!s->has_kbm || s->kbm.size <= 0) {
        if (check && s->has_kbm && (key < s->kbm.first || key > s->kbm.last)) *mapped = 0;
        return off;
    }
    if (check && (key < s->kbm.first || key > s->kbm.last)) *mapped = 0;
    const int64_t m = pos_mod(off, s->kbm.size), o = floor_div(off, s->kbm.size);
    const int e = s->kbm.map[m];
    if (e < 0) {
        *mapped = 0;
        return 0;
    }
    const int od = s->kbm.octave_degree > 0 ? s->kbm.octave_degree : s->scale.n;
    return o * od + e;
}

void fw_tuning_build(const FwTuningSpec* s, FwTuning* t) {
    memset(t, 0, sizeof *t);
    t->scale = s->scale;
    t->adaptive = s->adaptive != 0;
    const float a = s->a_hz >= FW_TUNING_A_MIN && s->a_hz <= FW_TUNING_A_MAX ? s->a_hz : 440.0f;
    const int root = s->root < 0 ? 0 : s->root > 11 ? 11 : s->root;
    const int middle = (s->has_kbm ? s->kbm.middle : 60) + root;
    t->middle = middle;
    t->a_hz = a;
    t->standard = fw_scale_is_12tet(&s->scale) && !s->has_kbm && a == 440.0f;
    // The reference: the key and the frequency it sounds.
    int ref_key = middle;
    double ref_hz = (double)a * exp2(((double)middle - 69.0) / 12.0);
    if (s->has_kbm) {
        ref_key = s->kbm.ref_key;
        ref_hz = (double)s->kbm.ref_hz * (double)a / 440.0;
        int ok;
        (void)key_degree(s, middle, ref_key, 0, &ok);
        if (!ok || !(ref_hz > 0.0)) { // an unmapped reference: degree 0 at its usual pitch instead
            ref_key = middle;
            ref_hz = (double)a * exp2(((double)middle - 69.0) / 12.0);
        }
    }
    int ok;
    const double ref_cents = degree_cents(&s->scale, key_degree(s, middle, ref_key, 0, &ok));
    const double c4_hz = 440.0 * exp2(-9.0 / 12.0);
    const double ref_v = log2(ref_hz / c4_hz);
    for (int key = 0; key < FW_TUNING_KEYS; ++key) {
        int mapped;
        const int64_t d = key_degree(s, middle, key, 1, &mapped);
        if (t->standard) {
            t->volts[key] = (float)(key - 60) / 12.0f; // the pre-tuning formula, bit for bit
            t->degree[key] = (signed char)pos_mod(key - middle, 12);
            continue;
        }
        if (!mapped) {
            t->degree[key] = -1;
            t->volts[key] = (float)(key - 60) / 12.0f; // (never played)
            continue;
        }
        t->volts[key] = (float)(ref_v + (degree_cents(&s->scale, d) - ref_cents) / 1200.0);
        t->degree[key] = (signed char)pos_mod(d, s->scale.n);
    }
    // Mapped keys by pitch (insertion sort: 128 at most, built rarely).
    int n = 0;
    for (int key = 0; key < FW_TUNING_KEYS; ++key) {
        if (t->degree[key] < 0) continue;
        const float v = t->volts[key];
        int j = n++;
        while (j > 0 && t->sorted_v[j - 1] > v) {
            t->sorted_v[j] = t->sorted_v[j - 1];
            t->sorted_key[j] = t->sorted_key[j - 1];
            --j;
        }
        t->sorted_v[j] = v;
        t->sorted_key[j] = (unsigned char)key;
    }
    t->n_sorted = n;
    t->version = atomic_fetch_add_explicit(&g_version, 1u, memory_order_relaxed);
}

float fw_tuning_nearest(const FwTuning* t, float volts, int* key) {
    if (t->n_sorted <= 0) {
        if (key) *key = -1;
        return volts;
    }
    int lo = 0, hi = t->n_sorted - 1;
    while (hi - lo > 1) { // the last pitch <= volts, or the first
        const int mid = (lo + hi) / 2;
        if (t->sorted_v[mid] <= volts) lo = mid;
        else hi = mid;
    }
    int best = fabsf(t->sorted_v[lo] - volts) <= fabsf(t->sorted_v[hi] - volts) ? lo : hi;
    if (key) *key = t->sorted_key[best];
    return t->sorted_v[best];
}

// ---------------------------------------------------------------- words

static uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}
static float bitsf(uint32_t u) {
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

#define W_KBM (FW_SCALE_WORDS)
#define W_MAP (FW_SCALE_WORDS + 3)
#define W_NAME (W_MAP + FW_KBM_MAX / 4)

void fw_tuning_to_words(const FwScale* s, const FwKbm* k, uint32_t* w) {
    memset(w, 0, sizeof(uint32_t) * FW_TUNING_WORDS);
    fw_scale_to_words(s, w);
    if (!k) return;
    const int size = k->size < 0 ? 0 : k->size > FW_KBM_MAX ? FW_KBM_MAX : k->size;
    w[W_KBM] = 1u | (uint32_t)size << 8 | (uint32_t)(k->octave_degree & 0xFF) << 16;
    w[W_KBM + 1] = (uint32_t)(k->first & 0x7F) | (uint32_t)(k->last & 0x7F) << 8 | (uint32_t)(k->middle & 0x7F) << 16 |
                   (uint32_t)(k->ref_key & 0x7F) << 24;
    w[W_KBM + 2] = fbits(k->ref_hz);
    for (int i = 0; i < FW_KBM_MAX; ++i) {
        const uint32_t b = i < size ? (uint32_t)(uint8_t)k->map[i] : 0xFFu;
        w[W_MAP + i / 4] |= b << (8 * (i % 4));
    }
    for (int i = 0; i < FW_SCALE_NAME - 1 && k->name[i]; ++i)
        w[W_NAME + i / 4] |= (uint32_t)(unsigned char)k->name[i] << (8 * (i % 4));
}

int fw_tuning_from_words(const uint32_t* w, FwScale* s, int* has_kbm, FwKbm* k) {
    fw_kbm_default(k);
    *has_kbm = 0;
    if (fw_scale_from_words(w, s) != 0) return -1;
    if (!(w[W_KBM] & 1u)) return 0;
    k->size = (int)((w[W_KBM] >> 8) & 0xFF);
    k->octave_degree = (int)((w[W_KBM] >> 16) & 0xFF);
    k->first = (int)(w[W_KBM + 1] & 0x7F);
    k->last = (int)((w[W_KBM + 1] >> 8) & 0x7F);
    k->middle = (int)((w[W_KBM + 1] >> 16) & 0x7F);
    k->ref_key = (int)((w[W_KBM + 1] >> 24) & 0x7F);
    k->ref_hz = bitsf(w[W_KBM + 2]);
    for (int i = 0; i < FW_KBM_MAX; ++i) k->map[i] = (int8_t)(uint8_t)((w[W_MAP + i / 4] >> (8 * (i % 4))) & 0xFFu);
    for (int i = 0; i < FW_SCALE_NAME - 1; ++i) {
        const char ch = (char)((w[W_NAME + i / 4] >> (8 * (i % 4))) & 0xFFu);
        if (!ch) break;
        k->name[i] = ch;
    }
    if (k->size > FW_KBM_MAX || k->first > k->last || !(k->ref_hz > 0.0f && k->ref_hz < 100000.0f)) {
        fw_kbm_default(k); // nonsense: no mapping
        return 0;
    }
    *has_kbm = 1;
    return 0;
}

// ---------------------------------------------------------------- global

#define G_WORDS ((sizeof(FwTuning) + 3) / 4)
static atomic_uint g_seq;              // 0: never set (the default); odd while a write is under way
static atomic_uint g_words[G_WORDS];   // the table, as words
static FwTuningSpec g_ui_spec;         // UI thread
static FwTuning g_ui_table;
static int g_ui_init;
static FwTuning g_audio;               // audio thread
static unsigned g_audio_seq = ~0u;

static void ui_init(void) {
    if (g_ui_init) return;
    fw_tuning_spec_default(&g_ui_spec);
    fw_tuning_build(&g_ui_spec, &g_ui_table);
    g_ui_init = 1;
}

void fw_tuning_set_global(const FwTuningSpec* s) {
    ui_init();
    g_ui_spec = *s;
    fw_tuning_build(&g_ui_spec, &g_ui_table);
    uint32_t w[G_WORDS];
    memset(w, 0, sizeof w);
    memcpy(w, &g_ui_table, sizeof g_ui_table);
    unsigned seq = atomic_load_explicit(&g_seq, memory_order_relaxed);
    atomic_store_explicit(&g_seq, seq + 1u, memory_order_relaxed); // odd: writing
    atomic_thread_fence(memory_order_release);
    for (size_t i = 0; i < G_WORDS; ++i) atomic_store_explicit(&g_words[i], w[i], memory_order_relaxed);
    atomic_store_explicit(&g_seq, seq + 2u, memory_order_release); // even: done
}

const FwTuningSpec* fw_tuning_global_spec(void) {
    ui_init();
    return &g_ui_spec;
}

const FwTuning* fw_tuning_global_ui(void) {
    ui_init();
    return &g_ui_table;
}

const FwTuning* fw_tuning_global(void) {
    const unsigned seq = atomic_load_explicit(&g_seq, memory_order_acquire);
    if (seq == g_audio_seq) return &g_audio;
    if (seq == 0u) { // nothing set yet: the default
        FwTuningSpec d;
        fw_tuning_spec_default(&d);
        fw_tuning_build(&d, &g_audio);
        g_audio_seq = 0u;
        return &g_audio;
    }
    if (seq & 1u) return &g_audio; // a write under way: keep the last one, look again next block
    uint32_t w[G_WORDS];
    for (size_t i = 0; i < G_WORDS; ++i) w[i] = atomic_load_explicit(&g_words[i], memory_order_relaxed);
    atomic_thread_fence(memory_order_acquire);
    if (atomic_load_explicit(&g_seq, memory_order_relaxed) != seq) return &g_audio; // overtaken: next block
    memcpy(&g_audio, w, sizeof g_audio);
    g_audio_seq = seq;
    return &g_audio;
}

// ---------------------------------------------------------------- key copies

void fw_tuning_keys_init(FwTuningKeys* k) {
    memset(k, 0, sizeof *k);
    for (int key = 0; key < FW_TUNING_KEYS; ++key) {
        k->volts[key] = (float)(key - 60) / 12.0f;
        k->degree[key] = (signed char)(key % 12);
    }
    k->standard = 1;
    k->version = 0u; // matches no build: the first take copies
}

int fw_tuning_keys_take(FwTuningKeys* k, const FwTuning* t) {
    if (k->version == t->version) return 0;
    memcpy(k->volts, t->volts, sizeof k->volts);
    memcpy(k->degree, t->degree, sizeof k->degree);
    k->standard = t->standard;
    k->adaptive = t->adaptive;
    k->version = t->version;
    return 1;
}

// ---------------------------------------------------------------- adaptive JI

// The ratios: 1200 log2(p/q) cents and their complexity log2(p q).
static const struct {
    int p, q;
    float cents, cost;
} k_ji[] = {
    {1, 1, 0.0f, 0.0f},             {16, 15, 111.731285f, 7.906891f}, {9, 8, 203.910002f, 6.169925f},
    {6, 5, 315.641287f, 4.906891f}, {5, 4, 386.313714f, 4.321928f},   {4, 3, 498.044999f, 3.584963f},
    {45, 32, 590.223716f, 10.491853f}, {3, 2, 701.955001f, 2.584963f}, {8, 5, 813.686286f, 5.321928f},
    {5, 3, 884.358713f, 3.906891f}, {9, 5, 1017.596288f, 5.491853f}, {15, 8, 1088.268715f, 6.906891f},
    {2, 1, 1200.0f, 1.0f},
};
#define N_JI ((int)(sizeof k_ji / sizeof k_ji[0]))

// The pure ratio nearest an interval (cents, reduced to an octave): its
// correction and its complexity (log2 p*q), or 0 and a penalty if none is
// within FW_JI_TOL_CENTS.
static float ji_match(float d, float* corr) {
    const float dd = d - 1200.0f * floorf(d / 1200.0f);
    int best = -1;
    float bd = FW_JI_TOL_CENTS;
    for (int i = 0; i < N_JI; ++i) {
        const float e = fabsf(dd - k_ji[i].cents);
        if (e <= bd) bd = e, best = i;
    }
    if (best < 0) {
        *corr = 0.0f;
        return 12.0f;
    }
    *corr = k_ji[best].cents - dd;
    return k_ji[best].cost;
}

void fw_ji_offsets(const float* cents, int n, float* out) {
    for (int i = 0; i < n; ++i) out[i] = 0.0f;
    if (n < 2) return;
    // References in ascending pitch, so a tie goes to the lowest.
    int order[FW_TUNING_KEYS];
    const int nn = n > FW_TUNING_KEYS ? FW_TUNING_KEYS : n;
    for (int i = 0; i < nn; ++i) {
        int j = i;
        while (j > 0 && cents[order[j - 1]] > cents[i]) order[j] = order[j - 1], --j;
        order[j] = i;
    }
    float best_cost = 1e30f;
    float tmp[FW_TUNING_KEYS];
    for (int k = 0; k < nn; ++k) {
        const int r = order[k];
        float cost = 0.0f;
        for (int j = 0; j < nn; ++j) {
            if (j == r) {
                tmp[j] = 0.0f;
                continue;
            }
            cost += ji_match(cents[j] - cents[r], &tmp[j]);
        }
        if (cost < best_cost) {
            best_cost = cost;
            for (int j = 0; j < nn; ++j) out[j] = tmp[j];
        }
    }
    float mean = 0.0f;
    for (int j = 0; j < nn; ++j) mean += out[j];
    mean /= (float)nn;
    for (int j = 0; j < nn; ++j) out[j] -= mean;
}
