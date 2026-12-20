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
            size_t len = strlen(t); // (a long description is cut to the name's size)
            if (len > sizeof out->name - 1) len = sizeof out->name - 1;
            memcpy(out->name, t, len);
            out->name[len] = '\0';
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

// A file's text (NUL-terminated, at most len - 1 bytes) and its name
// without folders and extension. -1 if it can't be read.
static int read_text(const char* path, char* buf, int len, char* name, int namelen, char* err, int errlen) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        fail(err, errlen, "can't open the file", 0);
        return -1;
    }
    const size_t n = fread(buf, 1, (size_t)len - 1, f);
    fclose(f);
    buf[n] = '\0';
    const char* base = path;
    for (const char* q = path; *q; ++q)
        if (*q == '/' || *q == '\\') base = q + 1;
    snprintf(name, (size_t)namelen, "%s", base);
    char* dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    return 0;
}

int fw_kbm_parse(const char* text, const char* name, FwKbm* out, char* err, int errlen) {
    fw_kbm_default(out);
    static const char* const what[7] = {"the pattern size (0..128)", "the first key (0..127)", "the last key (0..127)",
                                        "the middle key (0..127)",   "the reference key (0..127)",
                                        "the reference frequency (Hz)", "the octave degree"};
    double field[7];
    int nf = 0, nmap = 0, lineno = 0;
    char line[256];
    const char* p = text ? text : "";
    while ((p = next_line(p, line, sizeof line, &lineno)) != NULL) {
        const char* t = line;
        while (isspace((unsigned char)*t)) ++t;
        if (*t == '!' || !*t) continue;
        if (nf < 7) {
            char* end;
            field[nf] = strtod(t, &end);
            if (end == t || (*end && !isspace((unsigned char)*end))) {
                char msg[96];
                snprintf(msg, sizeof msg, "expected %s", what[nf]);
                fail(err, errlen, msg, lineno);
                return -1;
            }
            ++nf;
            if (nf == 1 && !(field[0] >= 0 && field[0] <= FW_KBM_MAX && field[0] == floor(field[0]))) {
                fail(err, errlen, "the pattern size must be a whole number 0..128", lineno);
                return -1;
            }
            continue;
        }
        if (nmap >= (int)field[0]) break; // (anything after the pattern: ignored)
        if (*t == 'x' || *t == 'X') {
            out->map[nmap++] = -1;
            continue;
        }
        char* end;
        const long d = strtol(t, &end, 10);
        if (end == t || (*end && !isspace((unsigned char)*end)) || d < 0 || d > 127) {
            fail(err, errlen, "a pattern entry must be a degree (0..127) or x", lineno);
            return -1;
        }
        out->map[nmap++] = (int8_t)d;
    }
    if (nf < 7) {
        char msg[96];
        snprintf(msg, sizeof msg, "the file ends before %s", what[nf]);
        fail(err, errlen, msg, 0);
        return -1;
    }
    for (int i = 1; i <= 4; ++i)
        if (!(field[i] >= 0 && field[i] <= 127 && field[i] == floor(field[i]))) {
            char msg[96];
            snprintf(msg, sizeof msg, "%s must be a key 0..127", what[i]);
            fail(err, errlen, msg, 0);
            return -1;
        }
    if (field[1] > field[2]) {
        fail(err, errlen, "the first key is above the last", 0);
        return -1;
    }
    if (!(field[5] > 0.0 && field[5] < 100000.0)) {
        fail(err, errlen, "the reference frequency must be above 0 Hz", 0);
        return -1;
    }
    if (!(field[6] >= 0 && field[6] <= 255 && field[6] == floor(field[6]))) {
        fail(err, errlen, "the octave degree must be a whole number 0..255", 0);
        return -1;
    }
    out->size = (int)field[0];
    for (int i = nmap; i < out->size; ++i) out->map[i] = -1; // missing entries: unmapped
    out->first = (int)field[1], out->last = (int)field[2];
    out->middle = (int)field[3], out->ref_key = (int)field[4];
    out->ref_hz = (float)field[5];
    out->octave_degree = (int)field[6];
    if (name) snprintf(out->name, sizeof out->name, "%s", name);
    return 0;
}

int fw_kbm_load_file(const char* path, FwKbm* out, char* err, int errlen) {
    char buf[16384], name[FW_SCALE_NAME];
    if (read_text(path, buf, sizeof buf, name, sizeof name, err, errlen) != 0) return -1;
    return fw_kbm_parse(buf, name, out, err, errlen);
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
