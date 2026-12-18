#include "rack/browser.h"

#include <ctype.h>
#include <string.h>

const char* rk_category_name(FwCategory c) {
    switch (c) {
    case FW_CAT_MIDI: return "MIDI";
    case FW_CAT_SOURCE: return "SOURCES";
    case FW_CAT_SHAPE: return "FILTERS & AMPS";
    case FW_CAT_MOD: return "MODULATION";
    case FW_CAT_SEQ: return "SEQUENCERS";
    case FW_CAT_DRUM: return "DRUMS";
    case FW_CAT_INSTRUMENT: return "INSTRUMENTS";
    case FW_CAT_FX: return "EFFECTS";
    case FW_CAT_POLY: return "POLY";
    case FW_CAT_OUT: return "OUTPUT";
    }
    return "OTHER";
}

// Case-insensitive search for word (length n) in s: -1, or the offset.
static int find_ci(const char* s, const char* word, int n) {
    if (!s || n <= 0) return -1;
    const int len = (int)strlen(s);
    for (int i = 0; i + n <= len; ++i) {
        int k = 0;
        while (k < n && tolower((unsigned char)s[i + k]) == tolower((unsigned char)word[k])) ++k;
        if (k == n) return i;
    }
    return -1;
}

// Score of one word against a type, summed over the fields it is found
// in: 0 = no match.
static int word_score(const FwModuleType* t, const char* w, int n) {
    int s = 0;
    const int at = find_ci(t->name, w, n);
    if (at == 0 && (int)strlen(t->name) == n) s += 100;
    else if (at == 0) s += 60;
    else if (at > 0) s += 40;
    if (find_ci(t->default_label, w, n) >= 0) s += 30;
    if (find_ci(rk_category_name(t->category), w, n) >= 0) s += 20;
    if (find_ci(t->blurb, w, n) >= 0) s += 10;
    return s;
}

int rk_browser_search(const char* query, const FwModuleType** out, int max) {
    const int count = fw_registry_count();
    int score[64];
    int idx[64];
    int n = 0;
    for (int i = 0; i < count && i < 64; ++i) {
        const FwModuleType* t = fw_registry_at(i);
        int total = 0, ok = 1;
        for (const char* p = query ? query : ""; *p;) {
            while (*p == ' ') ++p;
            const char* w = p;
            while (*p && *p != ' ') ++p;
            const int len = (int)(p - w);
            if (len == 0) continue;
            const int s = word_score(t, w, len);
            if (s == 0) {
                ok = 0;
                break;
            }
            total += s;
        }
        if (!ok) continue;
        score[n] = total;
        idx[n] = i;
        ++n;
    }
    // Stable sort: score (high first), then category, then registry order.
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0; --j) {
            const FwModuleType* a = fw_registry_at(idx[j - 1]);
            const FwModuleType* b = fw_registry_at(idx[j]);
            const int swap = score[j] > score[j - 1] ||
                             (score[j] == score[j - 1] &&
                              ((int)b->category < (int)a->category ||
                               ((int)b->category == (int)a->category && idx[j] < idx[j - 1])));
            if (!swap) break;
            int t = score[j];
            score[j] = score[j - 1], score[j - 1] = t;
            t = idx[j];
            idx[j] = idx[j - 1], idx[j - 1] = t;
        }
    const int m = n < max ? n : max;
    for (int i = 0; i < m; ++i) out[i] = fw_registry_at(idx[i]);
    return m;
}
