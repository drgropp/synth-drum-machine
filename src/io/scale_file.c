#include "io/scale_file.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fail(char* err, int errlen, const char* msg, int line) {
    if (!err || errlen <= 0) return;
    if (line > 0)
        snprintf(err, (size_t)errlen, "line %d: %s", line, msg);
    else
        snprintf(err, (size_t)errlen, "%s", msg);
}

// One line, without the newline, comments and surrounding spaces.
static const char* next_line(const char* p, char* buf, int buflen, int* lineno) {
    if (!*p) return NULL;
    const char* e = p;
    while (*e && *e != '\n') ++e;
    int n = (int)(e - p);
    if (n >= buflen) n = buflen - 1;
    memcpy(buf, p, (size_t)n);
    buf[n] = '\0';
    while (n > 0 && isspace((unsigned char)buf[n - 1])) buf[--n] = '\0';
    ++*lineno;
    return *e ? e + 1 : e;
}

static int parse_pitch(const char* s, double* cents) {
    while (isspace((unsigned char)*s)) ++s;
    char tok[64];
    int n = 0;
    while (s[n] && !isspace((unsigned char)s[n]) && n < 63) tok[n] = s[n], ++n;
    tok[n] = '\0';
    if (!n) return -1;
    char* end;
    if (strchr(tok, '.')) {
        *cents = strtod(tok, &end);
        return *end ? -1 : 0;
    }
    const long a = strtol(tok, &end, 10);
    long b = 1;
    if (*end == '/') b = strtol(end + 1, &end, 10);
    if (*end || a <= 0 || b <= 0) return -1;
    *cents = 1200.0 * log2((double)a / (double)b);
    return 0;
}

int fw_scale_parse(const char* text, const char* fallback_name, FwScale* out, char* err, int errlen) {
    memset(out, 0, sizeof *out);
    char line[256];
    int lineno = 0, state = 0, count = 0, got = 0;
    double pitch[FW_SCALE_MAX + 1];
    const char* p = text ? text : "";
    while ((p = next_line(p, line, sizeof line, &lineno)) != NULL) {
        const char* t = line;
        while (isspace((unsigned char)*t)) ++t;
        if (*t == '!') continue;
        if (state == 0) { // description
            snprintf(out->name, sizeof out->name, "%s", t);
            state = 1;
            continue;
        }
        if (state == 1) {
            if (!*t) continue;
            char* end;
            count = (int)strtol(t, &end, 10);
            if (end == t || count < 1 || count > FW_SCALE_MAX) {
                fail(err, errlen, "the pitch count must be 1..32", lineno);
                return -1;
            }
            state = 2;
            continue;
        }
        if (!*t) continue;
        if (got == count) break;
        if (parse_pitch(t, &pitch[got]) != 0) {
            fail(err, errlen, "not a pitch (cents like 700.0 or a ratio like 3/2)", lineno);
            return -1;
        }
        ++got;
    }
    if (state < 2 || got < count) {
        fail(err, errlen, state < 2 ? "no pitch count" : "fewer pitches than the count says", 0);
        return -1;
    }
    out->period = (float)pitch[count - 1];
    if (!(out->period > 1.0f && out->period < 100000.0f)) {
        fail(err, errlen, "the last pitch (the period) must be above 0 cents", 0);
        return -1;
    }
    out->n = count;
    out->deg[0] = 0.0f;
    for (int i = 0; i + 1 < count; ++i) {
        out->deg[i + 1] = (float)pitch[i];
        if (!(out->deg[i + 1] > out->deg[i] && out->deg[i + 1] < out->period)) {
            fail(err, errlen, "pitches must rise and stay below the period", 0);
            return -1;
        }
    }
    if (!out->name[0] && fallback_name) snprintf(out->name, sizeof out->name, "%s", fallback_name);
    return 0;
}

int fw_scale_load_file(const char* path, FwScale* out, char* err, int errlen) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        fail(err, errlen, "can't open the file", 0);
        return -1;
    }
    char buf[16384];
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    // The file name without folders and extension names a scale with no description.
    const char* base = path;
    for (const char* q = path; *q; ++q)
        if (*q == '/' || *q == '\\') base = q + 1;
    char name[FW_SCALE_NAME];
    snprintf(name, sizeof name, "%s", base);
    char* dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    return fw_scale_parse(buf, name, out, err, errlen);
}
