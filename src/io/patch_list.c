#include "patch_list.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Copies s with '\' turned into '/' and runs of '/' (and a trailing one)
// collapsed, so "patches\\mine//x.fwp" and "patches/mine/x.fwp" compare equal.
static void norm(const char* s, char* out, int len) {
    int j = 0;
    for (int i = 0; s && s[i] && j < len - 1; ++i) {
        const char c = s[i] == '\\' ? '/' : s[i];
        if (c == '/' && j > 0 && out[j - 1] == '/') continue;
        out[j++] = c;
    }
    if (j > 1 && out[j - 1] == '/') --j;
    out[j] = '\0';
}

static int ends_fwp(const char* s) {
    const size_t n = strlen(s);
    if (n < 5) return 0;
    const char* e = s + n - 4;
    return e[0] == '.' && tolower((unsigned char)e[1]) == 'f' && tolower((unsigned char)e[2]) == 'w' &&
           tolower((unsigned char)e[3]) == 'p';
}

static int icmp(const char* a, const char* b) {
    for (;; ++a, ++b) {
        const int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x) return x - y;
    }
}

int fw_patch_rel_dir(const char* root, const char* path, char* rel, int len) {
    char r[FW_PATCH_LIST_PATH], p[FW_PATCH_LIST_PATH];
    norm(root, r, sizeof r);
    norm(path, p, sizeof p);
    const size_t rn = strlen(r);
    if (rn == 0 || strncmp(p, r, rn) != 0 || p[rn] != '/') return -1;
    const char* tail = p + rn + 1;
    const char* slash = strrchr(tail, '/');
    const int dn = slash ? (int)(slash - tail) : 0;
    snprintf(rel, (size_t)len, "%.*s", dn, tail);
    return 0;
}

// Section order: the root, then mine, then the rest A-Z.
static int section_rank(const char* s) { return s[0] == '\0' ? 0 : strcmp(s, FW_PATCH_MINE_DIR) == 0 ? 1 : 2; }

static int entry_cmp(const void* va, const void* vb) {
    const FwPatchEntry *a = va, *b = vb;
    const int ra = section_rank(a->section), rb = section_rank(b->section);
    if (ra != rb) return ra - rb;
    int c = icmp(a->section, b->section);
    if (c) return c;
    c = icmp(a->name, b->name);
    return c ? c : strcmp(a->name, b->name);
}

int fw_patch_list_build(const char* root, const char* const* paths, int n, FwPatchEntry* out, int max) {
    int k = 0;
    for (int i = 0; i < n && k < max; ++i) {
        if (!paths[i] || !ends_fwp(paths[i])) continue;
        FwPatchEntry* e = &out[k];
        if (fw_patch_rel_dir(root, paths[i], e->section, sizeof e->section) != 0) continue;
        snprintf(e->path, sizeof e->path, "%s", paths[i]);
        char p[FW_PATCH_LIST_PATH];
        norm(paths[i], p, sizeof p);
        const char* slash = strrchr(p, '/');
        snprintf(e->name, sizeof e->name, "%.127s", slash ? slash + 1 : p);
        ++k;
    }
    qsort(out, (size_t)k, sizeof out[0], entry_cmp);
    return k;
}

void fw_patch_save_as_target(const char* root, const char* name, char* out, int len) {
    char r[FW_PATCH_LIST_PATH];
    norm(root, r, sizeof r);
    snprintf(out, (size_t)len, "%s/%s/%.120s.fwp", r, FW_PATCH_MINE_DIR, name && name[0] ? name : "patch");
}

void fw_patch_save_target(const char* root, const char* current, char* out, int len) {
    char rel[256];
    if (current && current[0] && fw_patch_rel_dir(root, current, rel, sizeof rel) == 0 && rel[0]) {
        snprintf(out, (size_t)len, "%s", current); // already in a subfolder: in place
        return;
    }
    // A shipped root patch, a built-in or nothing: its name, in mine/.
    char p[FW_PATCH_LIST_PATH], name[128] = "patch";
    norm(current ? current : "", p, sizeof p);
    const char* base = strrchr(p, '/');
    base = base ? base + 1 : p;
    if (base[0]) {
        snprintf(name, sizeof name, "%.127s", base);
        if (ends_fwp(name)) name[strlen(name) - 4] = '\0';
    }
    fw_patch_save_as_target(root, name, out, len);
}
