#ifndef FW_PATCH_LIST_H
#define FW_PATCH_LIST_H

// The LOAD dialog's list and where SAVE writes, as plain string rules (no
// file system calls: the app scans the folder and passes the paths in).
//
// LOAD: the .fwp files of the patch folder (root) and of its subfolders,
// in sections: the root's own files first (the shipped patches), then
// patches/mine/ (the user's own), then every other subfolder A-Z; files
// A-Z within a section (case ignored).
//
// SAVE: the user's patches live in root/mine/ (FW_PATCH_MINE_DIR), the
// backed-up place. A patch loaded from a subfolder saves in place;
// anything else (a shipped root patch, a built-in, the start-up default)
// saves to root/mine/<its name>.fwp, so the shipped files are never
// overwritten. SAVE AS always writes into root/mine/.

#define FW_PATCH_MINE_DIR "mine"
#define FW_PATCH_LIST_PATH 512

typedef struct {
    char path[FW_PATCH_LIST_PATH]; // as given (for loading)
    char section[256];             // folder relative to root, '/'-separated; "" = root itself
    char name[128];                // file name with ".fwp"
} FwPatchEntry;

// Sorts paths (n of them) under root into out (at most max); paths not
// under root or not ending in ".fwp" are left out. Returns the count.
int fw_patch_list_build(const char* root, const char* const* paths, int n, FwPatchEntry* out, int max);

// The folder of path relative to root into rel ("" = root itself).
// Returns 0, or -1 if path is not under root.
int fw_patch_rel_dir(const char* root, const char* path, char* rel, int len);

// Where SAVE writes the current patch (current: the path it was loaded
// from or last saved to; may be NULL): see above.
void fw_patch_save_target(const char* root, const char* current, char* out, int len);

// Where SAVE AS writes a patch called name: root/mine/name.fwp.
void fw_patch_save_as_target(const char* root, const char* name, char* out, int len);

#endif
