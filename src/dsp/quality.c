#include "dsp/quality.h"

#include <ctype.h>
#include <stdatomic.h>

static atomic_int g_quality = FW_QUALITY_HIGH;

void fw_quality_set(FwQuality q) { atomic_store_explicit(&g_quality, q == FW_QUALITY_ECO ? 0 : 1, memory_order_relaxed); }

FwQuality fw_quality(void) { return atomic_load_explicit(&g_quality, memory_order_relaxed) ? FW_QUALITY_HIGH : FW_QUALITY_ECO; }

int fw_quality_os_factor(FwQuality q) { return q == FW_QUALITY_HIGH ? 4 : 2; }

const char* fw_quality_name(FwQuality q) { return q == FW_QUALITY_HIGH ? "HIGH" : "ECO"; }

static int same_word(const char* s, const char* w) {
    for (; *w; ++s, ++w)
        if (toupper((unsigned char)*s) != *w) return 0;
    return *s == '\0';
}

int fw_quality_parse(const char* s, FwQuality* out) {
    if (!s) return -1;
    if (same_word(s, "ECO")) *out = FW_QUALITY_ECO;
    else if (same_word(s, "HIGH")) *out = FW_QUALITY_HIGH;
    else return -1;
    return 0;
}
