// The LOAD dialog's sections and where SAVE / SAVE AS write (io/patch_list).
#include <stdio.h>
#include <string.h>

#include "io/patch_list.h"
#include "test.h"

void test_patch_list(void) {
    // A scan of patches/ as raylib returns it (mixed separators, any order).
    const char* paths[] = {
        "patches/keys-and-drums.fwp", "patches/mine/the-shop-1.fwp", "patches\\mine\\3.fwp",
        "patches/live/set B.fwp",     "patches/Default.fwp",         "patches/mine/auto-and-pads.fwp",
        "patches/archive/2026/old.FWP", "patches/notes.txt",         "elsewhere/x.fwp",
        "patches/live/Set A.fwp",     "patches/mine/pads-1.fwp",     NULL,
    };
    FwPatchEntry e[16];
    const int n = fw_patch_list_build("patches", paths, 12, e, 16);
    const char* want[][2] = {
        {"", "Default.fwp"},          {"", "keys-and-drums.fwp"},     {"mine", "3.fwp"},
        {"mine", "auto-and-pads.fwp"}, {"mine", "pads-1.fwp"},        {"mine", "the-shop-1.fwp"},
        {"archive/2026", "old.FWP"},  {"live", "Set A.fwp"},          {"live", "set B.fwp"},
    };
    CHECK(n == 9);
    int ok = n == 9;
    for (int i = 0; ok && i < n; ++i) ok = strcmp(e[i].section, want[i][0]) == 0 && strcmp(e[i].name, want[i][1]) == 0;
    CHECK(ok);
    CHECK(strcmp(e[2].path, "patches\\mine\\3.fwp") == 0); // loads from the path as scanned
    printf("    LOAD sections: patches/ (2), mine/ (4), archive/2026/ (1), live/ (2); text and outside files left out\n");
    // The limit holds.
    CHECK(fw_patch_list_build("patches", paths, 12, e, 3) == 3);
    // An absolute root with a trailing slash (the exe's folder case).
    const char* abs_paths[] = {"C:/app/../patches/mine/a.fwp", "C:/app/../patches/b.fwp"};
    CHECK(fw_patch_list_build("C:/app/../patches/", abs_paths, 2, e, 16) == 2 && strcmp(e[0].section, "") == 0 &&
          strcmp(e[1].section, "mine") == 0);

    // SAVE: in place for the user's folders, else into mine/ by name.
    char out[600];
    fw_patch_save_target("patches", "patches/mine/the-shop-1.fwp", out, sizeof out);
    CHECK(strcmp(out, "patches/mine/the-shop-1.fwp") == 0);
    fw_patch_save_target("patches", "patches/live/Set A.fwp", out, sizeof out);
    CHECK(strcmp(out, "patches/live/Set A.fwp") == 0);
    fw_patch_save_target("patches", "patches/default.fwp", out, sizeof out); // a shipped patch: never overwritten
    CHECK(strcmp(out, "patches/mine/default.fwp") == 0);
    fw_patch_save_target("patches", "patches\\keys-and-drums.fwp", out, sizeof out);
    CHECK(strcmp(out, "patches/mine/keys-and-drums.fwp") == 0);
    fw_patch_save_target("patches", "somewhere/else/x.fwp", out, sizeof out);
    CHECK(strcmp(out, "patches/mine/x.fwp") == 0);
    fw_patch_save_target("patches", NULL, out, sizeof out);
    CHECK(strcmp(out, "patches/mine/patch.fwp") == 0);
    // SAVE AS: always mine/.
    fw_patch_save_as_target("patches/", "my lead", out, sizeof out);
    CHECK(strcmp(out, "patches/mine/my lead.fwp") == 0);
    char rel[64];
    CHECK(fw_patch_rel_dir("patches", "patches2/x.fwp", rel, sizeof rel) == -1); // a prefix is not a parent
}
