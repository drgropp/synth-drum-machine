// The resizable window's layout logic (rack/window.h), without raylib: the
// top bar condensing, the piano strip at small sizes, the minimum size and
// the saved geometry with its off-screen fallback.

#include <stdio.h>
#include <string.h>

#include "rack/window.h"
#include "test.h"

// The app's top bar (src/app/main.c, bar_items): full width, short form,
// priority. The patch name as "default.fwp  (modified)".
enum { N_BAR = 15 };
static const char* const k_bar_name[N_BAR] = {"logo", "LOAD/SAVE", "SAVE AS", "REC",    "CPU",  "quality", "latency", "MIDI",
                                              "PLAY", "TUNING",    "KEYS",    "CABLES", "ZOOM", "ON TOP",  "name"};
static const RkBarItem k_bar[N_BAR] = {
    {160, 56, 90},  {120, 0, RK_BAR_KEEP}, {74, 0, 40},    {134, 68, RK_BAR_KEEP}, {120, 76, 60},
    {54, 0, 50},    {102, 52, 10},         {184, 124, 70}, {150, 124, RK_BAR_KEEP}, {156, 104, 65},
    {60, 0, 30},    {134, 108, 20},        {168, 130, 55}, {62, 0, 15},            {130, 92, 5},
};
#define MORE 38.0f // the "..." button and its gap

void test_window_top_bar(void) {
    const int widths[] = {1900, 1560, 1300, 1100, 950, 800, 640};
    int prev_hidden = 0, ok_fit = 1, ok_keep = 1, ok_order = 1, ok_condense_first = 1;
    for (size_t w = 0; w < sizeof widths / sizeof widths[0]; ++w) {
        const float x1 = (float)widths[w] - 8;
        RkBarSlot s[N_BAR];
        float more_x = 0;
        const int hidden = rk_bar_layout(k_bar, N_BAR, 0, x1, MORE, s, &more_x);
        float end = 0, last_x = -1;
        int brief = 0, can_condense = 0;
        char hid[200] = "";
        for (int i = 0; i < N_BAR; ++i) {
            if (!s[i].show) {
                strncat(hid, k_bar_name[i], sizeof hid - strlen(hid) - 2);
                strncat(hid, " ", sizeof hid - strlen(hid) - 1);
                if (k_bar[i].prio >= RK_BAR_KEEP) ok_keep = 0;
                continue;
            }
            if (s[i].x <= last_x) ok_order = 0;
            last_x = s[i].x;
            end = s[i].x + (s[i].brief ? k_bar[i].brief : k_bar[i].full);
            brief += s[i].brief;
            can_condense += !s[i].brief && k_bar[i].brief > 0;
        }
        if (hidden) end = more_x + MORE;
        if (end > x1) ok_fit = 0;
        if (hidden && can_condense) ok_condense_first = 0; // hiding only once nothing more can be shortened
        if (hidden < prev_hidden) ok_order = 0; // (widths go down: never fewer in the menu)
        prev_hidden = hidden;
        printf("    %4d px: %2d short, %d in \"...\"%s%s; bar ends at %4.0f of %4.0f\n", widths[w], brief, hidden,
               hidden ? ": " : "", hid, end, x1);
        if (widths[w] == 1900) CHECK(hidden == 0 && brief == 0);
        if (widths[w] <= 800) CHECK(hidden > 0);
    }
    CHECK(ok_fit);            // nothing past the right edge
    CHECK(ok_keep);           // LOAD / SAVE, REC and PLAY always in the bar
    CHECK(ok_order);          // left to right as designed; narrower never hides fewer
    CHECK(ok_condense_first); // short forms before the menu

    // Room for nothing but the kept items: they stay, the rest go to the menu.
    RkBarSlot s[N_BAR];
    float more_x;
    const int hidden = rk_bar_layout(k_bar, N_BAR, 0, 300, MORE, s, &more_x);
    int kept = 0;
    for (int i = 0; i < N_BAR; ++i) kept += s[i].show;
    printf("    300 px (below the minimum): %d kept, %d in the menu\n", kept, hidden);
    CHECK(kept == 3 && hidden == N_BAR - 3);
}

