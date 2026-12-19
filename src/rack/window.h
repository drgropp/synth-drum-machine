#ifndef RK_WINDOW_H
#define RK_WINDOW_H
// The app window's layout, as plain arithmetic (no graphics library, so the
// tests check it): the top bar condensing at narrow widths, the piano strip
// and its help text at small sizes, the minimum window size, and the saved
// window geometry (settings file) with its check against the monitors.

#define RK_WIN_MIN_W 640 // the smallest the window can be made (small enough to sit
#define RK_WIN_MIN_H 400 //   beside other windows: half of a 1366 / 1600 px screen)
#define RK_RACK_MIN_H 180 // below this the piano strip gives way to the rack

// ---------------------------------------------------------------- top bar
//
// Items left to right, each with its full width and an optional shorter
// form (gaps included). When they don't fit, the least important items
// take their shorter form first, then move into a "..." menu (where they
// are shown in full), until the rest fit beside the "..." button. Order
// never changes.

#define RK_BAR_KEEP 100 // items of at least this priority never move into the "..." menu

typedef struct {
    float full;  // width, full form
    float brief; // width, shorter form (0: none)
    int prio;    // higher = condensed / hidden later
} RkBarItem;

typedef struct {
    int show;  // in the bar (0: in the "..." menu)
    int brief; // in its shorter form
    float x;   // left edge (shown items)
} RkBarSlot;

// Lay out n items from x0 up to the right edge x1; more_w = the "..."
// button's width. Returns how many items went into the menu; *more_x is
// where the "..." button goes (when that is > 0).
int rk_bar_layout(const RkBarItem* it, int n, float x0, float x1, float more_w, RkBarSlot* out, float* more_x);

// ---------------------------------------------------------------- piano strip

typedef struct {
    int piano;   // the strip is shown
    float key_w; // white key width
    int help;    // 0 none, 1 short lines, 2 full lines
    float help_x;
} RkBottom;

// want: the user's KEYS / F2 toggle. help_full / help_brief: the widest
// line of each set of help text.
RkBottom rk_bottom_layout(float win_w, float win_h, float top_h, float piano_h, int want, float help_full,
                          float help_brief);

// ---------------------------------------------------------------- geometry

typedef struct {
    int x, y, w, h; // the window's client area (desktop coordinates); w, h > 0 when valid
    int maximized;
} RkWinGeom;

typedef struct {
    int x, y, w, h; // a monitor's area, desktop coordinates
} RkMonitor;

// Settings line value: "x y w h maximized". Returns 0, or -1 (g untouched).
int rk_win_parse(const char* s, RkWinGeom* g);
void rk_win_format(const RkWinGeom* g, char* buf, int len);

// 1 if enough of the window's top strip is on some monitor to grab it.
int rk_win_reachable(const RkWinGeom* g, const RkMonitor* mon, int n_mon);

// Where to open the window: the saved geometry (size clamped to the
// minimum and to its monitor) if it can be reached, else the saved size
// (or the default, if none) centred on monitor `home`.
RkWinGeom rk_win_place(const RkWinGeom* saved, const RkMonitor* mon, int n_mon, int home, int def_w, int def_h);

#endif