void test_window_bottom_strip(void) {
    const float full = 620, brief = 250, top = 62, piano = 100;
    const RkBottom big = rk_bottom_layout(1560, 800, top, piano, 1, full, brief);
    const RkBottom mid = rk_bottom_layout(1000, 700, top, piano, 1, full, brief);
    const RkBottom small = rk_bottom_layout(RK_WIN_MIN_W, RK_WIN_MIN_H, top, piano, 1, full, brief);
    const RkBottom low = rk_bottom_layout(1200, top + piano + RK_RACK_MIN_H - 1, top, piano, 1, full, brief);
    const RkBottom off = rk_bottom_layout(1560, 800, top, piano, 0, full, brief);
    const RkBottom narrow = rk_bottom_layout(500, 600, top, piano, 1, full, brief);
    printf("    1560x800: piano %d, keys %.0f px, help %d | 1000x700: help %d | minimum: piano %d, help %d | "
           "rack below %d px: piano %d | 500 px: keys %.1f px\n",
           big.piano, big.key_w, big.help, mid.help, small.piano, small.help, RK_RACK_MIN_H, low.piano, narrow.key_w);
    CHECK(big.piano && big.key_w == 40 && big.help == 2 && big.help_x == 16 + 600 + 24);
    CHECK(mid.piano && mid.help == 1);
    CHECK(small.piano && small.help == 0); // the minimum window keeps the keys, drops the help
    CHECK(!low.piano && !off.piano);
    CHECK(narrow.key_w < 40 && narrow.key_w >= 24 && 16 + 15 * narrow.key_w <= 500 - 16 + 0.01f);
}

void test_window_geometry(void) {
    // Settings value.
    RkWinGeom g = {0, 0, 0, 0, 0};
    char buf[64];
    CHECK(rk_win_parse("120 -40 1300 760 1", &g) == 0 && g.x == 120 && g.y == -40 && g.w == 1300 && g.h == 760 &&
          g.maximized == 1);
    rk_win_format(&g, buf, sizeof buf);
    CHECK(strcmp(buf, "120 -40 1300 760 1") == 0);
    RkWinGeom bad = {7, 7, 7, 7, 0};
    CHECK(rk_win_parse("", &bad) == -1 && rk_win_parse("1 2 3", &bad) == -1 && rk_win_parse("0 0 0 500 0", &bad) == -1 &&
          rk_win_parse(NULL, &bad) == -1 && bad.x == 7);

    const RkMonitor one[1] = {{0, 0, 1920, 1080}};
    const RkMonitor two[2] = {{0, 0, 1920, 1080}, {-1600, 0, 1600, 900}}; // a second monitor on the left
    struct {
        const char* what;
        RkWinGeom saved;
        const RkMonitor* mon;
        int n;
        RkWinGeom want;
    } k[] = {
        {"on screen", {100, 80, 1200, 700, 0}, one, 1, {100, 80, 1200, 700, 0}},
        {"maximized kept", {100, 80, 1200, 700, 1}, one, 1, {100, 80, 1200, 700, 1}},
        {"on the left monitor", {-1500, 100, 1200, 700, 0}, two, 2, {-1500, 100, 1200, 700, 0}},
        {"left monitor unplugged", {-1500, 100, 1200, 700, 0}, one, 1, {360, 190, 1200, 700, 0}},
        {"half off the right, grabbable", {1780, 100, 1200, 700, 0}, one, 1, {1780, 100, 1200, 700, 0}},
        {"all but 70 px off the right", {1850, 100, 1200, 700, 0}, one, 1, {360, 190, 1200, 700, 0}},
        {"top strip above the screen", {100, -30, 1200, 700, 0}, one, 1, {360, 190, 1200, 700, 0}},
        {"below the screen", {100, 1070, 1200, 700, 0}, one, 1, {360, 190, 1200, 700, 0}},
        {"bigger than the monitor", {0, 0, 3000, 2000, 0}, one, 1, {0, 0, 1920, 1040, 0}},
        {"smaller than the minimum", {50, 50, 300, 200, 0}, one, 1, {50, 50, RK_WIN_MIN_W, RK_WIN_MIN_H, 0}},
    };
    int bad_n = 0;
    for (size_t i = 0; i < sizeof k / sizeof k[0]; ++i) {
        const RkWinGeom p = rk_win_place(&k[i].saved, k[i].mon, k[i].n, 0, 1560, 800);
        const int ok = memcmp(&p, &k[i].want, sizeof p) == 0;
        bad_n += !ok;
        printf("    %-30s -> %5d %5d %4d x %4d%s %s\n", k[i].what, p.x, p.y, p.w, p.h, p.maximized ? " max" : "",
               ok ? "" : "  WRONG");
    }
    CHECK(bad_n == 0);
    // Nothing saved: the default size, centred on the monitor it opens on.
    const RkWinGeom d = rk_win_place(NULL, two, 2, 1, 1560, 800);
    printf("    first run on the left monitor -> %d %d %d x %d\n", d.x, d.y, d.w, d.h);
    CHECK(d.w == 1560 && d.h == 800 && d.x == -1600 + 20 && d.y == 50 && rk_win_reachable(&d, two, 2));
    // No monitor information: the saved geometry as it is (clamped to the minimum).
    const RkWinGeom z = rk_win_place(&(RkWinGeom){5, 5, 600, 400, 0}, NULL, 0, 0, 1560, 800);
    CHECK(z.x == 5 && z.w == RK_WIN_MIN_W && z.h == RK_WIN_MIN_H);
}
